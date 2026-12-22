#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <span>
#include <type_traits>
#include <utility>

#include <fastbdf/detail/sample_simd.hpp>
#include <fastbdf/types.hpp>

namespace fastbdf::detail
{

// Check the file width even for empty reads, before resizing any caller-owned output.
template<Sample T>
inline void validate_sample_output(unsigned width)
{
    if constexpr (std::same_as<T, std::int16_t>) {
        if (width != edf_spec.sample_bytes) throw Error("BDF digital output requires int32_t");
    }
}

template<std::size_t Width>
constexpr std::int32_t load_signed_le(const unsigned char* ptr)
{
    static_assert(Width == edf_spec.sample_bytes || Width == bdf_spec.sample_bytes);
    if constexpr (Width == edf_spec.sample_bytes && std::endian::native == std::endian::little) {
        std::int16_t word;
        std::memcpy(&word, ptr, sizeof(word));
        return word;
    }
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

inline bool scale_preserves_endpoints(PhysicalRange physical, double codes, double gain)
{
    const auto bits = [](double value) { return std::bit_cast<std::uint64_t>(value); };
    // A caller's compiler can contract the multiply-add. Both rounding paths
    // must reproduce the declared endpoint, including its sign for zero.
    const volatile double rounded_span = codes * gain;
    return bits(physical.min + 0.0 * gain) == bits(physical.min) &&
           bits(physical.min + rounded_span) == bits(physical.max) &&
           bits(std::fma(codes, gain, physical.min)) == bits(physical.max);
}

template<std::size_t Width, bool FullRange, bool ExactEndpoints, class T>
inline void decode_linear_samples(const unsigned char* ptr, std::span<T> out, const SignalSpec& signal, double gain)
{
    if constexpr (Width == edf_spec.sample_bytes && FullRange && std::same_as<T, std::int16_t> &&
                  std::endian::native == std::endian::little) {
        if (!out.empty()) std::memcpy(out.data(), ptr, out.size_bytes());
        return;
    }
    const auto n = decode_sample_blocks<Width, FullRange, ExactEndpoints>(ptr, out, signal, gain);
    if (n == out.size()) return;
    const auto digital = *signal.digital_range;
    const auto physical = signal.physical_range;
    unpack_samples<Width>(ptr + n * Width, out.subspan(n), [&](std::int32_t raw) {
        if constexpr (!ExactEndpoints && PhysicalSample<T>) {
            if (raw <= digital.min) return physical.min;
            if (raw >= digital.max) return physical.max;
        }
        else if constexpr (!FullRange) {
            raw = std::clamp(raw, digital.min, digital.max);
        }
        if constexpr (DigitalSample<T>) {
            return raw;
        }
        else {
            return physical.min + (static_cast<double>(raw) - digital.min) * gain;
        }
    });
}

template<std::size_t Width, bool ExactEndpoints, class T>
inline void decode_linear(const unsigned char* ptr, std::span<T> out, const SignalSpec& signal, double gain)
{
    static_assert(Width == edf_spec.sample_bytes || Width == bdf_spec.sample_bytes);
    constexpr auto limits = Width == edf_spec.sample_bytes ? edf_spec.digital_range : bdf_spec.digital_range;
    const auto digital = *signal.digital_range;
    if (digital.min == limits.min && digital.max == limits.max)
        decode_linear_samples<Width, true, ExactEndpoints>(ptr, out, signal, gain);
    else
        decode_linear_samples<Width, false, ExactEndpoints>(ptr, out, signal, gain);
}

// Consecutive records of one channel share the same calibration and sample format.
template<std::size_t Width, class T, class Apply>
inline void with_sample_decoder(const SignalSpec& signal, std::size_t count, Apply apply)
{
    if constexpr (DigitalSample<T>) {
        validate_sample_output<T>(Width);
        apply([&](const unsigned char* ptr, std::span<T> out) { decode_linear<Width, true>(ptr, out, signal, 1); });
    }
    else {
        const auto digital = *signal.digital_range;
        const auto physical = signal.physical_range;
        const double codes = static_cast<double>(digital.max) - digital.min;
        const double gain = (physical.max - physical.min) / codes;
        if (std::isnormal(gain)) {
            if (count >= 8 && scale_preserves_endpoints(physical, codes, gain))
                apply([&](const unsigned char* ptr, std::span<T> out) {
                    decode_linear<Width, true>(ptr, out, signal, gain);
                });
            else
                apply([&](const unsigned char* ptr, std::span<T> out) {
                    decode_linear<Width, false>(ptr, out, signal, gain);
                });
        }
        else {
            apply([&](const unsigned char* ptr, std::span<T> out) {
                unpack_samples<Width>(ptr, out, [&](std::int32_t raw) {
                    if (raw <= digital.min) return physical.min;
                    if (raw >= digital.max) return physical.max;
                    return std::lerp(physical.min, physical.max, (static_cast<double>(raw) - digital.min) / codes);
                });
            });
        }
    }
}

template<std::size_t Width, class T>
inline void decode(const unsigned char* ptr, std::span<T> out, const SignalSpec& signal)
{
    with_sample_decoder<Width, T>(signal, out.size(), [&](auto decode_block) { decode_block(ptr, out); });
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

template<class T>
struct StridedSamples
{
    using value_type = T;
    T* data;
    std::size_t count;
    std::size_t stride;

    std::size_t size() const noexcept { return count; }

    StridedSamples subspan(std::size_t first, std::size_t length) const noexcept
    {
        return {length ? data + first * stride : data, length, stride};
    }
};

template<class T>
inline void decode(unsigned width, const unsigned char* ptr, StridedSamples<T> out, const SignalSpec& signal)
{
    if (out.stride == 1) return decode(width, ptr, std::span<T>(out.data, out.size()), signal);

    // Reuse the contiguous SIMD/calibration path with bounded scratch space for interleaved destinations.
    std::array<T, 256> block;
    for (std::size_t first = 0; first < out.size();) {
        const auto count = (std::min)(block.size(), out.size() - first);
        decode(width, ptr + first * width, std::span(block).first(count), signal);
        for (std::size_t i = 0; i < count; ++i)
            out.data[(first + i) * out.stride] = block[i];
        first += count;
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

template<class T>
inline void validate_finite_samples(std::span<const T> samples)
{
    if constexpr (PhysicalSample<T>) {
        if (!all_finite(samples)) throw Error("non-finite physical sample");
    }
}

template<std::size_t Width, DigitalSample T>
inline void encode_samples(std::span<const T> samples, const SignalSpec& signal, char* dest)
{
    if constexpr (Width == edf_spec.sample_bytes) {
        const auto n = pack_edf_blocks(samples, dest, *signal.digital_range);
        samples = samples.subspan(n);
        dest += n * Width;
    }
    else if constexpr (std::same_as<T, std::int32_t>) {
        const auto n = pack_bdf_blocks(samples, dest, *signal.digital_range);
        samples = samples.subspan(n);
        dest += n * Width;
    }
    pack_samples<Width>(samples, dest, [&](T sample) {
        return std::clamp<std::int32_t>(sample, signal.digital_range->min, signal.digital_range->max);
    });
}

template<std::size_t Width, PhysicalSample T>
inline void encode_samples(std::span<const T> samples, const SignalSpec& signal, char* dest)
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

    const double digital_min = digital.min;
    const double digital_max = digital.max;
    const double codes = digital_max - digital_min;
    const double bitvalue = (physical.max - physical.min) / codes;
    const bool normal_gain = std::isnormal(bitvalue);
    const double offset = normal_gain ? physical.max / bitvalue - digital.max : 0;

    // When truncation reproduces both endpoint codes, monotonicity keeps
    // every interior code in range. Clamp the input before dividing so even
    // very large finite samples cannot overflow the conversion.
    if (normal_gain && std::trunc(physical.min / bitvalue - offset) == digital.min &&
        std::trunc(physical.max / bitvalue - offset) == digital.max) {
        const auto n = encode_linear_blocks<Width>(samples, dest, low.physical, high.physical, bitvalue, offset);
        pack_samples<Width>(samples.subspan(n), dest + n * Width, [&](double x) {
            // Match the SIMD clamp for unordered input as well.
            const double clipped = x > low.physical ? (std::min)(x, high.physical) : low.physical;
            return static_cast<std::int32_t>(clipped / bitvalue - offset);
        });
        return;
    }

    pack_samples<Width>(samples, dest, [&](double x) {
        if (!(x > low.physical)) return low.code; // Includes NaN under NonFinitePolicy::clamp.
        if (x >= high.physical) return high.code;

        if (normal_gain) {
            // Keep division before subtraction: rounding at a code boundary affects truncation.
            const double value = x / bitvalue - offset;
            if ((std::isfinite)(value)) return static_cast<std::int32_t>(std::clamp(value, digital_min, digital_max));
        }

        const double scale = (std::max)(std::abs(physical.min), std::abs(physical.max));
        const double fraction = (x / scale - physical.min / scale) / (physical.max / scale - physical.min / scale);
        const double value = fraction * codes + digital.min;
        return static_cast<std::int32_t>(std::clamp(value, digital_min, digital_max));
    });
}

template<class T>
inline void encode_channel(std::size_t width, std::span<const T> samples, const SignalSpec& signal, char* dest)
{
    if (width == bdf_spec.sample_bytes)
        encode_samples<bdf_spec.sample_bytes>(samples, signal, dest);
    else
        encode_samples<edf_spec.sample_bytes>(samples, signal, dest);
}

} // namespace fastbdf::detail
