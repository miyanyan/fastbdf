#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <numeric>
#include <span>
#include <string>
#include <vector>

#include <fastbdf/detail/record_duration.hpp>
#include <fastbdf/detail/sample_codec.hpp>
#include <fastbdf/detail/tal.hpp>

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

// Match Writer's file-order packing. A fractional record duration does not
// imply a fractional first timestamp, and later timestamps may change width.
inline std::size_t annotation_bytes(const RecordingInfo& info, std::span<const std::size_t> sizes, std::size_t records)
{
    record_onset(info, records - 1); // Check the last timestamp before opening the file.
    constexpr auto default_bytes = WriterOptions{}.annotation_bytes_per_signal;
    if (sizes.empty()) return default_bytes;
    const auto width = format_spec(info.format).sample_bytes;
    // Once the fractional timestamp repeats, the whole seconds can only
    // take more space. No need to scan a long file for a shorter timestamp.
    const std::size_t period = nanoseconds_per_second / std::gcd(info.record_duration.count(), nanoseconds_per_second);
    const auto fits = [&](std::size_t samples) {
        const auto capacity = samples * width;
        std::size_t available = 0;
        std::size_t record = 0;
        for (auto bytes : sizes) {
            if (bytes > capacity) return false;
            const auto first = record;
            while (bytes > available) {
                if (record == records || record - first == period) return false;
                available = capacity - timekeeping(info, record++).size();
            }
            available -= bytes;
        }
        return true;
    };

    std::size_t low = default_bytes / width;
    if (fits(low)) return default_bytes;
    std::size_t high = max_decimal_count(signal_header::samples_per_record);
    if (!fits(high)) return 0;
    while (low < high) {
        const auto mid = low + (high - low) / 2;
        if (fits(mid))
            high = mid;
        else
            low = mid + 1;
    }
    return low * width;
}

struct RecordGrid
{
    std::chrono::nanoseconds duration{};
    std::size_t annotation_bytes{};
};

// A whole recording can be split only at divisors of the sample count.
// Prefer one second, then the closest duration by ratio. Never pad samples.
inline RecordGrid record_grid(RecordingInfo info, std::size_t channels, std::size_t samples, double hz,
                              std::span<const Annotation> events)
{
    if (!channels || !samples) throw Error("Expected at least one channel and one sample");
    if (!(std::isfinite)(hz) || hz <= 0) throw Error("sample_rate_hz must be finite and positive");
    const bool plus = info.format == Format::edf_plus || info.format == Format::bdf_plus;
    if (channels > max_decimal_count(fixed_header::signal_count) - plus)
        throw Error("signal count including annotations exceeds four digits");
    if (!plus && !events.empty()) throw Error("Events require EDF+ or BDF+");

    constexpr auto max_samples = max_decimal_count(signal_header::samples_per_record);
    std::vector<std::size_t> sizes;
    sizes.reserve(events.size());
    for (const auto& event : events) {
        if (event.duration && event.duration->count() < 0) throw Error("negative annotation duration");
        if (!std::ranges::all_of(event.text, valid_annotation_byte))
            throw Error("Event text contains a control character forbidden in EDF+ annotations");
        sizes.push_back(annotation_tal(info, event).size());
    }

    RecordGrid grid;
    double best = std::numeric_limits<double>::infinity();
    const auto consider = [&](std::size_t count) {
        if (count > max_samples || samples / count > max_decimal_count(fixed_header::record_count)) return;
        const double seconds = static_cast<double>(count) / hz;
        const double score = (std::max)(seconds, 1 / seconds);
        if (score >= best || seconds > max_record_seconds) return;

        // The eight-byte duration field has room for at most six decimal places.
        const auto us = std::chrono::microseconds{std::llround(seconds * 1e6)};
        if (samples_at(hz, us) != count || format_seconds(us, false).size() > fixed_header::record_duration.width)
            return;

        info.record_duration = us;
        const auto bytes = plus ? annotation_bytes(info, sizes, samples / count) : 0;
        if (plus && !bytes) return;
        grid = {us, bytes};
        best = score;
    };
    if (hz <= max_samples && std::trunc(hz) == hz && samples % static_cast<std::size_t>(hz) == 0)
        consider(static_cast<std::size_t>(hz));
    for (std::size_t n = 1; best > 1 && n <= samples / n && n <= max_samples; ++n) {
        if (samples % n) continue;
        consider(samples / n);
        consider(n);
    }
    if (grid.duration == std::chrono::nanoseconds::zero())
        throw Error("Cannot fit the samples and events at sample_rate_hz in whole EDF/BDF records without padding");
    return grid;
}

} // namespace fastbdf::detail
