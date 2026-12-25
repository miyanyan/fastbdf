#pragma once

#include <cstddef>
#include <ranges>
#include <span>
#include <string>
#include <variant>
#include <vector>

#include <fastbdf/detail/sample_codec.hpp>
#include <fastbdf/detail/write_header.hpp>
#include <fastbdf/types.hpp>

namespace fastbdf::detail
{

// Borrow the caller's rows only for the duration of a batch write. Homogeneous
// rows and mixed sample variants share the same native-rate record layout.
template<class Channel>
struct SignalBatch
{
    std::span<const Channel> channels;
    std::span<const SignalSpec> signals;

    std::size_t record_count() const
    {
        if (channels.size() != signals.size()) throw Error("expected one sample array per waveform channel");

        std::size_t records = 0;
        for (std::size_t i = 0; i < channels.size(); ++i) {
            const auto size = visit_samples([](auto values) { return values.size(); }, channels[i]);
            const auto per_record = signals[i].samples_per_record;
            if (size % per_record)
                throw Error("channel " + std::to_string(i) + " has " + std::to_string(size) +
                            " samples; expected a multiple of " + std::to_string(per_record));

            const auto count = size / per_record;
            if (i && count != records)
                throw Error("channel " + std::to_string(i) + " has " + std::to_string(count) + " records; expected " +
                            std::to_string(records));
            records = count;
        }
        return records;
    }

    void validate_finite() const
    {
        for (const auto& channel : channels)
            visit_samples([](auto values) { validate_finite_samples(values); }, channel);
    }

    // Leave the annotation slots for the writer, which owns the pending TALs.
    void encode_chunk(const WriteLayout& layout, std::size_t first, std::size_t count, std::vector<char>& buffer) const
    {
        buffer.resize(count * layout.record_bytes);
        std::size_t offset = 0;
        for (std::size_t i = 0; i < channels.size(); ++i) {
            if (i == layout.annotation_index) offset += layout.record_bytes - layout.data_bytes;
            const auto& signal = signals[i];
            const auto n = signal.samples_per_record;
            visit_samples(
                [&](auto values) {
                    for (std::size_t j = 0; j < count; ++j) {
                        auto* dest = buffer.data() + j * layout.record_bytes + offset;
                        encode_channel(layout.sample_bytes, values.subspan((first + j) * n, n), signal, dest);
                    }
                },
                channels[i]);
            offset += n * layout.sample_bytes;
        }
    }

private:
    template<class F>
    static auto visit_samples(F fn, const Channel& channel)
    {
        if constexpr (std::ranges::contiguous_range<const Channel>) {
            using T = std::ranges::range_value_t<const Channel>;
            return fn(std::span<const T>{channel});
        }
        else {
            return std::visit(fn, channel);
        }
    }
};

} // namespace fastbdf::detail
