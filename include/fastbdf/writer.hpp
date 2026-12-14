#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <ranges>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include <fastbdf/detail/sample_codec.hpp>
#include <fastbdf/detail/tal.hpp>
#include <fastbdf/detail/write_header.hpp>
#include <fastbdf/types.hpp>

namespace fastbdf
{

/// A contiguous, sized range of digital codes or physical values.
template<class R>
concept SampleRange =
    std::ranges::contiguous_range<const R> && std::ranges::sized_range<const R> &&
    (DigitalSample<std::ranges::range_value_t<const R>> || PhysicalSample<std::ranges::range_value_t<const R>>) &&
    requires(const R& r) { std::span<const std::ranges::range_value_t<const R>>{r}; };

/// Write a continuous EDF or BDF recording from a single thread.
///
/// Supply metadata before creation and samples in signal order within each record.
/// Call finish() explicitly to finalize the file and detect write errors.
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
    ~Writer() = default;

    /// Metadata with the signal ranges resolved for the selected file format.
    const RecordingInfo& info() const noexcept { return info_; }

    /// Count of complete records written so far.
    std::uint64_t records_written() const noexcept { return records_; }

    /// True after finish() has completed successfully.
    bool finished() const noexcept { return finished_; }

    /// Write the next channel of the current record. Supply exactly its samples_per_record values.
    template<SampleRange R>
    void write_samples(const R& samples)
    {
        write_samples(next_signal_, samples);
    }

    /// Write one channel, checking that its ID matches the next channel in file order.
    template<SampleRange R>
    void write_samples(std::size_t channel, const R& samples)
    {
        using T = std::ranges::range_value_t<const R>;
        write_channel(channel, std::span<const T>{samples});
    }

    /// Append one complete record with each waveform channel's samples grouped together.
    template<SampleRange R>
    void write_record(const R& input)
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

    /// One borrowed input channel. Integers are digital codes and floats are physical values.
    using SignalSamples = std::variant<std::span<const std::int16_t>, std::span<const std::int32_t>,
                                       std::span<const float>, std::span<const double>>;

    /// Append a batch in file order. Each channel contributes the same number of whole records
    /// on its native sample grid. Channels may use different input types.
    void write_signals(std::span<const SignalSamples> channels)
    {
        ensure_open();
        if (next_signal_) throw Error("cannot write signals during a partially written record");
        if (channels.size() != info_.signals.size()) throw Error("expected one sample array per waveform channel");

        std::size_t records = 0;
        for (std::size_t i = 0; i < channels.size(); ++i) {
            const auto size = std::visit([](auto values) { return values.size(); }, channels[i]);
            const auto per_record = info_.signals[i].samples_per_record;
            if (size % per_record)
                throw Error("channel " + std::to_string(i) + " has " + std::to_string(size) +
                            " samples; expected a multiple of " + std::to_string(per_record));

            const auto count = size / per_record;
            if (i && count != records)
                throw Error("channel " + std::to_string(i) + " has " + std::to_string(count) + " records; expected " +
                            std::to_string(records));
            records = count;
        }
        check_record_batch_size(records);

        if (options_.non_finite == NonFinitePolicy::reject) {
            for (const auto& channel : channels)
                std::visit([](auto values) { detail::validate_finite_samples(values); }, channel);
        }

        // Submit every chunk, including the tail, before this call returns.
        const auto per_write = (std::max)(std::size_t{1}, chunk_bytes / layout_.record_bytes);
        for (std::size_t first = 0; first < records;) {
            const auto count = (std::min)(per_write, records - first);
            encode_signal_chunk(channels, first, count);
            write_record_chunk(record_buffer_.data(), count);
            first += count;
        }
    }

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

    /// Supply UTF-8 text. finish() must fit each complete TAL into one annotation channel of one record,
    /// including any timekeeping already in that channel, or it throws Error.
    /// For EDFlib 1.27 interoperability, callers must limit descriptions to 512 UTF-8 bytes for its reader
    /// and to 40 UTF-8 bytes if the text will be written again with its writer.
    void add_annotation(Annotation annotation)
    {
        ensure_open();
        if (!layout_.plus) throw Error("annotations require EDF+ or BDF+");
        if (annotation.duration && annotation.duration->count() < 0) throw Error("negative annotation duration");

        normalize_text(annotation.text);
        queued_tal_bytes_ += detail::annotation_tal(info_, annotation).size();
        annotations_.push_back(std::move(annotation));
    }

