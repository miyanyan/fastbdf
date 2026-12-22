#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>

#if (!defined(FASTBDF_USE_SIMD) || FASTBDF_USE_SIMD) && !defined(_M_ARM64EC) && \
    ((defined(__x86_64__) && defined(__SSE2__)) || (defined(_MSC_VER) && defined(_M_X64)))
#    define FASTBDF_DETAIL_SSE2
#    if defined(__SSSE3__) || (defined(_MSC_VER) && defined(__AVX__))
#        define FASTBDF_DETAIL_BYTE_SHUFFLE 1
#        include <immintrin.h>
#    elif defined(_MSC_VER) && !defined(__clang__) && _MSC_VER >= 1940
#        include <immintrin.h>
#        include <isa_availability.h>
#        ifdef __IA_SUPPORT_SSE42
// MSVC /arch:SSE4.2 has no predefined SSE4.2 macro. This intrinsic queries
// the compilation target and folds to a constant without inspecting the CPU.
#            define FASTBDF_DETAIL_BYTE_SHUFFLE __check_arch_support(__IA_SUPPORT_SSE42, 0)
#        endif
#    else
#        include <emmintrin.h>
#    endif
#endif

#include <fastbdf/types.hpp>

namespace fastbdf::detail
{

#ifdef FASTBDF_DETAIL_SSE2
// Four consecutive 24-bit samples start at byte 0 or 4 of this load.
template<int Start>
inline __m128i unpack_four_bdf(__m128i bytes)
{
#    ifdef FASTBDF_DETAIL_BYTE_SHUFFLE
    if (FASTBDF_DETAIL_BYTE_SHUFFLE) {
        const auto order = _mm_setr_epi8(-1, Start, Start + 1, Start + 2, -1, Start + 3, Start + 4, Start + 5, -1,
                                         Start + 6, Start + 7, Start + 8, -1, Start + 9, Start + 10, Start + 11);
        return _mm_srai_epi32(_mm_shuffle_epi8(bytes, order), 8);
    }
#    endif
    bytes = _mm_srli_si128(bytes, Start);
    // Each 64-bit lane now starts with two samples. Place both sign bits at
    // bit 31 of their respective 32-bit lanes before the arithmetic shift.
    const auto pairs = _mm_unpacklo_epi64(bytes, _mm_srli_si128(bytes, 6));
    const auto even_lanes = _mm_set_epi32(0, -1, 0, -1);
    const auto even = _mm_and_si128(even_lanes, _mm_slli_epi32(pairs, 8));
    const auto odd = _mm_andnot_si128(even_lanes, _mm_slli_epi64(pairs, 16));
    return _mm_srai_epi32(_mm_or_si128(even, odd), 8);
}

struct SampleBlock
{
    __m128i first;
    __m128i second;
};

inline __m128i clamp_codes(__m128i raw, __m128i lo, __m128i hi)
{
    const auto below = _mm_cmpgt_epi32(lo, raw);
    const auto above = _mm_cmpgt_epi32(raw, hi);
    const auto inside = _mm_andnot_si128(_mm_or_si128(below, above), raw);
    return _mm_or_si128(inside, _mm_or_si128(_mm_and_si128(below, lo), _mm_and_si128(above, hi)));
}

template<bool FullRange>
inline __m128i load_edf_codes(const unsigned char* ptr, DigitalRange digital)
{
    auto bytes = _mm_loadu_si128(reinterpret_cast<const __m128i*>(ptr));
    if constexpr (!FullRange) {
        bytes = _mm_max_epi16(bytes, _mm_set1_epi16(static_cast<short>(digital.min)));
        bytes = _mm_min_epi16(bytes, _mm_set1_epi16(static_cast<short>(digital.max)));
    }
    return bytes;
}

template<std::size_t Width, bool FullRange>
inline SampleBlock load_sample_block(const unsigned char* ptr, DigitalRange digital)
{
    if constexpr (Width == edf_spec.sample_bytes) {
        const auto bytes = load_edf_codes<FullRange>(ptr, digital);
        const auto sign = _mm_srai_epi16(bytes, 15);
        return {_mm_unpacklo_epi16(bytes, sign), _mm_unpackhi_epi16(bytes, sign)};
    }
    else {
        static_assert(Width == bdf_spec.sample_bytes);
        // The two overlapping loads cover exactly eight 24-bit samples.
        const auto bytes = _mm_loadu_si128(reinterpret_cast<const __m128i*>(ptr));
        const auto last = _mm_loadu_si128(reinterpret_cast<const __m128i*>(ptr + 8));
        const auto clip = [&](const __m128i raw) {
            if constexpr (FullRange) return raw;
            return clamp_codes(raw, _mm_set1_epi32(digital.min), _mm_set1_epi32(digital.max));
        };
        return {clip(unpack_four_bdf<0>(bytes)), clip(unpack_four_bdf<4>(last))};
    }
}

// Pass calibration values by value so a size-optimized build can keep them in registers.
template<bool ExactEndpoints>
inline __m128d scale_physical_pair(__m128i codes, DigitalRange digital, PhysicalRange physical, double gain)
{
    const auto raw = _mm_cvtepi32_pd(codes);
    const auto lo = _mm_set1_pd(digital.min);
    auto value = _mm_add_pd(_mm_set1_pd(physical.min), _mm_mul_pd(_mm_sub_pd(raw, lo), _mm_set1_pd(gain)));
    if constexpr (!ExactEndpoints) {
        const auto at_min = _mm_cmpeq_pd(raw, lo);
        const auto at_max = _mm_cmpeq_pd(raw, _mm_set1_pd(digital.max));
        value = _mm_or_pd(_mm_andnot_pd(at_min, value), _mm_and_pd(at_min, _mm_set1_pd(physical.min)));
        value = _mm_or_pd(_mm_andnot_pd(at_max, value), _mm_and_pd(at_max, _mm_set1_pd(physical.max)));
    }
    return value;
}

template<bool ExactEndpoints, class T>
inline void store_physical_four(T* out, __m128i codes, DigitalRange digital, PhysicalRange physical, double gain)
{
#    ifdef __AVX2__
    const auto raw = _mm256_cvtepi32_pd(codes);
    const auto lo = _mm256_set1_pd(digital.min);
    auto value =
        _mm256_add_pd(_mm256_set1_pd(physical.min), _mm256_mul_pd(_mm256_sub_pd(raw, lo), _mm256_set1_pd(gain)));
    if constexpr (!ExactEndpoints) {
        const auto at_min = _mm256_cmp_pd(raw, lo, _CMP_EQ_OQ);
        const auto at_max = _mm256_cmp_pd(raw, _mm256_set1_pd(digital.max), _CMP_EQ_OQ);
        value = _mm256_blendv_pd(value, _mm256_set1_pd(physical.min), at_min);
        value = _mm256_blendv_pd(value, _mm256_set1_pd(physical.max), at_max);
    }
    if constexpr (std::is_same_v<T, float>)
        _mm_storeu_ps(out, _mm256_cvtpd_ps(value));
    else
        _mm256_storeu_pd(out, value);
#    else
    const auto first = scale_physical_pair<ExactEndpoints>(codes, digital, physical, gain);
    const auto second = scale_physical_pair<ExactEndpoints>(_mm_srli_si128(codes, 8), digital, physical, gain);
    if constexpr (std::is_same_v<T, float>) {
        _mm_storeu_ps(out, _mm_movelh_ps(_mm_cvtpd_ps(first), _mm_cvtpd_ps(second)));
    }
    else {
        _mm_storeu_pd(out, first);
        _mm_storeu_pd(out + 2, second);
    }
#    endif
}

inline void store_four_bdf(char* dest, __m128i codes)
{
    // Pack two consecutive 24-bit codes into each 64-bit lane.
    const auto even = _mm_and_si128(codes, _mm_set1_epi64x(0xffffff));
    const auto odd = _mm_slli_epi64(_mm_srli_epi64(codes, 32), 24);
    const auto pairs = _mm_or_si128(even, odd);
    _mm_storel_epi64(reinterpret_cast<__m128i*>(dest), pairs);
    const auto last = _mm_cvtsi128_si64(_mm_srli_si128(pairs, 8));
    std::memcpy(dest + 6, &last, 6);
}
#endif

template<std::size_t Width, PhysicalSample T>
inline std::size_t encode_linear_blocks(std::span<const T> samples, char* dest, double low, double high, double gain,
                                        double offset)
{
#ifdef FASTBDF_DETAIL_SSE2
    const auto convert = [&](const __m128d x) {
        const auto clipped = _mm_min_pd(_mm_max_pd(x, _mm_set1_pd(low)), _mm_set1_pd(high));
        return _mm_cvttpd_epi32(_mm_sub_pd(_mm_div_pd(clipped, _mm_set1_pd(gain)), _mm_set1_pd(offset)));
    };
    const auto n = samples.size() - samples.size() % 4;
    for (std::size_t i = 0; i < n; i += 4, dest += 4 * Width) {
        __m128d a, b;
        if constexpr (std::is_same_v<T, float>) {
            const auto four = _mm_loadu_ps(samples.data() + i);
            a = _mm_cvtps_pd(four);
            b = _mm_cvtps_pd(_mm_movehl_ps(four, four));
        }
        else {
            a = _mm_loadu_pd(samples.data() + i);
            b = _mm_loadu_pd(samples.data() + i + 2);
        }
        const auto codes = _mm_unpacklo_epi64(convert(a), convert(b));
        if constexpr (Width == edf_spec.sample_bytes) {
            _mm_storel_epi64(reinterpret_cast<__m128i*>(dest), _mm_packs_epi32(codes, codes));
        }
        else {
            store_four_bdf(dest, codes);
        }
    }
    return n;
#else
    (void)samples;
    (void)dest;
    (void)low;
    (void)high;
    (void)gain;
    (void)offset;
    return 0;
#endif
}

template<std::size_t Width, bool FullRange, bool ExactEndpoints, class T>
inline std::size_t decode_sample_blocks(const unsigned char* ptr, std::span<T> out, const SignalSpec& signal,
                                        double gain)
{
#ifdef FASTBDF_DETAIL_SSE2
    const auto digital = *signal.digital_range;
    const auto count = out.size() - out.size() % 8;
    if constexpr (Width == edf_spec.sample_bytes && std::same_as<T, std::int16_t>) {
        for (std::size_t i = 0; i < count; i += 8, ptr += 8 * Width)
            _mm_storeu_si128(reinterpret_cast<__m128i*>(out.data() + i), load_edf_codes<FullRange>(ptr, digital));
        return count;
    }
    else if constexpr (PhysicalSample<T> || std::is_same_v<T, std::int32_t>) {
        for (std::size_t i = 0; i < count; i += 8, ptr += 8 * Width) {
            const auto block = load_sample_block<Width, FullRange>(ptr, digital);
            if constexpr (std::is_same_v<T, std::int32_t>) {
#    ifdef __AVX2__
                // Assemble the output in registers. MSVC may otherwise merge two
                // adjacent stores by spilling both halves and reloading them.
                _mm256_storeu_si256(reinterpret_cast<__m256i*>(out.data() + i),
                                    _mm256_set_m128i(block.second, block.first));
#    else
                _mm_storeu_si128(reinterpret_cast<__m128i*>(out.data() + i), block.first);
                _mm_storeu_si128(reinterpret_cast<__m128i*>(out.data() + i + 4), block.second);
#    endif
            }
            else {
                store_physical_four<ExactEndpoints>(out.data() + i, block.first, digital, signal.physical_range, gain);
                store_physical_four<ExactEndpoints>(out.data() + i + 4, block.second, digital, signal.physical_range,
                                                    gain);
            }
        }
        return count;
    }
#else
    (void)ptr;
    (void)out;
    (void)signal;
    (void)gain;
#endif
    return 0;
}

template<PhysicalSample T>
inline bool all_finite(std::span<const T> samples)
{
#ifdef FASTBDF_DETAIL_SSE2
    // Infinity and NaN have all exponent bits set. Check the high word of each double.
    constexpr bool single = std::is_same_v<T, float>;
    const auto exponent = single ? _mm_set1_epi32(0x7f800000) : _mm_set1_epi64x(0x7ff0000000000000LL);
    constexpr auto lanes = sizeof(__m128i) / sizeof(T);
    while (samples.size() >= lanes) {
        const auto bits = _mm_loadu_si128(reinterpret_cast<const __m128i*>(samples.data()));
        const auto special = _mm_cmpeq_epi32(_mm_and_si128(bits, exponent), exponent);
        if (_mm_movemask_ps(_mm_castsi128_ps(special)) & (single ? 0xf : 0xa)) return false;
        samples = samples.subspan(lanes);
    }
#endif
    return std::all_of(samples.begin(), samples.end(), [](T x) { return (std::isfinite)(x); });
}

template<DigitalSample T>
inline std::size_t pack_edf_blocks(std::span<const T> samples, char* dest, DigitalRange range)
{
#ifdef FASTBDF_DETAIL_SSE2
    const auto lo = _mm_set1_epi16(static_cast<short>(range.min));
    const auto hi = _mm_set1_epi16(static_cast<short>(range.max));
    const auto count = samples.size() - samples.size() % 8;
    for (std::size_t i = 0; i < count; i += 8) {
        auto values = _mm_loadu_si128(reinterpret_cast<const __m128i*>(samples.data() + i));
        if constexpr (std::is_same_v<T, std::int32_t>) {
            const auto next = _mm_loadu_si128(reinterpret_cast<const __m128i*>(samples.data() + i + 4));
            // Every valid EDF digital range lies within the signed 16-bit saturation range.
            values = _mm_packs_epi32(values, next);
        }
        const auto packed = _mm_min_epi16(_mm_max_epi16(values, lo), hi);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dest + 2 * i), packed);
    }
    return count;
#else
    (void)samples;
    (void)dest;
    (void)range;
    return 0;
#endif
}

inline std::size_t pack_bdf_blocks(std::span<const std::int32_t> samples, char* dest, DigitalRange range)
{
#ifdef FASTBDF_DETAIL_SSE2
    const auto lo = _mm_set1_epi32(range.min);
    const auto hi = _mm_set1_epi32(range.max);
    const auto count = samples.size() - samples.size() % 4;
    for (std::size_t i = 0; i < count; i += 4) {
        const auto codes = _mm_loadu_si128(reinterpret_cast<const __m128i*>(samples.data() + i));
        store_four_bdf(dest + 3 * i, clamp_codes(codes, lo, hi));
    }
    return count;
#else
    (void)samples;
    (void)dest;
    (void)range;
    return 0;
#endif
}

} // namespace fastbdf::detail

#undef FASTBDF_DETAIL_BYTE_SHUFFLE
#undef FASTBDF_DETAIL_SSE2
