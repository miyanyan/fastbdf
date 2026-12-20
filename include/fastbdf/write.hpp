#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <fastbdf/detail/recording_plan.hpp>
#include <fastbdf/writer.hpp>

namespace fastbdf
{

/// Metadata for write(). Use Writer for per-channel settings or streaming.
struct WriteOptions
{
    std::vector<std::string> labels; ///< Empty selects Ch1, Ch2, ... in file order.
    std::string unit; ///< Physical unit shared by all channels.
    std::vector<Annotation> events; ///< UTF-8 events relative to the recording start, Plus formats only.
    std::optional<Format> format; ///< By default .edf selects EDF+ and .bdf selects BDF+.
    std::chrono::sys_time<std::chrono::nanoseconds> start = std::chrono::system_clock::now();
};

/// Create or overwrite a complete recording from equal-length channels in file order.
/// Integer samples are digital codes. Each floating-point channel gets its own calibration.
/// Validate the input before opening the file and close it before returning. I/O errors
/// can leave a partial file. No samples are padded or dropped.
template<class R>
    requires std::ranges::contiguous_range<const R> && std::ranges::sized_range<const R> &&
             SampleRange<std::ranges::range_value_t<const R>>
void write(const std::filesystem::path& path, const R& channels, double sample_rate_hz, WriteOptions options = {})
{
    using Channel = std::ranges::range_value_t<const R>;
    using T = std::ranges::range_value_t<const Channel>;
    const std::span<const Channel> rows{channels};
    if (rows.empty()) throw Error("Expected at least one channel");
    if (!options.labels.empty() && options.labels.size() != rows.size()) throw Error("Expected one label per channel");

    const auto samples = std::ranges::size(rows.front());
    RecordingInfo info{.format = options.format ? *options.format : detail::format_from_path(path),
                       .start = options.start};
    const auto grid = detail::record_grid(info, rows.size(), samples, sample_rate_hz, options.events);
    info.record_duration = grid.duration;
    info.signals.reserve(rows.size());
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const std::span<const T> channel{rows[i]};
        if (channel.size() != samples) throw Error("Expected the same sample count for every channel");
        info.add_signal({.label = options.labels.empty() ? "Ch" + std::to_string(i + 1) : std::move(options.labels[i]),
                         .unit = options.unit,
                         .physical_range = detail::sample_range(channel, info.format),
                         .sample_rate_hz = sample_rate_hz});
    }

    auto writer = Writer::create(path, std::move(info), {.annotation_bytes_per_signal = grid.annotation_bytes});
    for (auto& event : options.events)
        writer.add_annotation(std::move(event));
    writer.write_signals(rows);
    writer.close();
}

/// Write a single channel of contiguous samples.
template<SampleRange R>
void write(const std::filesystem::path& path, const R& samples, double sample_rate_hz, WriteOptions options = {})
{
    using T = std::ranges::range_value_t<const R>;
    write(path, std::array{std::span<const T>{samples}}, sample_rate_hz, std::move(options));
}

} // namespace fastbdf
