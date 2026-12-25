#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

#include <fastbdf/detail/read_header.hpp>
#include <fastbdf/detail/sample_time.hpp>
#include <fastbdf/matrix_view.hpp>
#include <fastbdf/types.hpp>

namespace fastbdf::detail
{

// Prefer per-channel reads when the requested data occupies under roughly
// one quarter of a record. Otherwise amortize I/O across whole records.
inline constexpr unsigned sparse_read_divisor = 4;
inline constexpr std::uint64_t target_batch_bytes = 8 * 1024 * 1024;

enum class WindowRead
{
    per_channel,
    adjacent_channels,
    file_order_groups,
    whole_records
};

// Resolve every requested row and the records it touches before modifying any output.
struct WindowPlan
{
    std::vector<SampleBounds> bounds;
    std::uint64_t selected_bytes{};
    std::uint64_t first_record;
    std::uint64_t end_record{};
    bool mixed_rates{};
    WindowRead strategy = WindowRead::per_channel;

    WindowPlan(const SampleTimeline& timeline, std::span<const std::size_t> signals, auto range,
               std::size_t max_samples)
        : first_record(timeline.header.records)
    {
        if (signals.empty()) SampleTimeline::validate_range(range);
        bounds.reserve(signals.size());
        std::uint32_t previous_spr = 0;
        for (auto id : signals) {
            const auto spr = timeline.header.channel(id).spec.samples_per_record;
            selected_bytes += product(spr, timeline.header.width);
            // Equal sample rates share sample and record bounds, including across gaps.
            if (!bounds.empty() && spr == previous_spr) {
                bounds.push_back(bounds.back());
                continue;
            }
            if (!bounds.empty()) mixed_rates = true;
            previous_spr = spr;
            const auto [lo, hi] = timeline.sample_bounds(id, range);
            if (hi - lo > max_samples) throw Error("Requested window too large");

            bounds.push_back({lo, hi});
            if (lo < hi) {
                first_record = (std::min)(first_record, lo / spr);
                end_record = (std::max)(end_record, (hi - 1) / spr + 1);
            }
        }

        if (empty()) return;
        // Equal sample indices can span widely separated records at different rates.
        if constexpr (std::same_as<decltype(range), SampleRange>) {
            if (mixed_rates && (range.start != 0 || range.stop.has_value())) return;
        }
        strategy = choose_strategy(timeline.header, signals);
    }

    bool empty() const noexcept { return first_record >= end_record; }

    template<class T>
    void prepare(MatrixView<T> out) const
    {
        if (mixed_rates) throw Error("Matrix channels must have the same sampling rate");
        if (out.channels() != bounds.size()) throw Error("Matrix must have one row per requested signal");
        for (const auto& [first, end] : bounds)
            if (out.samples() != end - first)
                throw Error("Matrix columns must match each channel's window sample count");
    }

    template<class T>
    void prepare(std::vector<std::vector<T>>& out) const
    {
        out.resize(bounds.size());
        for (std::size_t i = 0; i < bounds.size(); ++i) {
            const auto& [begin, end] = bounds[i];
            out[i].resize(static_cast<std::size_t>(end - begin));
        }
    }

    template<class T>
    void prepare(std::span<const std::span<T>> out) const
    {
        if (out.size() != bounds.size()) throw Error("Window output must have one row per requested signal");
        for (std::size_t i = 0; i < bounds.size(); ++i) {
            const auto& [begin, end] = bounds[i];
            if (out[i].size() != end - begin) throw Error("Window output length differs from native sample count");
        }
        if (overlapping_rows(out)) throw Error("Window output rows overlap");
    }

private:
    WindowRead choose_strategy(const ReadHeader& header, std::span<const std::size_t> signals) const
    {
        if (signals.size() == 1) return WindowRead::per_channel;
        if (selected_bytes >= header.record_bytes / sparse_read_divisor) return WindowRead::whole_records;
        if (end_record - first_record < 3 || selected_bytes > target_batch_bytes) return WindowRead::per_channel;

        // Adjacent channels in request order share one contiguous read per record.
        bool all_adjacent = true;
        bool can_group_in_file_order = false;
        for (std::size_t i = 1; i < signals.size(); ++i) {
            const auto& left = header.channel(signals[i - 1]);
            const auto end = left.offset + product(left.spec.samples_per_record, header.width);
            const auto next = header.channel(signals[i]).offset;
            if (end != next) all_adjacent = false;
            if (end >= next) can_group_in_file_order = true;
            if (!all_adjacent && can_group_in_file_order) break;
        }
        if (all_adjacent) return WindowRead::adjacent_channels;
        if (!can_group_in_file_order) return WindowRead::per_channel;

        return WindowRead::file_order_groups;
    }

    template<class T>
    static bool overlapping_rows(std::span<const std::span<T>> rows)
    {
        std::vector<std::span<T>> sorted;
        sorted.reserve(rows.size());
        for (auto row : rows)
            if (!row.empty()) sorted.push_back(row);

        std::ranges::sort(sorted, std::less<>{}, &std::span<T>::data);
        return std::ranges::adjacent_find(
                   sorted, [](auto a, auto b) { return std::less<>{}(b.data(), a.data() + a.size()); }) != sorted.end();
    }
};

} // namespace fastbdf::detail
