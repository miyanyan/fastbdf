#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <limits>
#include <ranges>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include <fastbdf/detail/header_layout.hpp>
#include <fastbdf/detail/prepare_recording.hpp>
#include <fastbdf/detail/sample_codec.hpp>
#include <fastbdf/detail/tal.hpp>
#include <fastbdf/detail/write_batch.hpp>
#include <fastbdf/detail/write_header.hpp>
#include <fastbdf/types.hpp>

namespace fastbdf
{

/// A contiguous, sized range of digital codes or physical values.
template<class R>
concept SampleBuffer = std::ranges::contiguous_range<const R> && std::ranges::sized_range<const R> &&
                       Sample<std::ranges::range_value_t<const R>> &&
                       requires(const R& r) { std::span<const std::ranges::range_value_t<const R>>{r}; };

namespace detail
{
template<class R>
concept SampleChannels = std::ranges::contiguous_range<const R> && std::ranges::sized_range<const R> &&
                         SampleBuffer<std::ranges::range_value_t<const R>>;
} // namespace detail

/// Write a continuous EDF or BDF recording from a single thread.
///
/// Supply metadata before creation and samples in signal order within each record.
/// Call close() explicitly to detect errors while finalizing the file.
class Writer
{
public:
    /// Validate the layout and create or overwrite the file. Reserve Plus annotation capacity here.
    static Writer create(const std::filesystem::path& path, RecordingInfo info, WriterOptions options = {})
    {
        return Writer(path, std::move(info), options);
    }

    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;
    Writer(Writer&&) noexcept = default;
    Writer& operator=(Writer&&) = delete;

    /// Attempt to finalize even during stack unwinding, without propagating errors.
    ~Writer() noexcept
    {
        if (!is_open() || !output_) return;
        try {
            close();
        }
        catch (...) {
            // Only an explicit close() can report a finalization error to the caller.
        }
    }

    /// Final record duration, per-channel sample counts and calibration ranges.
    const RecordingInfo& info() const noexcept { return info_; }

    /// Count of complete records written so far.
    std::uint64_t records_written() const noexcept { return records_; }

    /// Whether the output file is still open, including after a validation error.
    bool is_open() const noexcept { return output_.is_open(); }

    /// Write one channel of digital codes in file order.
    template<SampleBuffer R>
        requires DigitalSample<std::ranges::range_value_t<const R>>
    void write_digital(const R& samples)
    {
        write_digital(next_signal_, samples);
    }

    /// Check that the channel is next in file order before writing its samples.
    template<SampleBuffer R>
        requires DigitalSample<std::ranges::range_value_t<const R>>
    void write_digital(std::size_t channel, const R& samples)
    {
        using T = std::ranges::range_value_t<const R>;
        write_channel(channel, std::span<const T>{samples});
    }

    /// Append whole records of digital codes, one row per channel at its native rate.
    template<detail::SampleChannels R>
        requires DigitalSample<std::ranges::range_value_t<std::ranges::range_value_t<const R>>>
    void write_digital(const R& channels)
    {
        using Channel = std::ranges::range_value_t<const R>;
        write_signals_impl(std::span<const Channel>{channels});
    }

    /// Append one flat, channel-major record of digital codes.
    template<SampleBuffer R>
        requires DigitalSample<std::ranges::range_value_t<const R>>
    void write_digital_record(const R& input)
    {
        write_record_impl(input);
    }

    /// Write one channel of physical values in the channel unit in file order.
    template<SampleBuffer R>
        requires PhysicalSample<std::ranges::range_value_t<const R>>
    void write_physical(const R& samples)
    {
        write_physical(next_signal_, samples);
    }

    /// Check that the channel is next in file order before writing its samples.
    template<SampleBuffer R>
        requires PhysicalSample<std::ranges::range_value_t<const R>>
    void write_physical(std::size_t channel, const R& samples)
    {
        using T = std::ranges::range_value_t<const R>;
        write_channel(channel, std::span<const T>{samples});
    }

    /// Append whole records of physical values in the channel unit, one row per channel at its native rate.
    template<detail::SampleChannels R>
        requires PhysicalSample<std::ranges::range_value_t<std::ranges::range_value_t<const R>>>
    void write_physical(const R& channels)
    {
        using Channel = std::ranges::range_value_t<const R>;
        write_signals_impl(std::span<const Channel>{channels});
    }

