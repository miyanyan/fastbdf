#pragma once

#include <chrono>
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
template<class T>
concept DigitalSample = std::same_as<T, std::int16_t> || std::same_as<T, std::int32_t>;

template<class T>
concept PhysicalSample = std::same_as<T, float> || std::same_as<T, double>;

enum class FileAccess
{
    positional, ///< Read by file offset for the lifetime of the reader (default).
    mapped      ///< Map the file read-only at open. Keep it unchanged until the reader is destroyed.
};

enum class AnnotationMode
{
    none,
    lazy,
    all,
    until_recording_ends
};

enum class RecordCountPolicy
{
    strict, ///< Require whole records and agreement with any known header count.
    infer   ///< Read all complete records based on file length and skip a partial final record.
};

enum class AnnotationPosition
{
    start,
    middle,
    end
};

struct WriterOptions
{
    std::size_t annotation_signals = 1;
    std::size_t annotation_bytes_per_signal = 120;
    AnnotationPosition annotation_position = AnnotationPosition::end;
};

enum class Format
{
    edf,
    bdf,
    edf_plus,
    bdf_plus
};

struct DigitalRange
{
    std::int32_t min;
    std::int32_t max;
};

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

// Exact elapsed time: whole_nanoseconds plus numerator / denominator of one
// nanosecond.
struct SampleTime
{
    std::chrono::nanoseconds whole_nanoseconds{};
    std::uint32_t numerator{};
    std::uint32_t denominator{1};
};

struct TimeRange
{
    std::chrono::nanoseconds begin{};
    std::chrono::nanoseconds end{};
};

/// BioSemi convention for the last waveform channel in a BDF recording.
/// Each sample stores a little-endian 24-bit word. Fastbdf reads it as a
/// sign-extended int32_t. Mask the digital sample to extract either field.
/// BDF+ text events are stored separately in the "BDF Annotations" channel.
/// See https://www.biosemi.com/faq/file_format.htm and https://www.biosemi.com/faq/trigger_signals.htm
namespace bdf_status
{
inline constexpr char label[] = "Status";                     ///< Signal label used by BioSemi.
inline constexpr std::uint32_t trigger_mask = 0x00ffffu;      ///< Bits 0-15: trigger inputs.
inline constexpr std::uint32_t system_mask = 0xff0000u;       ///< Bits 16-23: device status.
} // namespace bdf_status

struct SignalSpec
{
    std::string label;
    std::string unit;
    std::string transducer;
    std::string prefilter;
    PhysicalRange physical_range{-1, 1};
    // An omitted range is resolved against the final format by Writer::create().
    std::optional<DigitalRange> digital_range;
    std::uint32_t samples_per_record = 1;

    /// Append this signal after the other waveforms. Write signed 24-bit codes
    /// as int32_t samples and use reader.select_unique(bdf_status::label) to read them.
    static SignalSpec bdf_status(std::uint32_t samples_per_record)
    {
        constexpr auto range = detail::bdf_spec.digital_range;
        return {.label = fastbdf::bdf_status::label,
                .physical_range = {range.min, range.max},
                .digital_range = range,
                .samples_per_record = samples_per_record};
    }
};

enum class Errc
{
    invalid_argument,
    invalid_file,
    io,
    invalid_state
};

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

struct RecordingInfo
{
    Format format = Format::edf_plus;
    // Plus formats store the fraction in the first record's timekeeping annotation.
    std::chrono::sys_time<std::chrono::nanoseconds> start = std::chrono::system_clock::now();
    std::chrono::nanoseconds record_duration = std::chrono::seconds{1};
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

    std::chrono::nanoseconds subsecond() const noexcept
    {
        using namespace std::chrono;
        const auto remainder = start.time_since_epoch() % seconds{1};
        return remainder < nanoseconds::zero() ? remainder + seconds{1} : remainder;
    }

    void add_signal(SignalSpec signal)
    {
        if (!signal.samples_per_record) throw Error("A signal needs at least one sample per record");
        signals.push_back(std::move(signal));
    }
};

struct Annotation
{
    std::chrono::nanoseconds onset{};
    std::optional<std::chrono::nanoseconds> duration;
    std::string text;
};

} // namespace fastbdf
