#pragma once

#include <chrono>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fastbdf
{
/// Signed digital samples. Reader accepts int16_t output only for EDF and EDF+.
template<class T>
concept DigitalSample = std::same_as<T, std::int16_t> || std::same_as<T, std::int32_t>;

/// Floating-point types for calibrated samples.
template<class T>
concept PhysicalSample = std::same_as<T, float> || std::same_as<T, double>;

/// Sample types shared by Reader and Writer.
template<class T>
concept Sample = DigitalSample<T> || PhysicalSample<T>;

/// File access strategy selected when opening a reader.
enum class FileAccess
{
    positional, ///< Read by file offset for the lifetime of the reader (default).
    mapped      ///< Map the file read-only at open. Keep it unchanged until the reader is destroyed.
};

/// Choose when the reader loads Plus annotations. Record timing is handled independently.
enum class AnnotationMode
{
    none,                 ///< Skip annotation text.
    lazy,                 ///< Parse and cache annotations on the first Reader::annotations() call.
    all,                  ///< Load all annotations when opening the file.
    until_recording_ends  ///< Stop after a "Recording ends" marker for a single annotation channel.
};

/// Policy for reconciling the header count with the size of the data section.
enum class RecordCountPolicy
{
    strict, ///< Require whole records and agreement with any known header count.
    infer   ///< Read all complete records based on file length and skip a partial final record.
};

/// Policies for opening a recording. Omitted fields use the defaults of Reader(path).
struct ReaderOptions
{
    AnnotationMode annotations = AnnotationMode::lazy;
    FileAccess access = FileAccess::positional;
    RecordCountPolicy record_count_policy = RecordCountPolicy::strict;
};

/// Placement of annotation channels among waveform channels in a Plus file.
enum class AnnotationPosition
{
    start,
    middle,
    end
};

/// How the writer handles non-finite floating-point samples.
enum class NonFinitePolicy
{
    reject, ///< Reject the entire write call before encoding any samples.
    clamp   ///< Map NaN and -infinity to the lower physical endpoint, +infinity to the upper.
};

/// Configure sample encoding and the annotation space reserved in each Plus record.
struct WriterOptions
{
    std::size_t annotation_signals = 1;
    std::size_t annotation_bytes_per_signal = 120; ///< Multiple of 2 for EDF+ or 3 for BDF+.
    AnnotationPosition annotation_position = AnnotationPosition::end;
    NonFinitePolicy non_finite = NonFinitePolicy::reject;
};

/// EDF stores signed 16-bit samples and BDF stores signed 24-bit samples. Plus formats support annotations.
enum class Format
{
    edf,
    bdf,
    edf_plus,
    bdf_plus
};

/// Inclusive digital endpoints of the channel calibration.
struct DigitalRange
{
    std::int32_t min;
    std::int32_t max;
};

/// Physical values corresponding to the digital endpoints, in the channel's unit.
struct PhysicalRange
{
    double min;
    double max;
};

namespace detail
{
struct FormatSpec
{
    unsigned sample_bytes;
    DigitalRange digital_range;
    std::string_view annotation_label;

    constexpr bool allows_digital_range(std::int64_t minimum, std::int64_t maximum) const
    {
        return digital_range.min <= minimum && minimum < maximum && maximum <= digital_range.max;
    }
};

inline constexpr FormatSpec edf_spec{2, {-32768, 32767}, "EDF Annotations"};
inline constexpr FormatSpec bdf_spec{3, {-8388608, 8388607}, "BDF Annotations"};

constexpr bool is_bdf(Format format)
{
    return format == Format::bdf || format == Format::bdf_plus;
}

constexpr const FormatSpec& format_spec(Format format)
{
    return is_bdf(format) ? bdf_spec : edf_spec;
}

constexpr bool is_reserved_annotation_label(std::string_view label)
{
    return label == edf_spec.annotation_label || label == bdf_spec.annotation_label;
}
} // namespace detail

/// Exact elapsed time in nanoseconds, equal to whole_nanoseconds plus numerator / denominator.
struct SampleTime
{
    std::chrono::nanoseconds whole_nanoseconds{};
    std::uint32_t numerator{};
    std::uint32_t denominator{1};
};

/// Half-open window [begin, end) in nanoseconds relative to the first record.
struct TimeRange
{
    std::chrono::nanoseconds begin{};
    std::chrono::nanoseconds end{};
};

/// Half-open native sample indices [start, stop) on each channel. Omit stop to read through EOF.
struct SampleRange
{
    std::uint64_t start{};
    std::optional<std::uint64_t> stop{};
};

namespace bdf_status
{
inline constexpr char label[] = "Status"; ///< Signal label used by BioSemi.
} // namespace bdf_status

/// Waveform metadata shared by readers and writers.
struct SignalSpec
{
    std::string label;
    std::string unit;
    std::string transducer;
    std::string prefilter;
    PhysicalRange physical_range{-1, 1};
    /// An omitted range is resolved against the final format by Writer::create().
    std::optional<DigitalRange> digital_range;
    /// Required input for writing. Readers derive it from the file layout.
    double sample_rate_hz{};
    /// Output only. Zero on a new signal. Writer::create() always recalculates this from the rate and duration.
    std::uint32_t samples_per_record{};

    /// Create a BioSemi Status signal for the last waveform channel of a BDF or BDF+ recording.
    /// Use write_digital and read_digital with std::int32_t to preserve the signed 24-bit words.
    /// BioSemi uses bits 0-15 for trigger inputs and bits 16-23 for device status.
    /// For a sign-extended sample, extract word & 0xFFFFu and (word & 0xFF0000u) >> 16.
    /// BDF+ text annotations are stored separately in the "BDF Annotations" channel.
    /// See https://www.biosemi.com/faq/file_format.htm and https://www.biosemi.com/faq/trigger_signals.htm
    static SignalSpec bdf_status(double sample_rate_hz)
    {
        constexpr auto range = detail::bdf_spec.digital_range;
        return {.label = fastbdf::bdf_status::label,
                .physical_range = {range.min, range.max},
                .digital_range = range,
                .sample_rate_hz = sample_rate_hz};
    }
};

/// Choose a duration at creation. Zero remains available for annotation-only files.
inline constexpr auto auto_record_duration = std::chrono::nanoseconds{-1};

/// Error categories reported by Error::code().
enum class Errc
{
    invalid_argument,
    invalid_file,
    io,
    invalid_state
};

/// Library exception carrying an Errc category and a message available through what().
class Error : public std::runtime_error
{
public:
    explicit Error(std::string message, Errc code = Errc::invalid_argument)
        : std::runtime_error(std::move(message))
        , code_(code)
    {
    }

    Errc code() const noexcept { return code_; }

private:
    Errc code_;
};

namespace detail
{
inline std::string_view trim_spaces(std::string_view s)
{
    while (!s.empty() && s.front() == ' ')
        s.remove_prefix(1);
    while (!s.empty() && s.back() == ' ')
        s.remove_suffix(1);
    return s;
}
} // namespace detail

/// File metadata supplied to Writer::create() or returned by Writer::info() and Reader::header().
struct RecordingInfo
{
    Format format = Format::edf_plus;
    /// Plus formats store the fraction in the first record's timekeeping annotation.
    std::chrono::sys_time<std::chrono::nanoseconds> start = std::chrono::system_clock::now();
    /// Automatic durations use zero for annotation-only files and the smallest compatible whole seconds otherwise.
    std::chrono::nanoseconds record_duration = auto_record_duration;
    std::string patient;
    std::string recording;

    std::string patient_code;
    std::string patient_name;
    std::string sex;
    std::string birthdate;
    std::string patient_additional;

    std::string admin_code;
    std::string technician;
    std::string equipment;
    std::string recording_additional;

    std::vector<SignalSpec> signals;

    /// Fractional part of the recording start in the range [0, 1 second).
    std::chrono::nanoseconds subsecond() const noexcept
    {
        using namespace std::chrono;
        const auto remainder = start.time_since_epoch() % seconds{1};
        return remainder < nanoseconds::zero() ? remainder + seconds{1} : remainder;
    }

    /// Add a waveform in file order. The duration can still change before creation.
    void add_signal(SignalSpec signal)
    {
        if (!(std::isfinite)(signal.sample_rate_hz) || signal.sample_rate_hz <= 0)
            throw Error("sample_rate_hz must be finite and positive");
        signals.push_back(std::move(signal));
    }
};

/// A Plus annotation with an onset relative to the first record, optional duration and text.
struct Annotation
{
    std::chrono::nanoseconds onset{};
    std::optional<std::chrono::nanoseconds> duration;
    std::string text;
};

/// Metadata for write(). Use Writer for per-channel settings or streaming.
struct WriteMetadata
{
    std::vector<std::string> labels; ///< Empty selects Ch1, Ch2, ... in file order.
    std::string unit; ///< Physical unit shared by all channels.
    std::vector<Annotation> annotations; ///< UTF-8 annotations relative to the recording start, Plus formats only.
    std::optional<Format> format; ///< By default .edf selects EDF+ and .bdf selects BDF+.
    std::chrono::sys_time<std::chrono::nanoseconds> start = std::chrono::system_clock::now();
};

} // namespace fastbdf