    /// Append one flat, channel-major record of physical values in the channel unit.
    template<SampleBuffer R>
        requires PhysicalSample<std::ranges::range_value_t<const R>>
    void write_physical_record(const R& input)
    {
        write_record_impl(input);
    }

    /// One borrowed input channel. Integers are digital codes and floats are physical values.
    using SignalSamples = std::variant<std::span<const std::int16_t>, std::span<const std::int32_t>,
                                       std::span<const float>, std::span<const double>>;

    /// Append a batch in file order. Each channel contributes the same number of whole records
    /// on its native sample grid. Channels may use different input types.
    void write_mixed(std::span<const SignalSamples> channels) { write_signals_impl(channels); }

    /// Append one packed little-endian waveform record, excluding annotation channels.
    void write_packed_record(std::span<const std::byte> bytes)
    {
        ensure_open();
        if (next_signal_ || bytes.size() != layout_.data_bytes)
            throw Error("packed record size or channel order mismatch");
        emit_record(reinterpret_cast<const char*>(bytes.data()));
    }

    /// Append concatenated packed records, each in signal order, excluding annotation channels.
    void write_packed_records(std::span<const std::byte> bytes)
    {
        ensure_open();
        if (next_signal_) throw Error("cannot write packed records during a partially written record");
        if (bytes.empty()) return;
        if (!layout_.data_bytes || bytes.size() % layout_.data_bytes)
            throw Error("expected complete packed waveform records");

        const auto count = bytes.size() / layout_.data_bytes;
        check_record_batch_size(count);

        // Classic records already have the on-disk layout. Plus records need
        // space for the timekeeping and annotation channels during this call.
        const std::size_t max_bytes =
            layout_.plus ? chunk_bytes : static_cast<std::size_t>((std::numeric_limits<std::streamsize>::max)());
        const auto per_write = (std::max)(std::size_t{1}, max_bytes / layout_.record_bytes);
        while (!bytes.empty()) {
            const auto n = (std::min)(bytes.size() / layout_.data_bytes, per_write);
            const auto* data = reinterpret_cast<const char*>(bytes.data());
            if (n == 1)
                emit_record(data);
            else
                emit_packed_chunk(data, n);
            bytes = bytes.subspan(n * layout_.data_bytes);
        }
    }

    /// Write a UTF-8 annotation into the first available space, or queue it for the next complete record.
    /// Each TAL must fit in one annotation channel, including any timekeeping already in that channel.
    /// For EDFlib 1.27 interoperability, callers must limit descriptions to 512 UTF-8 bytes for its reader
    /// and to 40 UTF-8 bytes if the text will be written again with its writer.
    void add_annotation(Annotation annotation)
    {
        ensure_open();
        if (!layout_.plus) throw Error("annotations require EDF+ or BDF+");
        if (annotation.duration && annotation.duration->count() < 0) throw Error("negative annotation duration");

        auto& text = annotation.text;
        if (auto end = text.find('\0'); end != text.npos) text.resize(end);
        for (char& c : text)
            if (!detail::valid_annotation_byte(c)) c = '.';
        auto tal = detail::annotation_tal(info_, annotation);
        if (pending_.empty()) {
            if (auto pos = cursor_.reserve(info_, options_, records_, tal.size())) {
                // Late annotation. Patch only unused bytes and restore the waveform append position.
                output_.seekp(static_cast<std::streamoff>(layout_.header_bytes + cursor_.record * layout_.record_bytes +
                                                          layout_.annotation_offset + *pos));
                write_bytes(tal.data(), tal.size());
                output_.seekp(0, std::ios::end);
                check_io();
                return;
            }
        }
        pending_.push_back(std::move(tal));
        if (info_.signals.empty() && pending_.size() == 1) {
            const auto prefix = options_.annotation_signals == 1 ? detail::timekeeping(info_, records_).size() : 0;
            if (pending_.front().size() <= options_.annotation_bytes_per_signal - prefix) emit_record(nullptr);
        }
    }

    /// Flush complete records and annotations. The header count stays unknown until close().
    /// If annotations still need space, throw Error and keep them for subsequent records.
    void flush()
    {
        ensure_open();
        output_.flush();
        check_io();
        check_pending_annotations();
    }

