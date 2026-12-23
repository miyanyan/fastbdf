#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <ios>
#include <limits>
#include <memory>
#include <mutex>
#include <numeric>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <fastbdf/detail/read_header.hpp>
#include <fastbdf/detail/sample_codec.hpp>
#include <fastbdf/detail/tal.hpp>
#include <fastbdf/matrix_view.hpp>
#include <fastbdf/types.hpp>

namespace fastbdf
{
/// A writable buffer for digital codes. Only EDF and EDF+ allow int16_t output.
template<class R>
concept DigitalOutput =
    std::convertible_to<R, std::span<std::int16_t>> || std::convertible_to<R, std::span<std::int32_t>>;

/// A writable buffer for calibrated values in the channel's physical unit.
template<class R>
concept PhysicalOutput = std::convertible_to<R, std::span<float>> || std::convertible_to<R, std::span<double>>;

/// Select a window by elapsed time or by native sample indices.
template<class R>
concept ReadRange = std::same_as<R, TimeRange> || std::same_as<R, SampleRange>;

/// Read waveform samples, metadata and annotations from an EDF or BDF file.
///
/// Digital reads return codes clipped to the declared digital range. Physical reads return
/// calibrated values in signals()[id].unit without converting units.
/// The read_*_at methods and cursors return the count copied and leave the rest of the buffer untouched.
/// Position-independent reads and independent cursors may run concurrently.
/// Keep the reader alive and at the same address while using its cursors.
class Reader
{
public:
    /// A borrowed, single-channel reader with its own position in native samples.
    class Cursor
    {
        const Reader* reader_;
        std::size_t id_;
        std::uint64_t position_{};

    public:
        Cursor(const Reader& reader, std::size_t id)
            : reader_(&reader)
            , id_(id)
        {
            reader.channel(id);
        }

        Cursor(const Reader&&, std::size_t) = delete;

        /// Index of the next sample to read, or the channel's sample count at EOF.
        std::uint64_t tell() const noexcept { return position_; }

        /// Set the next sample index. A position exactly at EOF is valid.
        void seek(std::uint64_t sample)
        {
            if (sample > reader_->sample_count(id_)) throw Error("Sample offset out of range");
            position_ = sample;
        }

        /// Return to the first sample of the channel.
        void rewind() noexcept { position_ = 0; }

        /// Move by a signed sample count from the beginning, current position or end.
        void seek(std::int64_t offset, std::ios_base::seekdir direction)
        {
            std::uint64_t base;
            if (direction == std::ios_base::beg)
                base = 0;
            else if (direction == std::ios_base::cur)
                base = position_;
            else if (direction == std::ios_base::end)
                base = reader_->sample_count(id_);
            else
                throw Error("Invalid seek direction");

            if (offset < 0) {
                auto magnitude = static_cast<std::uint64_t>(-(offset + 1)) + 1;
                if (magnitude > base) throw Error("Seek before first sample");
                seek(base - magnitude);
            }
            else {
                auto positive = static_cast<std::uint64_t>(offset);
                if (positive > (std::numeric_limits<std::uint64_t>::max)() - base) throw Error("Seek overflows");
                seek(base + positive);
            }
        }

        /// Read digital codes and advance by the number of samples copied.
        template<DigitalOutput R>
        [[nodiscard]] std::size_t read_digital(R&& out)
        {
            auto n = reader_->read_digital_at(id_, position_, std::forward<R>(out));
            position_ += n;
            return n;
        }

        /// Read calibrated values in the channel's unit and advance by the number copied.
        template<PhysicalOutput R>
        [[nodiscard]] std::size_t read_physical(R&& out)
        {
            auto n = reader_->read_physical_at(id_, position_, std::forward<R>(out));
            position_ += n;
            return n;
        }
    };

    /// Open and validate the recording. FileAccess::mapped requires a stable file for the reader's lifetime.
    /// Use RecordCountPolicy::infer to recover complete records from an interrupted recording.
    explicit Reader(const std::filesystem::path& path, AnnotationMode mode = AnnotationMode::lazy,
                    FileAccess access = FileAccess::positional,
                    RecordCountPolicy count_policy = RecordCountPolicy::strict)
    try
        : file_(path, access)
        , header_(detail::read_header(file_, count_policy)) {
        initialize_annotations(mode);
    }
    catch (const Error& error) {
        if (error.code() == Errc::io) throw;
        throw Error(error.what(), Errc::invalid_file);
    }

    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;
    Reader(Reader&&) = default;
    Reader& operator=(Reader&&) = default;

    /// Parsed metadata owned by this reader, including the fractional start time for Plus files.
    const RecordingInfo& header() const noexcept { return header_.info; }

    /// Waveform channels in file order. The index is the channel ID. Annotations are listed separately.
    const std::vector<SignalSpec>& signals() const noexcept { return header_.info.signals; }

    /// Cached Plus events relative to the first record. In lazy mode the first call parses the events
    /// and can throw Error if the annotation data is malformed.
    const std::vector<Annotation>& annotations() const
    {
        if (!annotation_once_) {
            // A moved-from reader has transferred its annotation cache.
            static const std::vector<Annotation> empty;
            return empty;
        }

        if (!lazy_annotations_) return annotations_;

        std::call_once(*annotation_once_, [this] {
            std::uint64_t record = 0;
            try {
                std::vector<char> bytes;
                std::chrono::nanoseconds previous{};
                for (std::uint64_t r = 0; r < header_.records; ++r) {
                    record = r;
                    std::chrono::nanoseconds onset{};
                    read_annotation_record(r, AnnotationMode::all, bytes, onset);
                    if (r) validate_next_onset(previous, onset);
                    previous = onset;
                }

                normalize_annotations();
            }
            catch (const Error& error) {
                annotations_.clear();
                if (error.code() == Errc::io) throw;
                throw Error("Annotation record " + std::to_string(record) + ": " + error.what(), Errc::invalid_file);
            }
            catch (...) {
                annotations_.clear();
                throw;
            }
        });
        return annotations_;
    }

