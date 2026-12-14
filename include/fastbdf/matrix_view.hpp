#pragma once

#include <cstddef>
#include <numeric>
#include <span>

#include <fastbdf/types.hpp>

namespace fastbdf
{
/// Element strides of a strided MatrixView, measured in elements.
struct MatrixStrides
{
    std::size_t channel = 1; ///< Distance between consecutive channels.
    std::size_t sample = 1;  ///< Distance between consecutive samples.
};

/// A borrowed writable matrix indexed by (requested channel, sample). Strides are measured in elements.
template<class T>
class MatrixView
{
public:
    /// Samples of each channel occupy one contiguous row.
    static constexpr MatrixView row_major(std::span<T> storage, std::size_t channels, std::size_t samples)
    {
        return strided(storage, channels, samples, MatrixStrides{.channel = samples, .sample = 1});
    }

    /// Channels are interleaved at each sample index.
    static constexpr MatrixView column_major(std::span<T> storage, std::size_t channels, std::size_t samples)
    {
        return strided(storage, channels, samples, MatrixStrides{.channel = 1, .sample = channels});
    }

    /// Element (c, s) is storage[c * strides.channel + s * strides.sample]. Elements must not overlap.
    static constexpr MatrixView strided(std::span<T> storage, std::size_t channels, std::size_t samples,
                                        MatrixStrides strides)
    {
        return MatrixView(storage, channels, samples, strides.channel, strides.sample);
    }

    /// Two adjacent element counts are easy to transpose; name them through MatrixStrides instead.
    [[deprecated("pass MatrixStrides so the channel and sample strides cannot be swapped")]] static constexpr MatrixView
    strided(std::span<T> storage, std::size_t channels, std::size_t samples, std::size_t channel_stride,
            std::size_t sample_stride)
    {
        return MatrixView(storage, channels, samples, channel_stride, sample_stride);
    }

    constexpr std::span<T> storage() const noexcept { return storage_; }

    constexpr std::size_t channels() const noexcept { return channels_; }

    constexpr std::size_t samples() const noexcept { return samples_; }

    constexpr std::size_t channel_stride() const noexcept { return channel_stride_; }

    constexpr std::size_t sample_stride() const noexcept { return sample_stride_; }

private:
    std::span<T> storage_;
    std::size_t channels_, samples_, channel_stride_, sample_stride_;

    constexpr MatrixView(std::span<T> storage, std::size_t channels, std::size_t samples, std::size_t channel_stride,
                         std::size_t sample_stride)
        : storage_(storage)
        , channels_(channels)
        , samples_(samples)
        , channel_stride_(channel_stride)
        , sample_stride_(sample_stride)
    {
        if (!channels || !samples) return;
        if ((channels > 1 && !channel_stride) || (samples > 1 && !sample_stride))
            throw Error("Matrix stride must be positive along a non-singleton dimension");

        // Check each term of the last element's offset against the remaining storage before multiplying.
        if (storage.empty() || (channels > 1 && channel_stride > (storage.size() - 1) / (channels - 1)))
            throw Error("Matrix exceeds output storage");
        const auto remaining = storage.size() - 1 - (channels - 1) * channel_stride;
        if (samples > 1 && sample_stride > remaining / (samples - 1)) throw Error("Matrix exceeds output storage");

        if (channels > 1 && samples > 1) {
            const auto divisor = std::gcd(channel_stride, sample_stride);
            // At the first collision, both axes advance to the least common multiple of their strides.
            if (sample_stride / divisor < channels && channel_stride / divisor < samples)
                throw Error("Matrix strides address overlapping elements");
        }
    }
};
} // namespace fastbdf
