#pragma once

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <limits>
#include <span>
#include <system_error>
#include <utility>

#ifdef _WIN32
#    ifndef NOMINMAX
#        define NOMINMAX
#        define FASTBDF_UNDEF_NOMINMAX
#    endif
// Avoid pulling in Winsock 1 before a caller includes <winsock2.h>.
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#        define FASTBDF_UNDEF_WIN32_LEAN_AND_MEAN
#    endif
#    include <windows.h>
#    if WINAPI_FAMILY_PARTITION(WINAPI_PARTITION_APP) && !WINAPI_FAMILY_PARTITION(WINAPI_PARTITION_DESKTOP)
#        include <fileapifromapp.h>
#    endif
#    ifdef FASTBDF_UNDEF_WIN32_LEAN_AND_MEAN
#        undef WIN32_LEAN_AND_MEAN
#        undef FASTBDF_UNDEF_WIN32_LEAN_AND_MEAN
#    endif
#    ifdef FASTBDF_UNDEF_NOMINMAX
#        undef NOMINMAX
#        undef FASTBDF_UNDEF_NOMINMAX
#    endif
#else
#    include <fcntl.h>
#    include <sys/mman.h>
#    include <sys/stat.h>
#    include <unistd.h>
#endif

#include <fastbdf/types.hpp>

