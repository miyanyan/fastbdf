#pragma once

#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <span>

#include <fastbdf/detail/header_layout.hpp>
#include <fastbdf/types.hpp>

namespace fastbdf::detail
{

// Zero means the count is outside the field range or too far from an integer.
inline std::uint32_t samples_at(double hz, std::chrono::nanoseconds duration)
{
    const auto samples = hz * std::chrono::duration<double>(duration).count();
    const auto count = std::round(samples);
    constexpr double tolerance = 4 * std::numeric_limits<double>::epsilon();
    if (count >= 1 && count <= max_decimal_count(signal_header::samples_per_record) &&
        std::abs(samples - count) <= tolerance * count)
        return static_cast<std::uint32_t>(count);
    return 0;
}

inline constexpr std::int64_t max_record_seconds = max_decimal_count(fixed_header::record_duration);

// Like Fraction.limit_denominator, find the closest fraction whose denominator
// fits the eight-character duration field. Only the denominator is needed.
inline std::int64_t rate_denominator(double hz)
{
    std::int64_t previous = 0, current = 1;
    double a = 1, b = std::fmod(hz, 1.0);
    while (b > 0) {
        // Derive both from the same division. For 0.04, 1 / hz rounds up to 25
        // but fmod returns the remainder for a quotient of 24.
        const auto remainder = std::fmod(a, b);
        const auto quotient = std::round((a - remainder) / b);
        const auto limit = (max_record_seconds - previous) / current;
        if (quotient > limit) {
            // Compare the last convergent with the closest intermediate fraction.
            const auto other = previous + limit * current;
            return (a - limit * b) * current < b * other ? other : current;
        }
        const auto next = previous + static_cast<std::int64_t>(quotient) * current;
        previous = current;
        current = next;
        a = b;
        b = remainder;
    }
    return current;
}

inline std::chrono::seconds choose_record_duration(std::span<SignalSpec> signals)
{
    std::int64_t seconds = 1;
    for (auto& signal : signals) {
        auto& hz = signal.sample_rate_hz;
        const auto denominator = rate_denominator(hz);
        const auto rate = std::round(hz * denominator) / denominator;
        if (hz < 1.0 / max_record_seconds || std::abs(hz - rate) >= 1e-12)
            throw Error("Cannot represent sample_rate_hz for '" + signal.label + "' with an automatic record duration");
        hz = rate;
        // Both factors have at most eight digits, so their product fits int64_t.
        seconds = std::lcm(seconds, denominator);
        if (seconds > max_record_seconds)
            throw Error("Automatic record duration exceeds eight digits; specify record_duration explicitly");
    }
    return std::chrono::seconds{seconds};
}

} // namespace fastbdf::detail