    /// Raw onsets including the initial subsecond offset, populated only for discontinuous files.
    const std::vector<std::chrono::nanoseconds>& record_onsets() const noexcept { return record_onsets_; }

    /// Number of complete records available for reading.
    std::uint64_t record_count() const noexcept { return header_.records; }

    /// Original count from the header, or -1 if unknown.
    std::int64_t declared_record_count() const noexcept { return header_.declared_records; }

    /// Bytes skipped at the end of the file by RecordCountPolicy::infer.
    std::uint64_t ignored_tail_bytes() const noexcept { return header_.ignored_tail_bytes; }

    /// True for EDF+D or BDF+D recordings.
    bool discontinuous() const noexcept { return header_.discontinuous; }

    /// Total samples on this channel, excluding gaps.
    std::uint64_t sample_count(std::size_t id) const
    {
        return detail::product(header_.records, channel(id).spec.samples_per_record);
    }

    /// Samples in a half-open time or index window, excluding gaps and clipping the stop at EOF.
    template<ReadRange Range = TimeRange>
    std::uint64_t sample_count(std::size_t channel, Range range) const
    {
        const auto [first, end] = sample_bounds(channel, range);
        return end - first;
    }

    /// Elapsed time from the first record, including gaps.
    std::chrono::nanoseconds record_start(std::uint64_t record) const
    {
        if (record >= header_.records) throw Error("Record index out of range");
        if (header_.discontinuous) return record_onsets_[static_cast<std::size_t>(record)] - header_.info.subsecond();

        const auto duration = header_.info.record_duration.count();
        if (duration && record > static_cast<std::uint64_t>((std::chrono::nanoseconds::max)().count() / duration))
            throw Error("Record start exceeds nanosecond range");
        return std::chrono::nanoseconds{static_cast<std::int64_t>(record) * duration};
    }

    /// Time relative to the first record, retaining fractions of a nanosecond.
    SampleTime sample_time(std::size_t id, std::uint64_t index) const
    {
        const auto samples = channel(id).spec.samples_per_record;
        const auto start = record_start(index / samples);
        auto offset = time_within_record(static_cast<std::uint32_t>(index % samples), samples,
                                         header_.info.record_duration.count());
        if (offset.whole_nanoseconds > (std::chrono::nanoseconds::max)() - start)
            throw Error("Sample time exceeds nanosecond range");
        offset.whole_nanoseconds += start;
        return offset;
    }

    /// Find the first sample at or after a nonnegative elapsed time.
    /// A time in a gap maps to the next sample. Beyond EOF this returns sample_count(id).
    std::uint64_t sample_index_at_or_after(std::size_t id, std::chrono::nanoseconds time) const
    {
        const auto spr = channel(id).spec.samples_per_record;
        if (time < std::chrono::nanoseconds::zero()) throw Error("Negative sample lookup time");
        if (!header_.records) return 0;

        const auto duration = header_.info.record_duration.count();
        std::uint64_t record;
        if (header_.discontinuous) {
            auto next = std::upper_bound(record_onsets_.begin(), record_onsets_.end(), time,
                                         [&](std::chrono::nanoseconds t, std::chrono::nanoseconds onset) {
                                             return t < onset - header_.info.subsecond();
                                         });
            record = static_cast<std::uint64_t>(next - record_onsets_.begin() - 1);
        }
        else {
#if defined(__GNUC__) || defined(__clang__)
            // On a continuous grid a checked multiply gives the absolute sample directly.
            std::uint64_t scaled;
            if (!__builtin_mul_overflow(static_cast<std::uint64_t>(time.count()), spr, &scaled)) {
                const auto period = static_cast<std::uint64_t>(duration);
                const auto index = scaled / period + (scaled % period != 0);
                return (std::min)(index, detail::product(header_.records, spr));
            }
#endif
            record = static_cast<std::uint64_t>(time.count() / duration);
        }
        if (record >= header_.records) return sample_count(id);

        const auto delta = time - record_start(record);
        if (delta >= header_.info.record_duration) return (record + 1) * spr;
        return record * spr + sample_offset_at_or_after(delta, spr, static_cast<std::uint64_t>(duration));
    }

    /// Native sampling frequency in Hz.
    double sample_rate(std::size_t id) const { return channel(id).spec.sample_rate_hz; }

    /// Resolve a waveform label to its zero-based index in signals(). Missing or ambiguous labels throw Error.
    std::size_t select(std::string_view label) const
    {
        std::size_t found = header_.info.signals.size();
        for (std::size_t i = 0; i < header_.info.signals.size(); ++i)
            if (header_.info.signals[i].label == label) {
                if (found != header_.info.signals.size())
                    throw Error("Signal label is ambiguous: '" + std::string(label) + "'. Select by channel index.");
                found = i;
            }
        if (found == header_.info.signals.size()) throw Error("Signal label not found: '" + std::string(label) + "'");
        return found;
    }

