#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <vector>

#include <fastbdf/detail/tal.hpp>
#include <fastbdf/detail/write_header.hpp>

namespace fastbdf::detail
{

struct RecordGrid
{
    std::uint32_t samples_per_record{};
    std::chrono::nanoseconds duration{};
};

// A whole recording can be split only at divisors of the sample count.
// Prefer one second, then the closest duration by ratio. Never pad samples.
inline RecordGrid record_grid(std::size_t samples, double hz, std::size_t max_samples)
{
    if (!samples) throw Error("Expected at least one sample");
    if (!(std::isfinite)(hz) || hz <= 0) throw Error("sample_rate_hz must be finite and positive");
    RecordGrid grid;
    double best = std::numeric_limits<double>::infinity();
    const auto consider = [&](std::size_t count) {
        if (count > max_samples || samples / count > max_decimal_count(fixed_header::record_count)) return;
        const double seconds = static_cast<double>(count) / hz;
        const double score = (std::max)(seconds, 1 / seconds);
        if (score >= best || seconds > max_decimal_count(fixed_header::record_duration)) return;

        // The eight-byte duration field has room for at most six decimal places.
        const auto us = std::chrono::microseconds{std::llround(seconds * 1e6)};
        const double resolved = hz * std::chrono::duration<double>(us).count();
        if (std::abs(resolved - count) > 4 * std::numeric_limits<double>::epsilon() * count ||
            format_seconds(us, false).size() > fixed_header::record_duration.width)
            return;
        grid = {static_cast<std::uint32_t>(count), us};
        best = score;
    };
    if (hz <= max_samples && std::trunc(hz) == hz && samples % static_cast<std::size_t>(hz) == 0)
        consider(static_cast<std::size_t>(hz));
    for (std::size_t n = 1; best > 1 && n <= samples / n && n <= max_samples; ++n) {
        if (samples % n) continue;
        consider(samples / n);
        consider(n);
    }
    if (!grid.samples_per_record)
        throw Error("Cannot represent this sample count at sample_rate_hz in whole EDF/BDF records without padding");
    return grid;
}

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

// Each event must fit entirely in one record. Leave room for the longest
// possible timestamp, then find the smallest whole-sample capacity that fits.
inline std::size_t annotation_bytes(const RecordingInfo& info, std::span<const Annotation> events, std::size_t records)
{
    const auto last = record_onset(info, records - 1);
    const auto default_bytes = WriterOptions{}.annotation_bytes_per_signal;
    if (events.empty()) return default_bytes;
    // Fractional steps may need all nine decimal places before the final record.
    const auto timing =
        info.record_duration % std::chrono::seconds{1} == std::chrono::nanoseconds::zero()
            ? timekeeping(info, records - 1).size()
            : std::to_string(last.count() / nanoseconds_per_second).size() + sizeof("+.123456789\x14\x14");
    std::vector<std::size_t> sizes;
    sizes.reserve(events.size());
    for (const auto& event : events)
        sizes.push_back(annotation_tal(info, event).size());

    const auto width = format_spec(info.format).sample_bytes;
    const auto fits = [&](std::size_t samples) {
        const auto payload = samples * width - timing;
        std::size_t available = 0;
        std::size_t used = 0;
        for (auto bytes : sizes) {
            if (bytes > available) {
                if (bytes > payload || ++used > records) return false;
                available = payload;
            }
            available -= bytes;
        }
        return true;
    };

    std::size_t low = default_bytes / width;
    if (fits(low)) return default_bytes;
    std::size_t high = edflib_limits::samples_per_record_limit;
    while (low < high) {
        const auto mid = low + (high - low) / 2;
        if (fits(mid))
            high = mid;
        else
            low = mid + 1;
    }
    if (!fits(low)) throw Error("Events exceed the EDF/BDF record size limit");
    return low * width;
}

} // namespace fastbdf::detail
