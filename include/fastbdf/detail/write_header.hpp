#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <span>
#include <utility>

#include <fastbdf/detail/edflib_limits.hpp>
#include <fastbdf/detail/header_layout.hpp>
#include <fastbdf/detail/record_duration.hpp>
#include <fastbdf/detail/time.hpp>

namespace fastbdf::detail
{

struct WriteLayout
{
    std::size_t sample_bytes{};
    std::size_t data_bytes{};
    std::size_t record_bytes{};
    std::size_t header_bytes{};
    std::size_t annotation_offset{};
    std::size_t annotation_index{};
    bool plus{};
};

inline std::string field(std::string value, std::size_t width)
{
    if (value.size() > width) throw Error("EDF header field exceeds fixed width");
    for (unsigned char c : value)
        if (c < 32 || c > 126) throw Error("EDF header fields must be printable ASCII");
    value.resize(width, ' ');
    return value;
}

inline std::string decimal(double value)
{
    std::array<char, signal_header::physical_min.width> buf{};
    // Try round-trip representations before reducing precision to fit the field.
    for (auto format : {std::chars_format::fixed, std::chars_format::scientific}) {
        const auto result = std::to_chars(buf.data(), buf.data() + buf.size(), value, format);
        if (result.ec == std::errc{}) return {buf.data(), result.ptr};
    }

    for (int precision = 7; precision >= 0; --precision) {
        auto result = std::to_chars(buf.data(), buf.data() + buf.size(), value, std::chars_format::fixed, precision);
        if (result.ec == std::errc{}) {
            std::string out(buf.data(), result.ptr);
            if (out.find('.') != std::string::npos) {
                while (out.back() == '0')
                    out.pop_back();
                if (out.back() == '.') out.pop_back();
            }
            if ((out == "0" || out == "-0") && value != 0) continue;
            return out;
        }
    }

    for (int precision = 7; precision >= 1; --precision) {
        auto result = std::to_chars(buf.data(), buf.data() + buf.size(), value, std::chars_format::general, precision);
        if (result.ec == std::errc{}) return {buf.data(), result.ptr};
    }
    throw Error("numeric header value cannot fit eight bytes");
}

inline std::string token(std::string value)
{
    if (value.empty()) return "X";
    std::replace(value.begin(), value.end(), ' ', '_');
    return value;
}

inline std::string extended_date(std::chrono::year_month_day d)
{
    return std::format("{:02}-{}-{:04}", unsigned(d.day()), month_names[unsigned(d.month()) - 1], int(d.year()));
}

inline std::string birthdate(std::string_view value)
{
    if (value.empty() || value == "X") return "X";
    if (value.size() != 10 || value[4] != '-' || value[7] != '-') throw Error("birthdate must be YYYY-MM-DD");
    const auto d = std::chrono::year{static_cast<int>(parse_date_time_digits(value.substr(0, 4), "birthdate"))} /
                   std::chrono::month{parse_date_time_digits(value.substr(5, 2), "birthdate")} /
                   std::chrono::day{parse_date_time_digits(value.substr(8, 2), "birthdate")};
    if (!d.ok()) throw Error("invalid birthdate");
    return extended_date(d);
}

inline RecordingHeader make_header(RecordingInfo info)
{
    RecordingHeader header{.format = info.format,
                           .start = info.start,
                           .record_duration = info.record_duration,
                           .patient = std::move(info.patient),
                           .recording = std::move(info.recording),
                           .patient_code = std::move(info.patient_code),
                           .patient_name = std::move(info.patient_name),
                           .sex = std::move(info.sex),
                           .birthdate = std::move(info.birthdate),
                           .patient_additional = std::move(info.patient_additional),
                           .admin_code = std::move(info.admin_code),
                           .technician = std::move(info.technician),
                           .equipment = std::move(info.equipment),
                           .recording_additional = std::move(info.recording_additional)};
    header.signals.reserve(info.signals.size());
    for (auto& signal : info.signals)
        header.signals.push_back({std::move(signal)});
    return header;
}

inline WriteLayout prepare_layout(RecordingHeader& info, WriterOptions& options)
{
    WriteLayout layout;
    const auto& format = format_spec(info.format);
    layout.sample_bytes = format.sample_bytes;
    layout.plus = info.format == Format::edf_plus || info.format == Format::bdf_plus;
    const auto max_record_bytes = layout.sample_bytes * edflib_limits::samples_per_record_limit;

    if ((info.signals.empty() && !layout.plus) || info.signals.size() > 4096) throw Error("invalid signal count");
    const auto year = std::chrono::year_month_day{std::chrono::floor<std::chrono::days>(info.start)}.year();
    if (int(year) < 1985 || int(year) > 2084) throw Error("EDF start year must be 1985 through 2084");
    if (!layout.plus) info.start = std::chrono::floor<std::chrono::seconds>(info.start);

    if (layout.plus &&
        (!options.annotation_signals || options.annotation_signals > 64 || options.annotation_bytes_per_signal < 32 ||
         options.annotation_bytes_per_signal > max_record_bytes ||
         options.annotation_bytes_per_signal % layout.sample_bytes))
        throw Error("invalid annotation channel allocation");
    if (!layout.plus) options.annotation_signals = 0;

    for (const auto& s : info.signals) {
        if (!(std::isfinite)(s.sample_rate_hz) || s.sample_rate_hz <= 0)
            throw Error("sample_rate_hz for '" + s.label + "' must be finite and positive");
    }
    if (info.record_duration == auto_record_duration) {
        // Reserve annotation space before choosing the waveform counts. Keep automatic EDF(+)
        // records within 60 KiB. Explicit durations retain the EDFlib size limit.
        const auto limit = is_bdf(info.format) ? max_record_bytes : std::size_t{61440};
        const auto reserved = options.annotation_signals * options.annotation_bytes_per_signal;
        if (reserved > limit) throw Error("annotation space exceeds the automatic record size limit");
        info.record_duration = choose_record_duration(info.signals, (limit - reserved) / layout.sample_bytes);
    }
    if (info.record_duration.count() < 0 ||
        (info.record_duration.count() == 0 && (!layout.plus || !info.signals.empty())) ||
        format_seconds(info.record_duration, false).size() > fixed_header::record_duration.width)
        throw Error("invalid data record duration");

    for (auto& s : info.signals) {
        s.samples_per_record = samples_at(s.sample_rate_hz, info.record_duration);
        if (!s.samples_per_record)
            throw Error(
                "sample_rate_hz for '" + s.label +
                "' must give a positive whole number of samples per record; choose a compatible record_duration");
        const auto range = s.digital_range.value_or(format.digital_range);
        if (!format.allows_digital_range(range.min, range.max)) throw Error("invalid digital limits");
        s.digital_range = range;

        if (!(std::isfinite)(s.physical_range.min) || !(std::isfinite)(s.physical_range.max) ||
            s.physical_range.min == s.physical_range.max)
            throw Error("invalid physical limits");
        const auto physical_min = decimal(s.physical_range.min);
        const auto physical_max = decimal(s.physical_range.max);
        if (physical_min == physical_max) throw Error("physical limits collapse in header precision");
        auto parse = [](const std::string& str) {
            double x{};
            auto r = std::from_chars(str.data(), str.data() + str.size(), x);
            if (r.ec != std::errc{}) throw Error("invalid calibration");
            return x;
        };
        s.physical_range.min = parse(physical_min);
        s.physical_range.max = parse(physical_max);

        const auto label = detail::trim_spaces(s.label);
        if (is_reserved_annotation_label(label)) throw Error("reserved annotation label");
        if (s.samples_per_record > (max_record_bytes - layout.data_bytes) / layout.sample_bytes)
            throw Error("data record exceeds the EDFlib size limit");
        layout.data_bytes += std::size_t(s.samples_per_record) * layout.sample_bytes;
    }

    layout.annotation_index = options.annotation_position == AnnotationPosition::start
                                  ? 0
                                  : (options.annotation_position == AnnotationPosition::middle ? info.signals.size() / 2
                                                                                               : info.signals.size());
    for (std::size_t i = 0; i < layout.annotation_index; ++i)
        layout.annotation_offset += std::size_t(info.signals[i].samples_per_record) * layout.sample_bytes;
    if (options.annotation_signals &&
        options.annotation_bytes_per_signal > (max_record_bytes - layout.data_bytes) / options.annotation_signals)
        throw Error("data record exceeds the EDFlib size limit");
    layout.record_bytes = layout.data_bytes + options.annotation_signals * options.annotation_bytes_per_signal;
    if (layout.record_bytes > max_record_bytes) throw Error("data record exceeds the EDFlib size limit");

    const auto ns = info.signals.size() + options.annotation_signals;
    if (ns > 4096) throw Error("More than 4096 signals including annotation channels");
    layout.header_bytes = header_size(ns);
    return layout;
}

inline std::string encode_header(const RecordingHeader& info, const WriterOptions& options, const WriteLayout& layout)
{
    const auto& format = format_spec(info.format);
    const auto ns = info.signals.size() + options.annotation_signals;
    const std::chrono::year_month_day ymd{std::chrono::floor<std::chrono::days>(info.start)};
    std::string h(layout.header_bytes, ' ');
    h.replace(fixed_header::version.offset, fixed_header::version.width,
              is_bdf(info.format) ? bdf_version : edf_version);
    auto put = [&](HeaderField spec, std::string value) {
        h.replace(spec.offset, spec.width, field(std::move(value), spec.width));
    };

    std::string patient = info.patient;
    std::string recording = info.recording;
    if (layout.plus) {
        if (!info.sex.empty() && info.sex != "M" && info.sex != "F" && info.sex != "X")
            throw Error("sex must be M, F or X");
        // EDFlib requires the separator after the patient code at byte 72 or
        // earlier.
        if (info.patient_code.size() > 72) throw Error("patient code exceeds the EDFlib header limit");
        patient = token(info.patient_code) + ' ' + token(info.sex) + ' ' + birthdate(info.birthdate) + ' ' +
                  token(info.patient_name);
        if (!info.patient_additional.empty()) patient += ' ' + info.patient_additional;

        recording = "Startdate " + extended_date(ymd) + ' ' + token(info.admin_code) + ' ' + token(info.technician) +
                    ' ' + token(info.equipment);
        if (!info.recording_additional.empty()) recording += ' ' + info.recording_additional;
    }

    put(fixed_header::patient, patient);
    put(fixed_header::recording, recording);
    put(fixed_header::start_date, std::format("{:%d.%m.%y}", ymd));
    put(fixed_header::start_time, std::format("{:%H.%M.%S}", std::chrono::floor<std::chrono::seconds>(info.start)));
    put(fixed_header::header_bytes, std::to_string(layout.header_bytes));
    put(fixed_header::reserved, layout.plus ? (is_bdf(info.format) ? "BDF+C" : "EDF+C") : "");
    put(fixed_header::record_count, "-1");
    put(fixed_header::record_duration, format_seconds(info.record_duration, false));
    put(fixed_header::signal_count, std::to_string(ns));

    std::size_t index = 0;
    auto write_signal = [&](const SignalHeader& signal) {
        auto put_field = [&](HeaderField spec, std::string value) {
            h.replace(fixed_header::size + spec.column_offset(ns, index), spec.width,
                      field(std::move(value), spec.width));
        };
        put_field(signal_header::label, signal.label);
        put_field(signal_header::transducer, signal.transducer);
        put_field(signal_header::unit, signal.unit);
        put_field(signal_header::physical_min, decimal(signal.physical_range.min));
        put_field(signal_header::physical_max, decimal(signal.physical_range.max));
        put_field(signal_header::digital_min, std::to_string(signal.digital_range->min));
        put_field(signal_header::digital_max, std::to_string(signal.digital_range->max));
        put_field(signal_header::prefilter, signal.prefilter);
        put_field(signal_header::samples_per_record, std::to_string(signal.samples_per_record));
        ++index;
    };

    const std::span signals{info.signals};
    for (const auto& signal : signals.first(layout.annotation_index))
        write_signal(signal);
    if (options.annotation_signals) {
        const SignalHeader annotation{
            {.label = std::string(format.annotation_label),
             .physical_range = {-1, 1},
             .digital_range = format.digital_range},
            static_cast<std::uint32_t>(options.annotation_bytes_per_signal / layout.sample_bytes)};
        for (std::size_t i = 0; i < options.annotation_signals; ++i)
            write_signal(annotation);
    }
    for (const auto& signal : signals.subspan(layout.annotation_index))
        write_signal(signal);
    return h;
}

} // namespace fastbdf::detail
