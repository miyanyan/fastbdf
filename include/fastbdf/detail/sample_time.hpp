#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

#include <fastbdf/detail/read_header.hpp>
#include <fastbdf/types.hpp>

namespace fastbdf::detail
{

struct SampleBounds
{
    std::uint64_t first;
    std::uint64_t end;
};

// Borrow the recording's time grid for one lookup or window. Only discontinuous
// recordings need an onset per record.
struct SampleTimeline
{
    const ReadHeader& header;
    std::span<const std::chrono::nanoseconds> onsets;

    std::chrono::nanoseconds record_start(std::uint64_t record) const
    {
        if (record >= header.records) throw Error("Record index out of range");
        if (header.discontinuous) return onsets[static_cast<std::size_t>(record)] - header.info.subsecond();

        const auto duration = header.info.record_duration.count();
        if (duration && record > static_cast<std::uint64_t>((std::chrono::nanoseconds::max)().count() / duration))
            throw Error("Record start exceeds nanosecond range");
        return std::chrono::nanoseconds{static_cast<std::int64_t>(record) * duration};
    }

    SampleTime sample_time(std::size_t id, std::uint64_t index) const
    {
        const auto samples = header.channel(id).spec.samples_per_record;
        const auto start = record_start(index / samples);
        auto offset = time_within_record(static_cast<std::uint32_t>(index % samples), samples,
                                         header.info.record_duration.count());
        if (offset.whole_nanoseconds > (std::chrono::nanoseconds::max)() - start)
            throw Error("Sample time exceeds nanosecond range");
        offset.whole_nanoseconds += start;
        return offset;
    }

    std::uint64_t sample_index_at_or_after(std::size_t id, std::chrono::nanoseconds time) const
    {
        const auto spr = header.channel(id).spec.samples_per_record;
        if (time < std::chrono::nanoseconds::zero()) throw Error("Negative sample lookup time");
        if (!header.records) return 0;

        const auto duration = header.info.record_duration.count();
        std::uint64_t record;
        if (header.discontinuous) {
            auto next = std::upper_bound(onsets.begin(), onsets.end(), time,
                                         [&](std::chrono::nanoseconds t, std::chrono::nanoseconds onset) {
                                             return t < onset - header.info.subsecond();
                                         });
            record = static_cast<std::uint64_t>(next - onsets.begin() - 1);
        }
        else {
#if defined(__GNUC__) || defined(__clang__)
            // On a continuous grid a checked multiply gives the absolute sample directly.
            std::uint64_t scaled;
            if (!__builtin_mul_overflow(static_cast<std::uint64_t>(time.count()), spr, &scaled)) {
                const auto period = static_cast<std::uint64_t>(duration);
                const auto index = scaled / period + (scaled % period != 0);
                return (std::min)(index, product(header.records, spr));
            }
#endif
            record = static_cast<std::uint64_t>(time.count() / duration);
        }
        if (record >= header.records) return product(header.records, spr);

        const auto delta = time - record_start(record);
        if (delta >= header.info.record_duration) return (record + 1) * spr;
        return record * spr + sample_offset_at_or_after(delta, spr, static_cast<std::uint64_t>(duration));
    }

    static void validate_range(TimeRange range)
    {
        if (range.begin.count() < 0 || range.end < range.begin) throw Error("Invalid time range");
    }

    static void validate_range(SampleRange range)
    {
        if (range.stop && *range.stop < range.start) throw Error("Invalid sample range");
    }

    SampleBounds sample_bounds(std::size_t channel, TimeRange range) const
    {
        validate_range(range);
        return {sample_index_at_or_after(channel, range.begin), sample_index_at_or_after(channel, range.end)};
    }

    SampleBounds sample_bounds(std::size_t channel, SampleRange range) const
    {
        validate_range(range);
        const auto total = product(header.records, header.channel(channel).spec.samples_per_record);
        if (range.start > total) throw Error("Sample offset out of range");
        return {range.start, (std::min)(range.stop.value_or(total), total)};
    }

private:
    // For index < samples, the whole part fits within duration. The leftover
    // product fits in 64 bits because both factors fit in 32 bits.
    static SampleTime time_within_record(std::uint32_t index, std::uint32_t samples, std::uint64_t duration)
    {
        const auto part = index * (duration % samples);
        const auto whole = index * (duration / samples) + part / samples;
        return {std::chrono::nanoseconds{static_cast<std::chrono::nanoseconds::rep>(whole)},
                static_cast<std::uint32_t>(part % samples), samples};
    }

    // First sample at or after elapsed nanoseconds within a record.
    static std::uint64_t sample_offset_at_or_after(std::chrono::nanoseconds elapsed_time, std::uint32_t samples,
                                                   std::uint64_t duration)
    {
        const auto elapsed = static_cast<std::uint64_t>(elapsed_time.count());
        if (elapsed <= (std::numeric_limits<std::uint64_t>::max)() / samples) {
            const auto product = elapsed * samples;
            return product / duration + (product % duration != 0);
        }

        // For an integer nanosecond target, comparing whole nanoseconds is exact.
        std::uint32_t first = 0;
        std::uint32_t last = samples;
        while (first < last) {
            const auto i = first + (last - first) / 2;
            if (time_within_record(i, samples, duration).whole_nanoseconds < elapsed_time)
                first = i + 1;
            else
                last = i;
        }
        return first;
    }
};

} // namespace fastbdf::detail