    /// Finalize the record count and close the file. Safe to repeat after success.
    /// A waveform recording with no samples or annotations closes with zero records.
    /// Throws Error for a partial record, insufficient annotation space or a failed write.
    void close()
    {
        check_io();
        if (!is_open()) return;
        if (next_signal_) throw Error("cannot close a partially written data record");
        check_pending_annotations();
        if (info_.signals.empty() && !records_) emit_record(nullptr);

        constexpr auto record_count = detail::fixed_header::record_count;
        output_.seekp(record_count.offset);
        const auto count = record_count.encode(std::to_string(records_));
        output_.write(count.data(), static_cast<std::streamsize>(count.size()));

        output_.flush();
        check_io();
        output_.close();
        check_io();
    }

private:
    static constexpr std::size_t chunk_bytes = 64 * 1024;

    RecordingInfo info_;
    WriterOptions options_;
    std::ofstream output_;
    detail::AnnotationCursor cursor_;
    std::deque<std::string> pending_;
    std::vector<char> record_buffer_;
    std::size_t channel_offset_{};
    detail::WriteLayout layout_;
    std::size_t next_signal_{};
    std::uint64_t records_ = 0;

    void check_pending_annotations() const
    {
        if (pending_.empty()) return;
        if (!records_ && !info_.signals.empty())
            throw Error("pending annotations require at least one complete waveform record");
        throw detail::annotation_capacity_error(info_, options_, pending_.front().size());
    }

    void ensure_open() const
    {
        if (!is_open()) throw Error("Writer is closed", Errc::invalid_state);
        check_io();
    }

    void check_io() const
    {
        if (!output_) throw Error("Recording write failed", Errc::io);
    }

    template<SampleBuffer R>
    void write_record_impl(const R& input)
    {
        using T = std::ranges::range_value_t<const R>;
        const std::span<const T> samples{input};
        ensure_open();
        if (next_signal_ || samples.size() != layout_.data_bytes / layout_.sample_bytes)
            throw Error("record sample count or channel order mismatch");

        if (options_.non_finite == NonFinitePolicy::reject) detail::validate_finite_samples(samples);
        record_buffer_.resize(layout_.data_bytes);
        std::size_t pos = 0;
        for (const auto& signal : info_.signals) {
            detail::encode_channel(layout_.sample_bytes, samples.subspan(pos, signal.samples_per_record), signal,
                                   record_buffer_.data() + pos * layout_.sample_bytes);
            pos += signal.samples_per_record;
        }
        emit_record(record_buffer_.data());
    }

    template<class T>
    void write_channel(std::size_t channel, std::span<const T> samples)
    {
        ensure_open();
        if (channel != next_signal_ || channel >= info_.signals.size())
            throw Error("signals must be written in header order");
        const auto& s = info_.signals[channel];
        if (samples.size() != s.samples_per_record) throw Error("channel sample count mismatch");

        if (options_.non_finite == NonFinitePolicy::reject) detail::validate_finite_samples(samples);
        record_buffer_.resize(layout_.data_bytes);
        detail::encode_channel(layout_.sample_bytes, samples, s, record_buffer_.data() + channel_offset_);

        if (channel + 1 == info_.signals.size()) {
            emit_record(record_buffer_.data());
            next_signal_ = 0;
            channel_offset_ = 0;
        }
        else {
            ++next_signal_;
            channel_offset_ += samples.size() * layout_.sample_bytes;
        }
    }

    void check_record_count(std::size_t additional) const
    {
        if (additional > detail::max_decimal_count(detail::fixed_header::record_count) - records_)
            throw Error("EDF record count exceeds eight digits");
        constexpr auto max_offset = (std::numeric_limits<std::streamoff>::max)();
        if (records_ + additional >
            (static_cast<std::uint64_t>(max_offset) - layout_.header_bytes) / layout_.record_bytes)
            throw Error("Recording exceeds the file offset range");
    }

    void check_record_batch_size(std::size_t count) const
    {
        check_record_count(count);
        if (layout_.plus && count) detail::record_onset(info_, records_ + count - 1);
    }

    void write_bytes(const char* data, std::size_t size) { output_.write(data, static_cast<std::streamsize>(size)); }

    std::string annotation_block(std::uint64_t record)
    {
        auto block = detail::timekeeping(info_, record);
        const auto prefix = block.size();
        block.resize(layout_.record_bytes - layout_.data_bytes, '\0');
        while (!pending_.empty()) {
            const auto& tal = pending_.front();
            auto pos = cursor_.reserve_in_record(options_, prefix, tal.size());
            if (!pos) break;
            std::ranges::copy(tal, block.data() + *pos);
            pending_.pop_front();
        }
        return block;
    }

