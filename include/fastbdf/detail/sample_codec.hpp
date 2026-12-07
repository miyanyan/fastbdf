#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <span>
#include <type_traits>
#include <utility>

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

template<std::size_t Width, class T, class Convert>
inline void unpack_samples(const unsigned char* ptr, std::span<T> out, Convert convert)
{
    if constexpr (Width == 3 && std::endian::native == std::endian::little) {
        if (out.empty()) return;
        out.front() = static_cast<T>(convert(load_signed_le<3>(ptr)));

        // Use the preceding sample's last byte as padding for each unaligned word.
        // Every load ends exactly at the end of the sample being decoded.
        for (auto& sample : out.subspan(1)) {
            ptr += Width;
            std::int32_t word;
            std::memcpy(&word, ptr - 1, sizeof(word));
            sample = static_cast<T>(convert(word >> 8));
        }
    }
    else {
        for (auto& sample : out) {
            sample = static_cast<T>(convert(load_signed_le<Width>(ptr)));
            ptr += Width;
        }
    }
}

template<std::size_t Width, class T>
inline void decode(const unsigned char* ptr, std::span<T> out, const SignalSpec& s)
{
    const auto digital = *s.digital_range;
    if constexpr (std::is_same_v<T, std::int32_t>) {
        unpack_samples<Width>(ptr, out, [&](std::int32_t raw) { return std::clamp(raw, digital.min, digital.max); });
    }
    else {
        const auto physical = s.physical_range;
        const double codes = static_cast<double>(digital.max) - digital.min;
        const double gain = (physical.max - physical.min) / codes;

        const auto calibrated = [&](auto scale) {
            unpack_samples<Width>(ptr, out, [&](std::int32_t raw) {
                if (raw <= digital.min) return physical.min;
                if (raw >= digital.max) return physical.max;
                return scale(static_cast<double>(raw) - digital.min);
            });
        };

        if (std::isnormal(gain)) {
            calibrated([&](double delta) { return physical.min + delta * gain; });
        }
        else {
            calibrated([&](double delta) { return std::lerp(physical.min, physical.max, delta / codes); });
        }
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

template<std::size_t Width, class T, class Convert>
inline void pack_samples(std::span<const T> samples, char* dest, Convert convert)
{
    for (auto sample : samples) {
        const auto bits = static_cast<std::uint32_t>(convert(sample));
        dest[0] = static_cast<char>(bits);
        dest[1] = static_cast<char>(bits >> 8);
        if constexpr (Width == bdf_spec.sample_bytes) dest[2] = static_cast<char>(bits >> 16);
        dest += Width;
    }
}

template<std::size_t Width, DigitalSample T>
inline void encode(std::span<const T> samples, const SignalSpec& signal, char* dest)
{
    pack_samples<Width>(samples, dest, [&](T sample) {
        return std::clamp<std::int32_t>(sample, signal.digital_range->min, signal.digital_range->max);
    });
}

template<std::size_t Width, PhysicalSample T>
inline void encode(std::span<const T> samples, const SignalSpec& signal, char* dest)
{
    const auto digital = *signal.digital_range;
    const auto physical = signal.physical_range;

    struct Endpoint
    {
        double physical;
        std::int32_t code;
    };

    Endpoint low{physical.min, digital.min};
    Endpoint high{physical.max, digital.max};
    if (low.physical > high.physical) std::swap(low, high);

    const double codes = double(digital.max) - digital.min;
    const double bitvalue = (physical.max - physical.min) / codes;
    const bool normal_gain = std::isnormal(bitvalue);
    const double offset = normal_gain ? physical.max / bitvalue - digital.max : 0;

    pack_samples<Width>(samples, dest, [&](double x) {
        if (!(std::isfinite)(x)) throw Error("non-finite physical sample");
        if (x <= low.physical) return low.code;
        if (x >= high.physical) return high.code;

        if (normal_gain) {
            // Keep division before subtraction: rounding at a code boundary affects truncation.
            const double value = x / bitvalue - offset;
            if ((std::isfinite)(value))
                return static_cast<std::int32_t>(std::clamp(value, double(digital.min), double(digital.max)));
        }

        const double scale = (std::max)(std::abs(physical.min), std::abs(physical.max));
        const double fraction = (x / scale - physical.min / scale) / (physical.max / scale - physical.min / scale);
        const double value = fraction * codes + digital.min;
        return static_cast<std::int32_t>(std::clamp(value, double(digital.min), double(digital.max)));
    });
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