    /// Resolve each label in request order, preserving repetitions.
    std::vector<std::size_t> select(std::span<const std::string_view> labels) const
    {
        std::vector<std::size_t> result;
        result.reserve(labels.size());
        for (auto label : labels)
            result.push_back(select(label));
        return result;
    }

    /// Resolve a list of waveform labels in request order.
    std::vector<std::size_t> select(std::initializer_list<std::string_view> labels) const
    {
        return select(std::span<const std::string_view>(labels.begin(), labels.size()));
    }

    /// Create a cursor at sample zero. Recreate it after moving this reader.
    Cursor cursor(std::size_t id) const& { return Cursor(*this, id); }

    Cursor cursor(std::size_t) const&& = delete;

    /// Read EDF or EDF+ codes in their native integer width. BDF and BDF+ require int32_t.
    [[nodiscard]] std::size_t read_digital_at(std::size_t id, std::uint64_t first, std::span<std::int16_t> out) const
    {
        detail::validate_sample_output<std::int16_t>(header_.width);
        return read_at_impl(id, first, out);
    }

    /// Read digital codes from a zero-based sample index. Return the number copied, or zero at EOF.
    /// An index beyond EOF throws Error. A short read leaves the rest of the buffer untouched.
    [[nodiscard]] std::size_t read_digital_at(std::size_t id, std::uint64_t first, std::span<std::int32_t> out) const
    {
        return read_at_impl(id, first, out);
    }

    /// Read calibrated values in the channel's physical unit and return the number copied.
    [[nodiscard]] std::size_t read_physical_at(std::size_t id, std::uint64_t first, std::span<double> out) const
    {
        return read_at_impl(id, first, out);
    }

    /// Read calibrated values into a single-precision buffer and return the number copied.
    [[nodiscard]] std::size_t read_physical_at(std::size_t id, std::uint64_t first, std::span<float> out) const
    {
        return read_at_impl(id, first, out);
    }

    /// Fill an exact-size window with native EDF or EDF+ codes.
    template<ReadRange Range = TimeRange>
    void read_digital(std::size_t channel, Range range, std::span<std::int16_t> out) const
    {
        read_channel(channel, range, out);
    }

    /// Fill exactly one channel's window with digital codes. The buffer must match sample_count(channel, range).
    template<ReadRange Range = TimeRange>
    void read_digital(std::size_t channel, Range range, std::span<std::int32_t> out) const
    {
        read_channel(channel, range, out);
    }

    /// Fill an exact-size window with single-precision calibrated values.
    template<ReadRange Range = TimeRange>
    void read_physical(std::size_t channel, Range range, std::span<float> out) const
    {
        read_channel(channel, range, out);
    }

    /// Fill an exact-size window with double-precision calibrated values.
    template<ReadRange Range = TimeRange>
    void read_physical(std::size_t channel, Range range, std::span<double> out) const
    {
        read_channel(channel, range, out);
    }

    /// Resize a vector to the actual window length and fill it with digital codes.
    template<DigitalSample T, ReadRange Range = TimeRange>
    void read_digital(std::size_t channel, Range range, std::vector<T>& out) const
    {
        read_channel(channel, range, out);
    }

    /// Resize a vector to the actual window length and fill it in the channel's physical unit.
    template<PhysicalSample T, ReadRange Range = TimeRange>
    void read_physical(std::size_t channel, Range range, std::vector<T>& out) const
    {
        read_channel(channel, range, out);
    }

    /// Fill one row of digital codes per channel, resizing each to its own sample count.
    template<DigitalSample T, ReadRange Range = TimeRange>
    void read_digital(std::span<const std::size_t> channels, Range range, std::vector<std::vector<T>>& out) const
    {
        window_into(channels, range, out);
    }

    /// Fill each row in its channel's physical unit, resizing it to the channel's sample count.
    template<PhysicalSample T, ReadRange Range = TimeRange>
    void read_physical(std::span<const std::size_t> channels, Range range, std::vector<std::vector<T>>& out) const
    {
        window_into(channels, range, out);
    }

    /// Fill non-overlapping rows of native EDF or EDF+ codes.
    template<ReadRange Range = TimeRange>
    void read_digital(std::span<const std::size_t> channels, Range range,
                      std::span<const std::span<std::int16_t>> out) const
    {
        window_into(channels, range, out);
    }

    /// Fill non-overlapping rows of digital codes. Each row must fit its channel's window exactly.
    template<ReadRange Range = TimeRange>
    void read_digital(std::span<const std::size_t> channels, Range range,
                      std::span<const std::span<std::int32_t>> out) const
    {
        window_into(channels, range, out);
    }

    /// Fill non-overlapping, exact-size rows of calibrated single-precision samples.
    template<ReadRange Range = TimeRange>
    void read_physical(std::span<const std::size_t> channels, Range range, std::span<const std::span<float>> out) const
    {
        window_into(channels, range, out);
    }

    /// Fill non-overlapping, exact-size rows of calibrated double-precision samples.
    template<ReadRange Range = TimeRange>
    void read_physical(std::span<const std::size_t> channels, Range range, std::span<const std::span<double>> out) const
    {
        window_into(channels, range, out);
    }

    /// Fill a digital matrix on a shared sample grid. Use separate rows for mixed rates.
    template<DigitalSample T, ReadRange Range = TimeRange>
    void read_digital(std::span<const std::size_t> channels, Range range, MatrixView<T> out) const
    {
        window_into(channels, range, out);
    }