namespace fastbdf::detail
{

// Each request supplies an absolute offset. Independent reads on the same file
// never observe a shared file position, including on Windows.
class FileSource
{
public:
    explicit FileSource(const std::filesystem::path& path)
    {
#ifdef _WIN32
        constexpr DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
#    if WINAPI_FAMILY_PARTITION(WINAPI_PARTITION_APP) && !WINAPI_FAMILY_PARTITION(WINAPI_PARTITION_DESKTOP)
        handle_ = CreateFileFromAppW(path.c_str(), GENERIC_READ, share, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED,
                                     nullptr);
#    else
        handle_ = CreateFileW(path.c_str(), GENERIC_READ, share, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
#    endif
        if (handle_ == INVALID_HANDLE_VALUE) fail("open", GetLastError());
#else
        handle_ = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (handle_ == -1) fail("open", errno);
#endif
        try {
            size_ = size_on_disk();
        }
        catch (...) {
            close();
            throw;
        }
    }

    FileSource(FileSource&& other) noexcept
        : handle_(std::exchange(other.handle_, invalid()))
        , size_(other.size_)
        , view_(std::exchange(other.view_, nullptr))
    {
    }

    FileSource& operator=(FileSource&& other) noexcept
    {
        if (this != &other) {
            close();
            handle_ = std::exchange(other.handle_, invalid());
            size_ = other.size_;
            view_ = std::exchange(other.view_, nullptr);
        }
        return *this;
    }

    FileSource(const FileSource&) = delete;
    FileSource& operator=(const FileSource&) = delete;

    ~FileSource() { close(); }

    std::uint64_t size() const noexcept { return size_; }

    bool mapped() const noexcept { return view_ != nullptr; }

    // Query the opened handle, not the path (which may now name a different file).
    std::uint64_t size_on_disk() const
    {
#ifdef _WIN32
        LARGE_INTEGER length;
        if (!GetFileSizeEx(handle_, &length)) fail("get size", GetLastError());
        return static_cast<std::uint64_t>(length.QuadPart);
#else
        struct stat status{};
        if (::fstat(handle_, &status) < 0) fail("get size", errno);
        return static_cast<std::uint64_t>(status.st_size);
#endif
    }

    // Only positional sources may change their read bound.
    void set_size(std::uint64_t size)
    {
        if (mapped()) throw Error("Cannot change mapped file size", Errc::invalid_state);
        size_ = size;
    }

    FileSource(const std::filesystem::path& path, FileAccess access)
        : FileSource(path)
    {
        if (access != FileAccess::mapped || !size_) return;
        if (size_ > (std::numeric_limits<std::size_t>::max)()) throw Error("File too large to map", Errc::io);
        const auto length = static_cast<std::size_t>(size_);
#ifdef _WIN32
        const auto mapping = CreateFileMappingW(handle_, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (!mapping) fail("map", GetLastError());
        auto address = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, length);
        const auto error = address ? ERROR_SUCCESS : GetLastError();
        CloseHandle(mapping);
        if (!address) fail("map view of", error);
#else
        auto address = ::mmap(nullptr, length, PROT_READ, MAP_PRIVATE, handle_, 0);
        if (address == MAP_FAILED) fail("map", errno);
#endif
        view_ = static_cast<char*>(address);
    }

    // The returned bytes borrow either this file's mapping or the supplied buffer.
    // Consume them before closing the file or reusing the buffer.
    std::span<const char> read_view(std::uint64_t offset, std::size_t size, std::span<char> buffer,
                                    std::uint64_t skipped_prefix = 0) const
    {
        check_bounds(offset, size);
        if (view_) return {view_ + offset, size};
        if (size > buffer.size()) buffer_too_small();
        auto output = buffer.first(size);
        read_positional(offset, output, skipped_prefix);
        return output;
    }

    void read_at(std::uint64_t offset, std::span<char> output, std::uint64_t skipped_prefix = 0) const
    {
        check_bounds(offset, output.size());

        if (view_) {
            if (!output.empty()) std::memcpy(output.data(), view_ + offset, output.size());
            return;
        }
        read_positional(offset, output, skipped_prefix);
    }

private:
    void read_positional(std::uint64_t offset, std::span<char> output, std::uint64_t skipped_prefix) const
    {
        while (!output.empty()) {
            const auto count = (std::min)(output.size(), std::size_t{1} << 30);
#ifdef _WIN32
            // A separate event is required for each simultaneous OVERLAPPED
            // request. Reuse it across reads on this thread.
            struct Event
            {
                HANDLE value = CreateEventW(nullptr, TRUE, FALSE, nullptr);

                ~Event()
                {
                    if (value) CloseHandle(value);
                }
            };

            thread_local Event event;
            if (!event.value) fail("create read event", GetLastError());

            OVERLAPPED request{};
            request.Offset = static_cast<DWORD>(offset);
            request.OffsetHigh = static_cast<DWORD>(offset >> 32);
            request.hEvent = event.value;
            DWORD transferred{};
            if (!ReadFile(handle_, output.data(), static_cast<DWORD>(count), &transferred, &request)) {
                auto error = GetLastError();
                if (error != ERROR_IO_PENDING) fail("read", error);
                if (!GetOverlappedResult(handle_, &request, &transferred, TRUE)) fail("complete read", GetLastError());
            }
#else
            auto transferred = ::pread(handle_, output.data(), count, static_cast<off_t>(offset));
            if (transferred < 0) {
                if (errno == EINTR) continue;
                fail("read", errno);
            }
#endif
            if (static_cast<std::size_t>(transferred) == output.size()) return;
            if (!transferred) unexpected_eof(offset, skipped_prefix);
            output = output.subspan(static_cast<std::size_t>(transferred));
            offset += static_cast<std::uint64_t>(transferred);
            skipped_prefix = 0;
        }
    }

    void check_bounds(std::uint64_t offset, std::size_t size) const
    {
        if (offset > size_ || size > size_ - offset) out_of_bounds(offset);
    }

    [[noreturn]] static void buffer_too_small() { throw Error("Read buffer too small", Errc::invalid_state); }

    [[noreturn]] static void out_of_bounds(std::uint64_t offset)
    {
        throw Error("Read exceeds file length at byte " + std::to_string(offset), Errc::invalid_file);
    }

    [[noreturn]] void unexpected_eof(std::uint64_t offset, [[maybe_unused]] std::uint64_t skipped_prefix) const
    {
        // Windows reports EOF as an I/O error without a byte offset. POSIX pread
        // returns 0 even past EOF, so use the file length to locate EOF in a skipped prefix.
#ifndef _WIN32
        if (skipped_prefix) {
            struct stat status{};
            if (::fstat(handle_, &status) == 0 && status.st_size >= 0)
                offset = std::clamp(static_cast<std::uint64_t>(status.st_size), offset - skipped_prefix, offset);
        }
#endif
        throw Error("Unexpected end of file at byte " + std::to_string(offset), Errc::invalid_file);
    }

#ifdef _WIN32
    using Native = HANDLE;

    static Native invalid() noexcept { return INVALID_HANDLE_VALUE; }

    void close() noexcept
    {
        if (view_) UnmapViewOfFile(view_);
        if (handle_ != invalid()) CloseHandle(handle_);
    }
#else
    using Native = int;

    static Native invalid() noexcept { return -1; }

    void close() noexcept
    {
        if (view_) ::munmap(view_, static_cast<std::size_t>(size_));
        if (handle_ != invalid()) ::close(handle_);
    }
#endif
    Native handle_ = invalid();
    std::uint64_t size_{};
    char* view_{};

    [[noreturn]] static void fail(const char* operation, unsigned code)
    {
        throw Error(
            std::string("Cannot ") + operation + " file: " + std::system_category().message(static_cast<int>(code)),
            Errc::io);
    }
};
} // namespace fastbdf::detail
