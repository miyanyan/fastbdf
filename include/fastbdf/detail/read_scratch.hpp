#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace fastbdf::detail
{
// Metadata contains only indices. No borrowed output pointers or Reader state survive a read.
struct ReadScratch
{
    using Bounds = std::pair<std::uint64_t, std::uint64_t>;
    static constexpr std::size_t max_cached_bytes = 4 * 1024 * 1024;
    static constexpr std::size_t max_rows = 16384;

    std::vector<Bounds> bounds;
    std::vector<std::size_t> order;

    // A new request invalidates the previous span. Sparse groups finish decoding
    // their bytes before starting the next group or a nested single-channel read.
    std::span<char> bytes(std::size_t size)
    {
        if (size > max_cached_bytes) {
            oversized = std::make_unique_for_overwrite<char[]>(size);
            return {oversized.get(), size};
        }
        if (size > capacity) {
            storage = std::make_unique_for_overwrite<char[]>(size);
            capacity = size;
        }
        return {storage.get(), size};
    }

private:
    friend class ReadLease;
    bool busy = false;
    std::unique_ptr<char[]> storage, oversized;
    std::size_t capacity = 0;
};

// One cache across Readers, element types and output layouts on this thread.
// Re-entry and exceptionally long lists of repeated channels use call-local storage.
class ReadLease
{
    std::optional<ReadScratch> local_;

    ReadScratch& acquire(std::size_t rows)
    {
        thread_local ReadScratch cached;
        if (cached.busy || rows > ReadScratch::max_rows) return local_.emplace();
        cached.busy = true;
        return cached;
    }

public:
    ReadScratch& scratch;

    explicit ReadLease(std::size_t rows = 1)
        : scratch(acquire(rows))
    {
    }

    ReadLease(const ReadLease&) = delete;
    ReadLease& operator=(const ReadLease&) = delete;

    ~ReadLease()
    {
        if (local_) return;
        scratch.bounds.clear();
        scratch.order.clear();
        scratch.oversized.reset();
        scratch.busy = false;
    }
};
} // namespace fastbdf::detail