    /// Fill a matrix on a shared sample grid, preserving each channel's physical unit.
    template<PhysicalSample T, ReadRange Range = TimeRange>
    void read_physical(std::span<const std::size_t> channels, Range range, MatrixView<T> out) const
    {
        window_into(channels, range, out);
    }

    /// Apply a window to all waveform channels in file order.
    template<ReadRange Range, class Rows>
    void read_digital(Range range, Rows&& out) const
        requires requires(std::span<const std::size_t> ids) { read_digital(ids, range, std::forward<Rows>(out)); }
    {
        read_digital(all_channels(), range, std::forward<Rows>(out));
    }

    template<ReadRange Range, class Rows>
    void read_physical(Range range, Rows&& out) const
        requires requires(std::span<const std::size_t> ids) { read_physical(ids, range, std::forward<Rows>(out)); }
    {
        read_physical(all_channels(), range, std::forward<Rows>(out));
    }

    /// Omit the range to read every native sample, including records after gaps.
    /// Vectors resize automatically. Fixed outputs must match the complete channel lengths.
    template<class Output>
    void read_digital(std::size_t channel, Output&& out) const
        requires requires { read_digital(channel, SampleRange{}, std::forward<Output>(out)); }
    {
        read_digital(channel, SampleRange{}, std::forward<Output>(out));
    }

    template<class Output>
    void read_physical(std::size_t channel, Output&& out) const
        requires requires { read_physical(channel, SampleRange{}, std::forward<Output>(out)); }
    {
        read_physical(channel, SampleRange{}, std::forward<Output>(out));
    }

    template<class Rows>
    void read_digital(std::span<const std::size_t> channels, Rows&& out) const
        requires requires { read_digital(channels, SampleRange{}, std::forward<Rows>(out)); }
    {
        read_digital(channels, SampleRange{}, std::forward<Rows>(out));
    }

    template<class Rows>
    void read_physical(std::span<const std::size_t> channels, Rows&& out) const
        requires requires { read_physical(channels, SampleRange{}, std::forward<Rows>(out)); }
    {
        read_physical(channels, SampleRange{}, std::forward<Rows>(out));
    }

    /// Read all waveform channels in file order, excluding annotation tracks.
    template<class Rows>
    void read_digital(Rows&& out) const
        requires requires(std::span<const std::size_t> ids) { read_digital(ids, std::forward<Rows>(out)); }
    {
        read_digital(all_channels(), std::forward<Rows>(out));
    }

    /// Read all waveform channels in file order, each in its own physical unit.
    template<class Rows>
    void read_physical(Rows&& out) const
        requires requires(std::span<const std::size_t> ids) { read_physical(ids, std::forward<Rows>(out)); }
    {
        read_physical(all_channels(), std::forward<Rows>(out));
    }

private:
    // Prefer per-channel reads when the requested data occupies under roughly
    // one quarter of a record. Otherwise amortize I/O across whole records.
    static constexpr unsigned sparse_read_divisor = 4;
    static constexpr std::uint64_t target_batch_bytes = 8 * 1024 * 1024;

    std::uint64_t records_per_batch() const
    {
        return std::max<std::uint64_t>(1, target_batch_bytes / header_.record_bytes);
    }

    detail::FileSource file_;
    detail::ReadHeader header_;
    mutable std::vector<Annotation> annotations_;
    std::vector<std::chrono::nanoseconds> record_onsets_;
    bool lazy_annotations_ = false;
    std::unique_ptr<std::once_flag> annotation_once_ = std::make_unique<std::once_flag>();

    void normalize_annotations() const
    {
        const auto offset = header_.info.subsecond();
        for (auto& annotation : annotations_) {
            if (annotation.onset.count() < (std::numeric_limits<std::int64_t>::min)() + offset.count())
                throw Error("Annotation onset overflows");
            annotation.onset -= offset;
        }
    }

    // For index < samples, the whole part fits within duration. The leftover
    // product fits in 64 bits because both factors fit in 32 bits.
    static SampleTime time_within_record(std::uint32_t index, std::uint32_t samples, std::uint64_t duration)
    {
        const auto part = index * (duration % samples);
        const auto whole = index * (duration / samples) + part / samples;
        return {std::chrono::nanoseconds{static_cast<std::chrono::nanoseconds::rep>(whole)},
                static_cast<std::uint32_t>(part % samples), samples};
    }

    // First sample at or after elapsed nanoseconds within a record.
    static std::uint64_t sample_offset_at_or_after(std::chrono::nanoseconds elapsed_time, std::uint32_t samples,
                                                   std::uint64_t duration)
    {
        const auto elapsed = static_cast<std::uint64_t>(elapsed_time.count());
        if (elapsed <= (std::numeric_limits<std::uint64_t>::max)() / samples) {
            const auto product = elapsed * samples;
            return product / duration + (product % duration != 0);
        }

        // For an integer nanosecond target, comparing whole nanoseconds is exact.
        std::uint32_t first = 0;
        std::uint32_t last = samples;
        while (first < last) {
            const auto i = first + (last - first) / 2;
            if (time_within_record(i, samples, duration).whole_nanoseconds < elapsed_time)
                first = i + 1;
            else
                last = i;
        }
        return first;
    }

    const detail::Channel& channel(std::size_t signal) const
    {
        if (signal >= header_.data_channels.size()) throw Error("Signal index out of range");
        return header_.channels[header_.data_channels[signal]];
    }

