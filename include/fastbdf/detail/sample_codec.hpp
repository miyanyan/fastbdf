#pragma once

#include <algorithm>
#include <cmath>
#include <span>
#include <type_traits>

#include <fastbdf/types.hpp>

namespace fastbdf::detail
{

template<std::size_t Width>
constexpr std::int32_t load_signed_le(const unsigned char* ptr)
{
    static_assert(Width == edf_spec.sample_bytes || Width == bdf_spec.sample_bytes);
    std::uint32_t bits = std::uint32_t(ptr[0]) | (std::uint32_t(ptr[1]) << 8);
    if constexpr (Width == bdf_spec.sample_bytes) bits |= std::uint32_t(ptr[2]) << 16;
    constexpr std::int32_t sign_bit = 1 << (Width * 8 - 1);
    return static_cast<std::int32_t>(bits ^ sign_bit) - sign_bit;
}

template<std::size_t Width, class T>
inline void decode(const unsigned char* ptr, std::span<T> out, const SignalSpec& s)
{
    const auto digital = *s.digital_range;
    const auto physical = s.physical_range;
    const double gain = (physical.max - physical.min) / (static_cast<double>(digital.max) - digital.min);
    for (auto& sample : out) {
        const auto raw = load_signed_le<Width>(ptr);
        const auto value = std::clamp(raw, digital.min, digital.max);
        if constexpr (std::is_same_v<T, std::int32_t>)
            sample = value;
        else if (value == digital.min)
            sample = physical.min;
        else if (value == digital.max)
            sample = physical.max;
        else if (std::isnormal(gain))
            sample = physical.min + (static_cast<double>(value) - digital.min) * gain;
        else
            sample = std::lerp(
                physical.min, physical.max,
                (static_cast<double>(value) - digital.min) / (static_cast<double>(digital.max) - digital.min));
        ptr += Width;
    }
}

template<class T>
inline void decode(unsigned width, const unsigned char* ptr, std::span<T> out, const SignalSpec& s)
{
    switch (width) {
        case edf_spec.sample_bytes:
            return decode<edf_spec.sample_bytes>(ptr, out, s);
        case bdf_spec.sample_bytes:
            return decode<bdf_spec.sample_bytes>(ptr, out, s);
        default:
            throw Error("Unsupported sample width", Errc::invalid_file);
    }
}

inline std::int32_t to_digital(DigitalSample auto x, const SignalSpec& s)
{
    return std::clamp<std::int32_t>(x, s.digital_range->min, s.digital_range->max);
}
inline std::int32_t to_digital(PhysicalSample auto sample, const SignalSpec& s)
{
    const auto digital = *s.digital_range;
    const auto physical = s.physical_range;
    const double x = sample;
    if (!(std::isfinite)(x)) throw Error("non-finite physical sample");
    if (physical.min < physical.max) {
        if (x <= physical.min) return digital.min;
        if (x >= physical.max) return digital.max;
    }
    else {
        if (x >= physical.min) return digital.min;
        if (x <= physical.max) return digital.max;
    }
    const auto bitvalue = (physical.max - physical.min) / (double(digital.max) - digital.min);
    if (std::isnormal(bitvalue)) {
        const auto offset = physical.max / bitvalue - digital.max;
        const auto value = x / bitvalue - offset;
        if ((std::isfinite)(value))
            return static_cast<std::int32_t>(std::clamp(value, double(digital.min), double(digital.max)));
    }
    // Scale the endpoints before subtracting when the gain is too small or large.
    const auto scale = (std::max)(std::abs(physical.min), std::abs(physical.max));
    const auto fraction = (x / scale - physical.min / scale) / (physical.max / scale - physical.min / scale);
    const auto value = fraction * (double(digital.max) - digital.min) + digital.min;
    return static_cast<std::int32_t>(std::clamp(value, double(digital.min), double(digital.max)));
}
template<std::size_t Width, class T>
inline void encode(std::span<const T> samples, const SignalSpec& signal, char* dest)
{
    for (auto sample : samples) {
        const auto bits = static_cast<std::uint32_t>(to_digital(sample, signal));
        dest[0] = static_cast<char>(bits);
        dest[1] = static_cast<char>(bits >> 8);
        if constexpr (Width == bdf_spec.sample_bytes) dest[2] = static_cast<char>(bits >> 16);
        dest += Width;
    }
}
template<class T>
inline void encode_channel(std::size_t width, std::span<const T> samples, const SignalSpec& signal, char* dest)
{
    if (width == bdf_spec.sample_bytes)
        encode<bdf_spec.sample_bytes>(samples, signal, dest);
    else
        encode<edf_spec.sample_bytes>(samples, signal, dest);
}

} // namespace fastbdf::detail