    /// Bytes this annotation will occupy once finish() writes it, including its
    /// onset, duration and separators. Use it to size the reserved capacity.
    /// The estimate applies the same text normalization as add_annotation().
    [[nodiscard]] std::size_t annotation_tal_bytes(const Annotation& annotation) const
    {
        auto normalized = annotation;
        normalize_text(normalized.text);
        return detail::annotation_tal(info_, normalized).size();
    }

    /// Annotation headroom for the records written so far. available_bytes ignores
    /// per-record fragmentation and the timekeeping TAL, so the real limit is lower.
    struct AnnotationCapacity
    {
        std::size_t bytes_per_signal = 0;
        std::size_t signals = 0;
        std::size_t records = 0;
        std::size_t total_bytes = 0;
        std::size_t queued_bytes = 0;
        std::size_t available_bytes = 0;
    };

    [[nodiscard]] AnnotationCapacity annotation_capacity() const noexcept
    {
        AnnotationCapacity capacity;
        capacity.bytes_per_signal = options_.annotation_bytes_per_signal;
        capacity.signals = layout_.plus ? options_.annotation_signals : 0;
        capacity.records = static_cast<std::size_t>(records_);
        capacity.total_bytes = capacity.records * capacity.signals * capacity.bytes_per_signal;
        capacity.queued_bytes = queued_tal_bytes_;
        capacity.available_bytes =
            capacity.total_bytes > capacity.queued_bytes ? capacity.total_bytes - capacity.queued_bytes : 0;
        return capacity;
    }

    /// Flush complete records to the output stream. Annotations and the record count remain pending.
    void flush()
    {
        ensure_open();
        output_.flush();
        check_io();
    }

    /// Write queued annotations, update the header and close the file. Safe to repeat after success.
    /// Throws Error for a partial record, insufficient annotation space or a failed write.
    void finish()
    {
        if (finished_) return;
        ensure_open();
        if (next_signal_) throw Error("cannot finish a partially written data record");
        const bool generate_records = info_.signals.empty() && records_ == 0;
        if (!records_ && !generate_records) throw Error("cannot finish without at least one data record");

        auto blocks = plan_annotation_blocks(generate_records);
        if (generate_records) {
            const auto count = blocks.empty() ? 1 : (blocks.size() - 1) / options_.annotation_signals + 1;
            while (records_ < count)
                emit_record(nullptr);
        }

        for (std::size_t slot = 0; slot < blocks.size(); ++slot) {
            const auto record = slot / options_.annotation_signals;
            const auto channel = slot % options_.annotation_signals;
            output_.seekp(static_cast<std::streamoff>(
                layout_.header_bytes + static_cast<std::uint64_t>(record) * layout_.record_bytes +
                layout_.annotation_offset + channel * options_.annotation_bytes_per_signal));
            auto& block = blocks[slot];
            block.resize(options_.annotation_bytes_per_signal, '\0');
            output_.write(block.data(), static_cast<std::streamsize>(block.size()));
        }

        constexpr auto record_count = detail::fixed_header::record_count;
        output_.seekp(record_count.offset);
        const auto count = detail::field(std::to_string(records_), record_count.width);
        output_.write(count.data(), static_cast<std::streamsize>(count.size()));

        output_.flush();
        check_io();
        output_.close();
        check_io();
        finished_ = true;
    }

private:
    static constexpr std::size_t chunk_bytes = 64 * 1024;

    RecordingInfo info_;
    WriterOptions options_;
    std::ofstream output_;
    std::vector<Annotation> annotations_;
    std::vector<char> record_buffer_;
    std::size_t channel_offset_{};
    detail::WriteLayout layout_;
    std::size_t next_signal_{};
    std::uint64_t records_ = 0;
    bool finished_ = false;
    std::size_t queued_tal_bytes_ = 0;

    void ensure_open() const
    {
        if (finished_ || !output_.is_open()) throw Error("Writer is closed", Errc::invalid_state);
        check_io();
    }