    // Mapped reads use the file view directly. Positional reads borrow the stack buffer
    // when possible and keep any larger allocation local to the call.
    std::span<char> prepare_read_buffer(std::uint64_t capacity, std::unique_ptr<char[]>& heap,
                                        std::span<char> stack_buffer = {}) const
    {
        if (file_.mapped()) return {};
        if (capacity > std::vector<char>{}.max_size()) throw Error("Data record too large");
        const auto size = static_cast<std::size_t>(capacity);
        if (size <= stack_buffer.size()) return stack_buffer.first(size);
        heap = std::make_unique_for_overwrite<char[]>(size);
        return {heap.get(), size};
    }

    template<class Row>
    std::size_t read_at_impl(std::size_t signal, std::uint64_t first, Row out) const
    {
        const auto& ch = channel(signal);
        const auto spr = ch.spec.samples_per_record;
        const auto total = detail::product(header_.records, spr);
        if (first > total) throw Error("Sample offset out of range");
        auto count = static_cast<std::size_t>(std::min<std::uint64_t>(out.size(), total - first));
        if (!count) return 0;

        const auto first_record = first / spr;
        const auto offset = first % spr;

        std::array<char, 1024> small_buffer;
        const auto channel_bytes = detail::product(spr, header_.width);
        const bool small_read = count <= small_buffer.size() / header_.width;
        if (small_read && (count <= spr - offset || channel_bytes == header_.record_bytes)) {
            const auto bytes = file_.read_view(
                header_.header_bytes + first_record * header_.record_bytes + ch.offset + offset * header_.width,
                count * header_.width, small_buffer);
            detail::decode(header_.width, reinterpret_cast<const unsigned char*>(bytes.data()), out.subspan(0, count),
                           ch.spec);
            return count;
        }

        // Coalesce short reads across nearby records, including low-rate channels in mixed-rate files.
        const auto last_record = (first + count - 1) / spr;
        constexpr std::size_t min_record_bytes_for_split_read = 64 * 1024;
        const bool short_boundary_read =
            small_read && last_record - first_record == 1 && header_.record_bytes >= min_record_bytes_for_split_read;
        const bool nearby_records =
            small_read && !file_.mapped() &&
            last_record - first_record <= min_record_bytes_for_split_read / header_.record_bytes;
        if (first_record == last_record || header_.record_bytes > target_batch_bytes ||
            (!nearby_records && channel_bytes * sparse_read_divisor < header_.record_bytes) || short_boundary_read) {
            // At most the first fragment and the following record determine the largest read.
            const auto first_part = (std::min<std::size_t>)(count, spr - offset);
            const auto largest = (std::max)(first_part, (std::min<std::size_t>)(spr, count - first_part));
            const auto capacity = largest * header_.width;
            std::unique_ptr<char[]> heap;
            const auto buffer = prepare_read_buffer(capacity, heap, small_buffer);
            std::size_t written = 0;
            auto lo = offset;
            for (auto r = first_record; written < count; ++r) {
                const auto n = (std::min<std::size_t>)(count - written, spr - lo);
                const auto bytes =
                    file_.read_view(header_.header_bytes + r * header_.record_bytes + ch.offset + lo * header_.width,
                                    n * header_.width, buffer);
                detail::decode(header_.width, reinterpret_cast<const unsigned char*>(bytes.data()),
                               out.subspan(written, n), ch.spec);
                written += n;
                lo = 0;
            }
            return written;
        }

        // Read contiguous slabs rather than issuing one seek per sample or record.
        // Bound temporary storage so enormous recordings remain streamable.
        // A single-channel pass consumes one slice from each interleaved record.
        // Keep its read/decode working set smaller than an all-channel batch.
        constexpr std::uint64_t single_channel_batch_bytes = 1024 * 1024;
        const auto records = (std::max)(std::uint64_t{1}, single_channel_batch_bytes / header_.record_bytes);
        const auto batch_records = (std::min)(records, last_record - first_record + 1);
        const auto capacity = detail::product(batch_records, header_.record_bytes);
        std::unique_ptr<char[]> heap;
        const auto buffer = prepare_read_buffer(capacity, heap);
        std::size_t written = 0;
        for (auto r = first_record; r <= last_record;) {
            const auto n = (std::min)(batch_records, last_record - r + 1);
            const auto size = detail::product(n, header_.record_bytes);
            const auto bytes = file_.read_view(header_.header_bytes + detail::product(r, header_.record_bytes),
                                               static_cast<std::size_t>(size), buffer);

            for (std::uint64_t j = 0; j < n; ++j) {
                const auto record = r + j;
                const auto lo = record == first_record ? first % spr : 0;
                const auto hi = record == last_record ? (first + count - 1) % spr + 1 : spr;
                auto* ptr = reinterpret_cast<const unsigned char*>(bytes.data() + j * header_.record_bytes + ch.offset +
                                                                   lo * header_.width);
                detail::decode(header_.width, ptr, out.subspan(written, static_cast<std::size_t>(hi - lo)), ch.spec);
                written += static_cast<std::size_t>(hi - lo);
            }
            r += n;
        }
        return written;
    }

    using SampleBounds = std::pair<std::uint64_t, std::uint64_t>;

    std::vector<std::size_t> all_channels() const
    {
        std::vector<std::size_t> ids(signals().size());
        std::iota(ids.begin(), ids.end(), std::size_t{0});
        return ids;
    }

