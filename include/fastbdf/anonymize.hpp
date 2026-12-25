#pragma once

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <system_error>
#include <vector>

#include <fastbdf/detail/file_source.hpp>
#include <fastbdf/detail/header_layout.hpp>
#include <fastbdf/detail/read_header.hpp>
#include <fastbdf/types.hpp>

namespace fastbdf
{
namespace detail
{
// Validate the same open file we will modify, without scanning Plus records for timing.
struct EditableHeader
{
    std::fstream& stream;

    std::uint64_t size() const
    {
        stream.seekg(0, std::ios::end);
        const auto end = stream.tellg();
        if (end < 0) throw Error("Cannot determine file size", Errc::io);
        return static_cast<std::uint64_t>(end);
    }

    void read_at(std::uint64_t offset, std::span<char> bytes) const
    {
        stream.seekg(static_cast<std::streamoff>(offset));
        stream.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!stream) throw Error("Cannot read complete header", stream.eof() ? Errc::invalid_file : Errc::io);
    }
};

inline std::string anonymous_identification(const auto& file)
try {
    const auto format = read_header(file, RecordCountPolicy::strict).info.format;
    const bool plus = format == Format::edf_plus || format == Format::bdf_plus;
    return fixed_header::patient.encode(plus ? "X X X X" : "") +
           fixed_header::recording.encode(plus ? "Startdate 01-JAN-2000 X X X" : "") +
           fixed_header::start_date.encode("01.01.00") + fixed_header::start_time.encode("00.00.00");
}
catch (const Error& error) {
    if (error.code() == Errc::io) throw;
    throw Error(error.what(), Errc::invalid_file);
}
} // namespace detail

/// Copy a recording to a new file, clearing patient and recording IDs and replacing the start
/// date and whole seconds with 2000-01-01 00:00:00. Signal headers and annotation text are unchanged.
inline void anonymize(const std::filesystem::path& source, const std::filesystem::path& destination)
{
    const detail::FileSource file(source);
    const auto replacement = detail::anonymous_identification(file);
    constexpr std::uint64_t block_size = 1 << 20;
    std::vector<char> buffer(static_cast<std::size_t>((std::min)(file.size(), block_size)));

    // Exclusive creation also rejects aliases of the source. Never write the original IDs to disk.
#ifdef _WIN32
    std::FILE* output = nullptr;
    _wfopen_s(&output, destination.c_str(), L"wbx");
#else
    auto* output = std::fopen(destination.c_str(), "wbx");
#endif
    if (!output) throw Error("Cannot create anonymized file: " + std::generic_category().message(errno), Errc::io);
    try {
        for (std::uint64_t offset = 0; offset < file.size();) {
            const auto count = (std::min)(block_size, file.size() - offset);
            auto block = std::span{buffer}.first(static_cast<std::size_t>(count));
            file.read_at(offset, block);
            if (offset == 0)
                std::copy(replacement.begin(), replacement.end(), block.begin() + detail::fixed_header::patient.offset);
            if (std::fwrite(block.data(), 1, block.size(), output) != block.size())
                throw Error("Cannot write anonymized file", Errc::io);
            offset += count;
        }
        const int result = std::fclose(output);
        output = nullptr;
        if (result != 0) throw Error("Cannot close anonymized file", Errc::io);
    }
    catch (...) {
        if (output) std::fclose(output);
        std::error_code ignored;
        std::filesystem::remove(destination, ignored);
        throw;
    }
}

/// Apply the same header edit to the original file. Requires exclusive use. The write is not atomic.
inline void anonymize_in_place(const std::filesystem::path& path)
{
    std::fstream stream(path, std::ios::binary | std::ios::in | std::ios::out);
    if (!stream) throw Error("Cannot open recording for update", Errc::io);
    const auto replacement = detail::anonymous_identification(detail::EditableHeader{stream});
    stream.seekp(detail::fixed_header::patient.offset);
    stream.write(replacement.data(), static_cast<std::streamsize>(replacement.size()));
    stream.close();
    if (!stream) throw Error("Cannot update recording header", Errc::io);
}
} // namespace fastbdf