    // EDF+ descriptions stop at the first NUL and must stay printable.
    static void normalize_text(std::string& text)
    {
        if (auto end = text.find('\0'); end != text.npos) text.resize(end);
        for (char& c : text)
            if (!detail::valid_annotation_byte(c)) c = '.';
    }

    void check_io() const
    {
        if (!output_) throw Error("Recording write failed", Errc::io);
    }

    // Slots are filled in file order. Plan them before emitting or patching
    // records.
    std::vector<std::string> plan_annotation_blocks(bool generate_records) const
    {
        std::vector<std::string> blocks;
        const auto block_bytes = options_.annotation_bytes_per_signal;
        const auto capacity_error = [&](std::string reason) {
            return Error(std::move(reason) + "; increase annotation_bytes_per_signal when creating the writer " +
                         "(currently " + std::to_string(block_bytes) + " bytes, use a multiple of " +
                         std::to_string(layout_.sample_bytes) + ")");
        };

        for (const auto& annotation : annotations_) {
            auto tal = detail::annotation_tal(info_, annotation);
            if (tal.size() > block_bytes)
                throw capacity_error("annotation requires " + std::to_string(tal.size()) +
                                     " bytes and exceeds channel capacity");

            while (blocks.empty() || blocks.back().size() + tal.size() > block_bytes) {
                const auto slot = blocks.size();
                const auto record = slot / options_.annotation_signals;
                if (!generate_records && record >= records_)
                    throw capacity_error("annotation capacity exhausted after " + std::to_string(records_) +
                                         " records (" + std::to_string(queued_tal_bytes_) + " queued bytes, " +
                                         std::to_string(records_ * options_.annotation_signals * block_bytes) +
                                         " available)");
                if (record >= detail::max_decimal_count(detail::fixed_header::record_count))
                    throw Error("EDF record count exceeds eight digits");

                auto& block = blocks.emplace_back();
                if (slot % options_.annotation_signals == 0) {
                    block = detail::timekeeping(info_, record);
                    if (generate_records && options_.annotation_signals == 1 && record > 0 &&
                        block.size() + tal.size() > block_bytes)
                        throw capacity_error("annotation exceeds timekeeping channel capacity");
                }
            }
            blocks.back() += tal;
        }
        return blocks;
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
    }

    void check_record_batch_size(std::size_t count) const
    {
        check_record_count(count);
        if (layout_.plus && count) detail::record_onset(info_, records_ + count - 1);
    }

    void write_bytes(const char* data, std::size_t size) { output_.write(data, static_cast<std::streamsize>(size)); }

    std::string annotation_block(std::uint64_t record) const
    {
        auto block = detail::timekeeping(info_, record);
        block.resize(layout_.record_bytes - layout_.data_bytes, '\0');
        return block;
    }

    void encode_signal_chunk(std::span<const SignalSamples> channels, std::size_t first, std::size_t count)
    {
        record_buffer_.resize(count * layout_.record_bytes);
        std::size_t offset = 0;
        for (std::size_t i = 0; i < channels.size(); ++i) {
            if (i == layout_.annotation_index) offset += layout_.record_bytes - layout_.data_bytes;
            const auto& signal = info_.signals[i];
            const auto n = signal.samples_per_record;
            std::visit(
                [&](auto values) {
                    for (std::size_t j = 0; j < count; ++j) {
                        auto* dest = record_buffer_.data() + j * layout_.record_bytes + offset;
                        detail::encode_channel(layout_.sample_bytes, values.subspan((first + j) * n, n), signal, dest);
                    }
                },
                channels[i]);
            offset += n * layout_.sample_bytes;
        }
        if (layout_.plus) {
            for (std::size_t j = 0; j < count; ++j) {
                auto* dest = record_buffer_.data() + j * layout_.record_bytes + layout_.annotation_offset;
                std::ranges::copy(annotation_block(records_ + j), dest);
            }
        }
    }

    template<class Append>
    void write_record_parts(const char* data, std::uint64_t record, Append append) const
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
        const auto header = detail::encode_header(info_, options_, layout_);
        output_.open(path, std::ios::binary | std::ios::trunc);
        if (!output_) throw Error("Cannot create recording file", Errc::io);
        output_.write(header.data(), static_cast<std::streamsize>(header.size()));
        check_io();
    }
};
} // namespace fastbdf