    static void validate_range(TimeRange range)
    {
        if (range.begin.count() < 0 || range.end < range.begin) throw Error("Invalid time range");
    }

    static void validate_range(SampleRange range)
    {
        if (range.stop && *range.stop < range.start) throw Error("Invalid sample range");
    }

    SampleBounds sample_bounds(std::size_t channel, TimeRange range) const
    {
        validate_range(range);
        return {sample_index_at_or_after(channel, range.begin), sample_index_at_or_after(channel, range.end)};
    }

    SampleBounds sample_bounds(std::size_t channel, SampleRange range) const
    {
        validate_range(range);
        const auto total = sample_count(channel);
        if (range.start > total) throw Error("Sample offset out of range");
        return {range.start, (std::min)(range.stop.value_or(total), total)};
    }

    template<Sample T>
    void read_channel(std::size_t channel, ReadRange auto range, std::vector<T>& out) const
    {
        detail::validate_sample_output<T>(header_.width);
        const auto [first, end] = sample_bounds(channel, range);
        if (end - first > out.max_size()) throw Error("Requested window too large");
        out.resize(static_cast<std::size_t>(end - first));
        read_at_impl(channel, first, std::span(out));
    }

    template<Sample T>
    void read_channel(std::size_t channel, ReadRange auto range, std::span<T> out) const
    {
        detail::validate_sample_output<T>(header_.width);
        const auto [first, end] = sample_bounds(channel, range);
        if (out.size() != end - first) throw Error("Window output length differs from native sample count");
        read_at_impl(channel, first, out);
    }

    template<class Rows>
    static auto window_row(Rows& rows, std::size_t i)
    {
        return std::span(rows[i]);
    }

    template<class T>
    static detail::StridedSamples<T> window_row(MatrixView<T>& matrix, std::size_t i)
    {
        return {matrix.storage().data() + i * matrix.channel_stride(), matrix.samples(), matrix.sample_stride()};
    }

    template<class T>
    static void prepare_window(MatrixView<T> out, const std::vector<SampleBounds>& bounds)
    {
        if (out.channels() != bounds.size()) throw Error("Matrix must have one row per requested signal");
        for (const auto& [first, end] : bounds)
            if (out.samples() != end - first)
                throw Error("Matrix columns must match each channel's window sample count");
    }

    template<class T>
    static void prepare_window(std::vector<std::vector<T>>& out, const std::vector<SampleBounds>& bounds)
    {
        out.resize(bounds.size());
        for (std::size_t i = 0; i < bounds.size(); ++i) {
            const auto& [begin, end] = bounds[i];
            out[i].resize(static_cast<std::size_t>(end - begin));
        }
    }

    template<class T>
    static void prepare_window(std::span<const std::span<T>> out, const std::vector<SampleBounds>& bounds)
    {
        if (out.size() != bounds.size()) throw Error("Window output must have one row per requested signal");
        for (std::size_t i = 0; i < bounds.size(); ++i) {
            const auto& [begin, end] = bounds[i];
            if (out[i].size() != end - begin) throw Error("Window output length differs from native sample count");
        }
        if (overlapping_rows(out)) throw Error("Window output rows overlap");
    }

    template<class T>
    static bool overlapping_rows(std::span<const std::span<T>> rows)
    {
        std::vector<std::span<T>> sorted;
        sorted.reserve(rows.size());
        for (auto row : rows)
            if (!row.empty()) sorted.push_back(row);

        std::ranges::sort(sorted, std::less<>{}, &std::span<T>::data);
        return std::ranges::adjacent_find(
                   sorted, [](auto a, auto b) { return std::less<>{}(b.data(), a.data() + a.size()); }) != sorted.end();
    }

    template<class Row>
    void decode_window_record(const detail::Channel& ch, SampleBounds bounds, std::uint64_t record,
                              const char* channel_data, Row out) const
    {
        const auto& [window_begin, window_end] = bounds;
        const auto base = record * ch.spec.samples_per_record;
        const auto begin = (std::max)(window_begin, base);
        const auto end = (std::min)(window_end, base + ch.spec.samples_per_record);
        if (begin >= end) return;

        auto ptr = reinterpret_cast<const unsigned char*>(channel_data + (begin - base) * header_.width);
        detail::decode(
            header_.width, ptr,
            out.subspan(static_cast<std::size_t>(begin - window_begin), static_cast<std::size_t>(end - begin)),
            ch.spec);
    }

    template<class Rows>
    void read_sparse_groups(std::span<const std::size_t> signals, const std::vector<SampleBounds>& bounds, Rows& result,
                            std::uint64_t first_record, std::uint64_t end_record) const
    {
        struct Row
        {
            const detail::Channel* channel;
            std::size_t index;
        };

        std::vector<Row> rows;
        rows.reserve(signals.size());
        for (std::size_t i = 0; i < signals.size(); ++i)
            rows.push_back({&channel(signals[i]), i});

        // Sort input locations only; each row still writes directly into its requested destination.
        auto offset = [](const Row& row) { return row.channel->offset; };
        std::ranges::sort(rows, {}, offset);

        std::vector<char> buffer;
        std::span<const Row> remaining = rows;
        while (!remaining.empty()) {
            const auto& first = remaining.front();
            const auto start = offset(first);
            std::uint64_t end;
            std::size_t count = 0;
            do {
                const auto& ch = *remaining[count].channel;
                end = ch.offset + detail::product(ch.spec.samples_per_record, header_.width);
                ++count;
            } while (count < remaining.size() && offset(remaining[count]) <= end);

            if (count == 1) {
                const auto i = first.index;
                read_at_impl(signals[i], bounds[i].first, window_row(result, i));
            }
            else {
                const auto size = static_cast<std::size_t>(end - start);
                if (!file_.mapped()) buffer.resize(size);
                for (auto r = first_record; r < end_record; ++r) {
                    const auto bytes =
                        file_.read_view(header_.header_bytes + r * header_.record_bytes + start, size, buffer);
                    for (const auto& row : remaining.first(count)) {
                        const auto i = row.index;
                        decode_window_record(*row.channel, bounds[i], r, bytes.data() + (offset(row) - start),
                                             window_row(result, i));
                    }
                }
            }
            remaining = remaining.subspan(count);
        }
    }

