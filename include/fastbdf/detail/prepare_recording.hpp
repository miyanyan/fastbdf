#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <ranges>
#include <span>
#include <string>
#include <system_error>
#include <utility>

#include <fastbdf/detail/header_layout.hpp>
#include <fastbdf/detail/record_duration.hpp>
#include <fastbdf/detail/sample_codec.hpp>
#include <fastbdf/detail/tal.hpp>
#include <fastbdf/types.hpp>

namespace fastbdf::detail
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

// Check that the whole recording fits before Writer opens the destination.
inline void validate_recording_size(const RecordingInfo& info, std::size_t samples,
                                    std::span<const Annotation> annotations)
{
    const auto per_record = samples_at(info.signals.front().sample_rate_hz, info.record_duration);
    if (!per_record || samples % per_record) throw Error("Expected whole records at the requested sample rate");
    const auto records = samples / per_record;
    if (records > max_decimal_count(fixed_header::record_count)) throw Error("EDF record count exceeds eight digits");
    const bool plus = info.format == Format::edf_plus || info.format == Format::bdf_plus;
    if (plus) record_onset(info, records - 1);
    if (!annotations.empty()) {
        if (!plus) throw Error("annotations require EDF+ or BDF+");
        AnnotationCursor cursor;
        for (const auto& annotation : annotations) {
            if (annotation.duration && annotation.duration->count() < 0) throw Error("negative annotation duration");
            if (!std::ranges::all_of(annotation.text, valid_annotation_byte))
                throw Error("Annotation text contains a forbidden control character");
            const auto bytes = annotation_tal(info, annotation).size();
            if (!cursor.reserve(info, {}, records, bytes)) throw annotation_capacity_error(info, {}, bytes);
        }
    }
}

// Move labels into the signal specifications, leaving annotations for Writer to emit.
template<class Channel>
RecordingInfo prepare_recording(const std::filesystem::path& path, std::span<const Channel> rows, double sample_rate_hz,
                                WriteMetadata& metadata)
{
    using T = std::ranges::range_value_t<const Channel>;
    if (rows.empty()) throw Error("Expected at least one channel");
    if (!metadata.labels.empty() && metadata.labels.size() != rows.size())
        throw Error("Expected one label per channel");

    const auto samples = std::ranges::size(rows.front());
    if (!samples) throw Error("Expected at least one sample");
    RecordingInfo info{.format = metadata.format ? *metadata.format : format_from_path(path), .start = metadata.start};
    info.signals.reserve(rows.size());
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const std::span<const T> channel{rows[i]};
        if (channel.size() != samples) throw Error("Expected the same sample count for every channel");
        info.add_signal(
            {.label = metadata.labels.empty() ? "Ch" + std::to_string(i + 1) : std::move(metadata.labels[i]),
             .unit = metadata.unit,
             .physical_range = sample_range(channel, info.format),
             .sample_rate_hz = sample_rate_hz});
    }

    info.record_duration = choose_record_duration(info.signals);
    validate_recording_size(info, samples, metadata.annotations);
    return info;
}

} // namespace fastbdf::detail
