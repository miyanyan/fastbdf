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

inline std::chrono::nanoseconds choose_record_duration(std::span<SignalSpec> signals, std::size_t budget)
{
    using namespace std::chrono;
    if (signals.empty()) return seconds{1};

    constexpr std::int64_t max_seconds = max_decimal_count(fixed_header::record_duration);
    constexpr std::int64_t micros_per_second = 1'000'000;
    std::int64_t whole = 1, divisions = micros_per_second;
    for (auto& signal : signals) {
        auto& hz = signal.sample_rate_hz;
        const auto integer = std::round(hz);
        if (integer >= 1 && std::abs(hz - integer) < 1e-12) {
            // A whole rate has period 1 / Hz. Even the shortest record must fit.
            if (integer > static_cast<double>(budget) * micros_per_second)
                throw Error("Sample rate exceeds the automatic record size limit");
            hz = integer;
            divisions = std::gcd(divisions, static_cast<std::int64_t>(integer));
            continue;
        }

        // Start at microseconds. Only try a coarser grid if the period
        // exceeds the seven digits available alongside the decimal point.
        std::int64_t scale = micros_per_second, ticks = 0;
        for (; scale; scale /= 10) {
            ticks = period_ticks(hz, scale, scale == 1 ? max_seconds : max_seconds / 10);
            if (ticks) break;
        }
        if (!ticks) throw Error("No exact record duration fits the sample rate");

        // Combine reduced periods a/b as lcm(a) / gcd(b) seconds.
        const auto divisor = std::gcd(ticks, scale);
        whole = std::lcm(whole, ticks / divisor);
        if (whole > max_seconds) throw Error("No exact record duration fits the duration field");
        divisions = std::gcd(divisions, scale / divisor);
    }

    const nanoseconds period{whole * (nanoseconds_per_second / divisions)};
    std::size_t count = 0;
    for (const auto& signal : signals) {
        const auto n = samples_at(signal.sample_rate_hz, period, period_tolerance);
        if (!n || n > budget - count) throw Error("No exact record duration fits the record size limit");
        count += n;
    }
    const auto limit = (std::min)(max_seconds * divisions / whole, static_cast<std::int64_t>(budget / count));
    const auto fits = [&](std::int64_t multiple) {
        const auto duration = period * multiple;
        return std::ranges::all_of(signals, [&](const auto& s) { return samples_at(s.sample_rate_hz, duration); }) &&
               format_seconds(duration, false).size() <= fixed_header::record_duration.width;
    };

    // Prefer whole seconds, then the longest exact subdivision of one second.
    for (auto m = divisions; m <= limit; m += divisions)
        if (fits(m)) return period * m;
    if (whole == 1) {
        std::int64_t best = 0;
        for (std::int64_t i = 1; i * i <= divisions; ++i) {
            if (divisions % i) continue;
            const auto other = divisions / i;
            if (other <= limit && fits(other)) return period * other;
            if (i <= limit && fits(i)) best = i;
        }
        if (best) return period * best;
    }

    // Rounding can invalidate the nearest multiple. Try both sides of one second.
    auto lower = (std::min)(divisions / whole, limit);
    auto upper = lower + 1;
    while (lower > 0 || upper <= limit) {
        const bool above = lower == 0 || (upper <= limit && upper * whole - divisions <= divisions - lower * whole);
        const auto m = above ? upper++ : lower--;
        if (m % divisions && fits(m)) return period * m;
    }
    throw Error("No exact record duration fits all sample rates and the record size limit");
}

} // namespace fastbdf::detail