    enum class WindowRead
    {
        per_channel,
        adjacent_channels,
        file_order_groups,
        whole_records
    };

    WindowRead choose_window_read(std::span<const std::size_t> signals, std::uint64_t selected_bytes,
                                  std::uint64_t record_count) const
    {
        if (signals.size() == 1) return WindowRead::per_channel;
        if (selected_bytes >= header_.record_bytes / sparse_read_divisor) return WindowRead::whole_records;
        if (record_count < 3 || selected_bytes > target_batch_bytes) return WindowRead::per_channel;

        // Adjacent channels in request order share one contiguous read per record.
        bool all_adjacent = true;
        bool can_group_in_file_order = false;
        for (std::size_t i = 1; i < signals.size(); ++i) {
            const auto& left = channel(signals[i - 1]);
            const auto end = left.offset + detail::product(left.spec.samples_per_record, header_.width);
            const auto next = channel(signals[i]).offset;
            if (end != next) all_adjacent = false;
            if (end >= next) can_group_in_file_order = true;
            if (!all_adjacent && can_group_in_file_order) break;
        }
        if (all_adjacent) return WindowRead::adjacent_channels;
        if (!can_group_in_file_order) return WindowRead::per_channel;

        return WindowRead::file_order_groups;
    }

    template<class Rows>
    void window_into(std::span<const std::size_t> signals, ReadRange auto range, Rows& result) const
    {
        using T = typename decltype(window_row(result, 0))::value_type;
        detail::validate_sample_output<T>(header_.width);
        if (signals.empty()) validate_range(range);

        std::vector<SampleBounds> bounds;
        bounds.reserve(signals.size());
        std::uint64_t selected_bytes = 0;
        std::uint64_t first_record = header_.records;
        std::uint64_t end_record = 0;
        bool mixed_rates = false;
        std::uint32_t previous_spr = 0;
        for (auto id : signals) {
            const auto spr = channel(id).spec.samples_per_record;
            selected_bytes += detail::product(spr, header_.width);
            // Equal sample rates share sample and record bounds, including across gaps.
            if (!bounds.empty() && spr == previous_spr) {
                bounds.push_back(bounds.back());
                continue;
            }
            if (!bounds.empty()) mixed_rates = true;
            previous_spr = spr;
            const auto [lo, hi] = sample_bounds(id, range);
            if (hi - lo > std::vector<T>{}.max_size()) throw Error("Requested window too large");

            bounds.emplace_back(lo, hi);
            if (lo < hi) {
                first_record = (std::min)(first_record, lo / spr);
                end_record = (std::max)(end_record, (hi - 1) / spr + 1);
            }
        }

        if constexpr (std::same_as<Rows, MatrixView<T>>) {
            if (mixed_rates) throw Error("Matrix channels must have the same sampling rate");
        }
        prepare_window(result, bounds);
        if (first_record >= end_record) return;

        // The same indices can span widely separated records at different sample rates.
        bool separate = false;
        if constexpr (std::same_as<decltype(range), SampleRange>)
            separate = mixed_rates && (range.start != 0 || range.stop.has_value());
        const auto strategy =
            separate ? WindowRead::per_channel : choose_window_read(signals, selected_bytes, end_record - first_record);
        if (strategy == WindowRead::per_channel) {
            for (std::size_t i = 0; i < signals.size(); ++i)
                read_at_impl(signals[i], bounds[i].first, window_row(result, i));
            return;
        }
        if constexpr (std::same_as<Rows, MatrixView<T>>) {
            if (result.sample_stride() == 1) {
                // Resolve each row once, including any padding between channels.
                std::vector<std::span<T>> rows;
                rows.reserve(signals.size());
                for (std::size_t i = 0; i < signals.size(); ++i)
                    rows.push_back(result.storage().subspan(i * result.channel_stride(), result.samples()));
                auto spans = std::span(rows);
                return read_window_data(signals, bounds, spans, strategy, selected_bytes, first_record, end_record);
            }
        }
        read_window_data(signals, bounds, result, strategy, selected_bytes, first_record, end_record);
    }

