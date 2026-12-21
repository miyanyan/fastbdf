#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <fastbdf/writer.hpp>

namespace fastbdf
{

namespace detail
{
// Try the most significant digits that fit the header. When rounding would
// clip a sample, try the adjacent decimal on the outside of the range.
inline double physical_bound(double value, bool upper)
{
    if (value == 0) return 0;
    std::array<char, signal_header::physical_min.width> buf{};
    const auto exponent = std::floor(std::log10(std::abs(value)));
    for (int digits = static_cast<int>(buf.size()); digits > 0; --digits) {
        const auto step = std::pow(10., exponent - digits + 1);
        for (const double candidate : {value, upper ? value + step : value - step}) {
            if (!(std::isfinite)(candidate)) continue;
            const auto text =
                std::to_chars(buf.data(), buf.data() + buf.size(), candidate, std::chars_format::general, digits);
            if (text.ec != std::errc{}) continue;
            double bound{};
            const auto result = std::from_chars(buf.data(), text.ptr, bound);
            if (result.ec == std::errc{} && (upper ? bound >= value : bound <= value)) return bound;
        }
    }
    throw Error("Cannot represent physical sample range in the EDF/BDF header");
}

inline Format format_from_path(const std::filesystem::path& path)
{
    auto extension = path.extension().string();
    for (auto& c : extension)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (extension == ".edf") return Format::edf_plus;
    if (extension == ".bdf") return Format::bdf_plus;
    throw Error("Use an .edf or .bdf filename or specify format explicitly");
}

template<class T>
PhysicalRange sample_range(std::span<const T> channel, Format format)
{
    validate_finite_samples(channel);
    const auto [low, high] = std::ranges::minmax(channel);
    if constexpr (DigitalSample<T>) {
        const auto range = format_spec(format).digital_range;
        if (low < range.min || high > range.max) throw Error("Digital sample outside the selected file format's range");
        return {static_cast<double>(range.min), static_cast<double>(range.max)};
    }
    else {
        if (low == high) {
            if (low == 0) return {0, 1};
            return low > 0 ? PhysicalRange{0, physical_bound(high, true)}
                           : PhysicalRange{physical_bound(low, false), 0};
        }
        return {physical_bound(low, false), physical_bound(high, true)};
    }
}

} // namespace detail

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
/// Supply whole records using Writer's default duration and annotation capacity.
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
    if (!samples) throw Error("Expected at least one sample");
    RecordingInfo info{.format = options.format ? *options.format : detail::format_from_path(path),
                       .start = options.start};
    info.signals.reserve(rows.size());
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const std::span<const T> channel{rows[i]};
        if (channel.size() != samples) throw Error("Expected the same sample count for every channel");
        info.add_signal({.label = options.labels.empty() ? "Ch" + std::to_string(i + 1) : std::move(options.labels[i]),
                         .unit = options.unit,
                         .physical_range = detail::sample_range(channel, info.format),
                         .sample_rate_hz = sample_rate_hz});
    }

    // Use the same duration and event packing as Writer before truncating the destination.
    info.record_duration = detail::choose_record_duration(info.signals);
    const auto per_record = detail::samples_at(info.signals.front().sample_rate_hz, info.record_duration);
    if (!per_record || samples % per_record) throw Error("Expected whole records at the requested sample rate");
    const auto records = samples / per_record;
    if (records > detail::max_decimal_count(detail::fixed_header::record_count))
        throw Error("EDF record count exceeds eight digits");
    const bool plus = info.format == Format::edf_plus || info.format == Format::bdf_plus;
    if (plus) detail::record_onset(info, records - 1);
    if (!options.events.empty()) {
        if (!plus) throw Error("Events require EDF+ or BDF+");
        for (const auto& event : options.events) {
            if (event.duration && event.duration->count() < 0) throw Error("negative annotation duration");
            if (!std::ranges::all_of(event.text, detail::valid_annotation_byte))
                throw Error("Event text contains a control character forbidden in EDF+ annotations");
        }
        detail::plan_annotation_blocks(info, {}, options.events, records);
    }

    auto writer = Writer::create(path, std::move(info));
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
