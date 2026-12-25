#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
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
        const auto count = detail::field(std::to_string(records_), record_count.width);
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

    template<class F, class Channel>
    static auto visit_samples(F fn, const Channel& channel)
    {
        if constexpr (std::same_as<Channel, SignalSamples>) {
            return std::visit(fn, channel);
        }
        else {
            using T = std::ranges::range_value_t<const Channel>;
            return fn(std::span<const T>{channel});
        }
    }

    template<class Channel>
    void write_signals_impl(std::span<const Channel> channels)
    {
        ensure_open();
        if (next_signal_) throw Error("cannot write signals during a partially written record");
        if (channels.size() != info_.signals.size()) throw Error("expected one sample array per waveform channel");

        std::size_t records = 0;
        for (std::size_t i = 0; i < channels.size(); ++i) {
            const auto size = visit_samples([](auto values) { return values.size(); }, channels[i]);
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
                visit_samples([](auto values) { detail::validate_finite_samples(values); }, channel);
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

    template<class Channel>
    void encode_signal_chunk(std::span<const Channel> channels, std::size_t first, std::size_t count)
    {
        record_buffer_.resize(count * layout_.record_bytes);
        std::size_t offset = 0;
        for (std::size_t i = 0; i < channels.size(); ++i) {
            if (i == layout_.annotation_index) offset += layout_.record_bytes - layout_.data_bytes;
            const auto& signal = info_.signals[i];
            const auto n = signal.samples_per_record;
            visit_samples(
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

namespace detail
{
// Try the most significant digits that fit the header. When rounding would
// clip a sample, try the adjacent decimal on the outside of the range.
inline double physical_bound(double value, bool upper)
{
    if (value == 0) return 0;
    std::array<char, signal_header::physical_min.width> buf{};
    const auto exponent = std::floor(std::log10(std::abs(value)));
    for (int digits = static_cast<int>(buf.size()); digits > 0; --digits) {
        const auto step = std::pow(10., exponent - digits + 1);
        for (const double candidate : {value, upper ? value + step : value - step}) {
            if (!(std::isfinite)(candidate)) continue;
            const auto text =
                std::to_chars(buf.data(), buf.data() + buf.size(), candidate, std::chars_format::general, digits);
            if (text.ec != std::errc{}) continue;
            double bound{};
            const auto result = std::from_chars(buf.data(), text.ptr, bound);
            if (result.ec == std::errc{} && (upper ? bound >= value : bound <= value)) return bound;
        }
    }
    throw Error("Cannot represent physical sample range in the EDF/BDF header");
}

inline Format format_from_path(const std::filesystem::path& path)
{
    auto extension = path.extension().string();
    for (auto& c : extension)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (extension == ".edf") return Format::edf_plus;
    if (extension == ".bdf") return Format::bdf_plus;
    throw Error("Use an .edf or .bdf filename or specify format explicitly");
}

template<class T>
PhysicalRange sample_range(std::span<const T> channel, Format format)
{
    validate_finite_samples(channel);
    const auto [low, high] = std::ranges::minmax(channel);
    if constexpr (DigitalSample<T>) {
        const auto range = format_spec(format).digital_range;
        if (low < range.min || high > range.max) throw Error("Digital sample outside the selected file format's range");
        return {static_cast<double>(range.min), static_cast<double>(range.max)};
    }
    else {
        if (low == high) {
            if (low == 0) return {0, 1};
            return low > 0 ? PhysicalRange{0, physical_bound(high, true)}
                           : PhysicalRange{physical_bound(low, false), 0};
        }
        return {physical_bound(low, false), physical_bound(high, true)};
    }
}

} // namespace detail

/// Metadata for write(). Use Writer for per-channel settings or streaming.
struct WriteMetadata
{
    std::vector<std::string> labels; ///< Empty selects Ch1, Ch2, ... in file order.
    std::string unit; ///< Physical unit shared by all channels.
    std::vector<Annotation> annotations; ///< UTF-8 annotations relative to the recording start, Plus formats only.
    std::optional<Format> format; ///< By default .edf selects EDF+ and .bdf selects BDF+.
    std::chrono::sys_time<std::chrono::nanoseconds> start = std::chrono::system_clock::now();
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
    if (rows.empty()) throw Error("Expected at least one channel");
    if (!metadata.labels.empty() && metadata.labels.size() != rows.size())
        throw Error("Expected one label per channel");

    const auto samples = std::ranges::size(rows.front());
    if (!samples) throw Error("Expected at least one sample");
    RecordingInfo info{.format = metadata.format ? *metadata.format : detail::format_from_path(path),
                       .start = metadata.start};
    info.signals.reserve(rows.size());
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const std::span<const T> channel{rows[i]};
        if (channel.size() != samples) throw Error("Expected the same sample count for every channel");
        info.add_signal(
            {.label = metadata.labels.empty() ? "Ch" + std::to_string(i + 1) : std::move(metadata.labels[i]),
             .unit = metadata.unit,
             .physical_range = detail::sample_range(channel, info.format),
             .sample_rate_hz = sample_rate_hz});
    }

    // Use the same duration and annotation packing as Writer before truncating the destination.
    info.record_duration = detail::choose_record_duration(info.signals);
    const auto per_record = detail::samples_at(info.signals.front().sample_rate_hz, info.record_duration);
    if (!per_record || samples % per_record) throw Error("Expected whole records at the requested sample rate");
    const auto records = samples / per_record;
    if (records > detail::max_decimal_count(detail::fixed_header::record_count))
        throw Error("EDF record count exceeds eight digits");
    const bool plus = info.format == Format::edf_plus || info.format == Format::bdf_plus;
    if (plus) detail::record_onset(info, records - 1);
    if (!metadata.annotations.empty()) {
        if (!plus) throw Error("annotations require EDF+ or BDF+");
        detail::AnnotationCursor cursor;
        for (const auto& annotation : metadata.annotations) {
            if (annotation.duration && annotation.duration->count() < 0) throw Error("negative annotation duration");
            if (!std::ranges::all_of(annotation.text, detail::valid_annotation_byte))
                throw Error("Annotation text contains a forbidden control character");
            const auto bytes = detail::annotation_tal(info, annotation).size();
            if (!cursor.reserve(info, {}, records, bytes)) throw detail::annotation_capacity_error(info, {}, bytes);
        }
    }

    auto writer = Writer::create(path, std::move(info));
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