    template<class Rows>
    void read_window_data(std::span<const std::size_t> signals, const std::vector<SampleBounds>& bounds, Rows& result,
                          WindowRead strategy, std::uint64_t selected_bytes, std::uint64_t first_record,
                          std::uint64_t end_record) const
    {
        if (strategy == WindowRead::file_order_groups) {
            read_sparse_groups(signals, bounds, result, first_record, end_record);
            return;
        }

        const bool grouped = strategy == WindowRead::adjacent_channels;
        const auto batch = grouped ? 1 : (std::min)(records_per_batch(), end_record - first_record);
        const auto stride = grouped ? selected_bytes : header_.record_bytes;
        // Start at the first selected channel, retaining the original end of every read.
        const auto first_id = grouped || signals.front() == 0 ? signals.front() : (std::ranges::min)(signals);
        const auto offset = channel(first_id).offset;
        const auto prefix = grouped ? 0 : offset;
        const auto capacity = detail::product(batch, stride) - prefix;
        std::unique_ptr<char[]> heap;
        const auto buffer = prepare_read_buffer(capacity, heap);
        for (auto r = first_record; r < end_record;) {
            const auto n = (std::min)(batch, end_record - r);
            const auto size = static_cast<std::size_t>(n * stride - prefix);
            const auto bytes =
                file_.read_view(header_.header_bytes + r * header_.record_bytes + offset, size, buffer, prefix);

            for (std::size_t i = 0; i < signals.size(); ++i) {
                const auto& ch = channel(signals[i]);
                const auto row = window_row(result, i);
                if constexpr (requires { row.data(); }) {
                    const auto spr = ch.spec.samples_per_record;
                    const auto base = r * spr;
                    if (n > 1 && bounds[i].first <= base && bounds[i].second >= (r + n) * spr) {
                        const auto* first = reinterpret_cast<const unsigned char*>(bytes.data() + (ch.offset - offset));
                        const auto blocks = [&](auto decode_block) {
                            for (std::size_t j = 0; j < n; ++j)
                                decode_block(first + j * stride, row.subspan(base - bounds[i].first + j * spr, spr));
                        };
                        using T = typename decltype(row)::value_type;
                        if (header_.width == detail::edf_spec.sample_bytes)
                            detail::with_sample_decoder<detail::edf_spec.sample_bytes, T>(ch.spec, spr, blocks);
                        else
                            detail::with_sample_decoder<detail::bdf_spec.sample_bytes, T>(ch.spec, spr, blocks);
                        continue;
                    }
                }
                for (auto rec = r; rec < r + n; ++rec) {
                    const auto* data = bytes.data() + (rec - r) * stride + (ch.offset - offset);
                    decode_window_record(ch, bounds[i], rec, data, row);
                }
            }
            r += n;
        }
    }

    bool read_annotation_record(std::uint64_t record, AnnotationMode mode, std::vector<char>& bytes,
                                std::chrono::nanoseconds& onset) const
    {
        bool first = true;
        for (const auto& channel : header_.channels) {
            if (!channel.annotation) continue;
            bytes.resize(static_cast<std::size_t>(channel.spec.samples_per_record) * header_.width);
            file_.read_at(header_.header_bytes + record * header_.record_bytes + channel.offset, bytes);
            if (detail::parse_tals(bytes, first, mode, onset, annotations_)) return true;
            if (mode == AnnotationMode::none) break;
            first = false;
        }
        return false;
    }

    void validate_next_onset(std::chrono::nanoseconds previous, std::chrono::nanoseconds onset) const
    {
        const std::chrono::nanoseconds duration = header_.info.record_duration;
        if (previous > (std::chrono::nanoseconds::max)() - duration) throw Error("Record onset overflows");
        const std::chrono::nanoseconds expected = previous + duration;
        if (header_.discontinuous ? onset < expected : onset != expected) throw Error("Invalid record onset sequence");
    }

    void initialize_annotations(AnnotationMode mode)
    {
        if (header_.discontinuous) {
            if (header_.records > record_onsets_.max_size()) throw Error("Too many data records");
            record_onsets_.resize(static_cast<std::size_t>(header_.records));
        }

        if (header_.info.format == Format::edf_plus || header_.info.format == Format::bdf_plus) {
            if (std::none_of(header_.channels.begin(), header_.channels.end(),
                             [](const detail::Channel& c) { return c.annotation; }))
                throw Error("EDF+ requires an annotation signal");

            // EDFlib only honors the stop marker for a single annotation channel.
            if (mode == AnnotationMode::until_recording_ends &&
                header_.channels.size() - header_.data_channels.size() > 1)
                mode = AnnotationMode::all;
            lazy_annotations_ = mode == AnnotationMode::lazy;

            bool stopped = false;
            std::vector<char> bytes;
            std::chrono::nanoseconds previous{};
            const auto scan_records =
                (!header_.discontinuous && (mode == AnnotationMode::none || mode == AnnotationMode::lazy))
                    ? std::min<std::uint64_t>(1, header_.records)
                    : header_.records;
            for (std::uint64_t r = 0; r < scan_records; ++r) {
                std::chrono::nanoseconds onset{};
                const auto scan_mode = stopped || mode == AnnotationMode::lazy ? AnnotationMode::none : mode;
                if (read_annotation_record(r, scan_mode, bytes, onset)) stopped = true;

                if (r == 0) {
                    if (onset.count() < 0 || onset >= std::chrono::seconds{1})
                        throw Error("Invalid first record onset");
                    if (header_.info.start > (decltype(header_.info.start)::max)() - onset)
                        throw Error("Recording start exceeds nanosecond range");
                    header_.info.start += onset;
                }
                if (r) validate_next_onset(previous, onset);
                if (header_.discontinuous) record_onsets_[r] = onset;
                previous = onset;
                if (stopped && !header_.discontinuous) break;
            }

            normalize_annotations();
        }
    }
};
}  // namespace fastbdf