    template<class Channel>
    void write_signals_impl(std::span<const Channel> channels)
    {
        ensure_open();
        if (next_signal_) throw Error("cannot write signals during a partially written record");

        const detail::SignalBatch<Channel> batch{channels, info_.signals};
        const auto records = batch.record_count();
        check_record_batch_size(records);
        if (options_.non_finite == NonFinitePolicy::reject) batch.validate_finite();

        // Submit every chunk, including the tail, before this call returns.
        const auto per_write = (std::max)(std::size_t{1}, chunk_bytes / layout_.record_bytes);
        for (std::size_t first = 0; first < records;) {
            const auto count = (std::min)(per_write, records - first);
            batch.encode_chunk(layout_, first, count, record_buffer_);
            if (layout_.plus) {
                for (std::size_t j = 0; j < count; ++j) {
                    auto* dest = record_buffer_.data() + j * layout_.record_bytes + layout_.annotation_offset;
                    std::ranges::copy(annotation_block(records_ + j), dest);
                }
            }
            write_record_chunk(record_buffer_.data(), count);
            first += count;
        }
    }

    template<class Append>
    void write_record_parts(const char* data, std::uint64_t record, Append append)
    {
        auto block = layout_.plus ? annotation_block(record) : std::string{};

        if (layout_.annotation_offset) append(data, layout_.annotation_offset);
        if (layout_.plus) append(block.data(), block.size());
        if (layout_.data_bytes > layout_.annotation_offset)
            append(data + layout_.annotation_offset, layout_.data_bytes - layout_.annotation_offset);
    }

    void emit_record(const char* data)
    {
        check_record_count(1);
        write_record_parts(data, records_, [this](const char* p, std::size_t size) { write_bytes(p, size); });
        check_io();
        ++records_;
    }

    void emit_packed_chunk(const char* data, std::size_t count)
    {
        if (layout_.plus) {
            record_buffer_.clear();
            record_buffer_.reserve(count * layout_.record_bytes);
            for (std::size_t i = 0; i < count; ++i)
                write_record_parts(data + i * layout_.data_bytes, records_ + i,
                                   [this](const char* p, std::size_t size) {
                                       record_buffer_.insert(record_buffer_.end(), p, p + size);
                                   });
            data = record_buffer_.data();
        }

        write_record_chunk(data, count);
    }

    void write_record_chunk(const char* data, std::size_t count)
    {
        write_bytes(data, count * layout_.record_bytes);
        check_io();
        records_ += count;
    }

    Writer(const std::filesystem::path& path, RecordingInfo info, WriterOptions options)
        : info_(std::move(info))
        , options_(options)
        , layout_(detail::prepare_layout(info_, options_))
    {
        if (path.native().find(std::filesystem::path::value_type{}) != std::filesystem::path::string_type::npos)
            throw Error("Recording path contains a null character");
        const auto header = detail::encode_header(info_, options_, layout_);
        output_.open(path, std::ios::binary | std::ios::trunc);
        if (!output_) throw Error("Cannot create recording file", Errc::io);
        output_.write(header.data(), static_cast<std::streamsize>(header.size()));
        check_io();
    }
};

/// Create or overwrite a complete recording from equal-length channels in file order.
/// Supply whole records using Writer's default duration and annotation capacity.
/// Integer samples are digital codes. Each floating-point channel gets its own calibration.
/// Validate the input before opening the file and close it before returning. I/O errors
/// can leave a partial file. No samples are padded or dropped.
template<detail::SampleChannels R>
void write(const std::filesystem::path& path, const R& channels, double sample_rate_hz, WriteMetadata metadata = {})
{
    using Channel = std::ranges::range_value_t<const R>;
    using T = std::ranges::range_value_t<const Channel>;
    const std::span<const Channel> rows{channels};
    auto writer = Writer::create(path, detail::prepare_recording(path, rows, sample_rate_hz, metadata));
    for (auto& annotation : metadata.annotations)
        writer.add_annotation(std::move(annotation));
    if constexpr (DigitalSample<T>)
        writer.write_digital(rows);
    else
        writer.write_physical(rows);
    writer.close();
}

/// Write a single channel of contiguous samples.
template<SampleBuffer R>
void write(const std::filesystem::path& path, const R& samples, double sample_rate_hz, WriteMetadata metadata = {})
{
    using T = std::ranges::range_value_t<const R>;
    write(path, std::array{std::span<const T>{samples}}, sample_rate_hz, std::move(metadata));
}

} // namespace fastbdf
