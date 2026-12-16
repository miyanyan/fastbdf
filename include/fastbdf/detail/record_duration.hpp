#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <span>

#include <fastbdf/detail/header_layout.hpp>
#include <fastbdf/detail/time.hpp>

namespace fastbdf::detail
{

// Converting a duration to seconds and multiplying by Hz each round once.
// Allow for those errors at both the base period and its multiple during
// planning. Every selected or explicit duration must pass the tighter check.
inline constexpr double sample_tolerance = 4 * std::numeric_limits<double>::epsilon();
inline constexpr double period_tolerance = sample_tolerance + 2 * std::numeric_limits<double>::epsilon();

// Zero means the count is outside the field range or too far from an integer.
inline std::uint32_t samples_at(double hz, std::chrono::nanoseconds duration, double tolerance = sample_tolerance)
{
    const auto samples = hz * std::chrono::duration<double>(duration).count();
    const auto count = std::round(samples);
    if (count >= 1 && count <= max_decimal_count(signal_header::samples_per_record) &&
        std::abs(samples - count) <= tolerance * count)
        return static_cast<std::uint32_t>(count);
    return 0;
}

// For a tick of 1/scale seconds, a channel at p/q samples per tick needs
// a multiple of q ticks. Use continued fractions until the count is integral
// to floating-point precision. Bound every denominator by the header width.
inline std::int64_t period_ticks(double hz, std::int64_t scale, std::int64_t limit)
{
    using namespace std::chrono;
    const nanoseconds tick{nanoseconds_per_second / scale};
    double a = static_cast<double>(scale);
    double b = std::fmod(hz, a);
    std::int64_t previous = 0, current = 1;
    while (!samples_at(hz, tick * current, period_tolerance)) {
        if (b == 0) return 0;
        const double quotient = std::floor(a / b);
        if (quotient > (limit - previous) / current) return 0;
        const auto next = static_cast<std::int64_t>(quotient) * current + previous;
        previous = current;
        current = next;
        const double remainder = std::fmod(a, b);
        a = b;
        b = remainder;
    }
    return current;
}

inline std::chrono::nanoseconds choose_record_duration(std::span<const SignalSpec> signals, std::size_t budget)
{
    using namespace std::chrono;
    const auto sample_count = [&](nanoseconds duration, double tolerance = sample_tolerance) -> std::size_t {
        std::size_t total = 0;
        for (const auto& signal : signals) {
            const auto n = samples_at(signal.sample_rate_hz, duration, tolerance);
            if (!n || n > budget - total) return 0;
            total += n;
        }
        return total;
    };

    constexpr seconds second{1};
    if (signals.empty() || sample_count(second)) return second;

    // Eight characters allow eight integer digits or seven digits plus a
    // decimal point. Sub-second values also need the leading zero.
    constexpr std::int64_t max_digits = max_decimal_count(fixed_header::record_duration);
    nanoseconds subdivision{}, closest{};
    for (std::int64_t scale = 1; scale <= 1'000'000; scale *= 10) {
        const auto limit = scale == 1 ? max_digits : max_digits / 10;
        std::int64_t step = 1;
        for (const auto& signal : signals) {
            const auto period = period_ticks(signal.sample_rate_hz, scale, limit);
            // Both factors are bounded by 99,999,999, so the LCM fits in int64_t.
            step = std::lcm(step, period);
            if (!step || step > limit) break;
        }
        if (!step || step > limit) continue;
        const nanoseconds tick{nanoseconds_per_second / scale};
        const auto period = tick * step;
        const auto count = sample_count(period, period_tolerance);
        if (!count) continue;

        const auto max_multiple = (std::min)(limit / step, static_cast<std::int64_t>(budget / count));
        // Test multiples in order of distance from one second. Rounding can
        // make a multiple valid even if the base period itself fails.
        auto lower = (std::min)(scale / step, max_multiple);
        auto upper = lower + 1;
        while (lower > 0 || upper <= max_multiple) {
            const bool take_upper =
                lower == 0 || (upper <= max_multiple && upper * step - scale <= scale - lower * step);
            const auto multiple = take_upper ? upper++ : lower--;
            const auto candidate = period * multiple;
            if (closest.count() && abs(candidate - second) >= abs(closest - second)) break;
            if (sample_count(candidate)) {
                if (scale == 1) return candidate;
                closest = candidate;
                break;
            }
        }

        // Prefer the largest exact subdivision of a second, e.g. 250 ms for
        // 64 EDF+ channels at 1000 Hz. Only divisors of scale / step qualify.
        if (scale % step) continue;
        const auto per_second = scale / step;
        const auto consider = [&](std::int64_t factor) {
            const auto candidate = period * factor;
            if (factor <= max_multiple && candidate > subdivision && sample_count(candidate)) subdivision = candidate;
        };
        for (std::int64_t i = 1; i * i <= per_second; ++i) {
            if (per_second % i) continue;
            consider(i);
            consider(per_second / i);
        }
    }
    if (subdivision.count()) return subdivision;
    if (closest.count()) return closest;
    throw Error("No exact record duration fits all sample rates and the record size limit");
}

} // namespace fastbdf::detail
