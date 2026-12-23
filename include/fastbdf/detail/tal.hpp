#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <fastbdf/detail/time.hpp>

namespace fastbdf::detail
{

inline std::chrono::nanoseconds tal_time(std::string_view text, bool is_duration)
{
    auto digits = text;
    if (!is_duration) {
        if (digits.empty() || (digits.front() != '+' && digits.front() != '-')) throw Error("Invalid annotation onset");
        digits.remove_prefix(1);
    }

    const auto dot = digits.find('.');
    if (digits.empty() || digits.front() == '.' || digits.back() == '.' ||
        (dot != digits.npos && digits.find('.', dot + 1) != digits.npos) ||
        digits.find_first_not_of("0123456789.") != digits.npos)
        throw Error("Invalid TAL time");
    return parse_seconds(text, "TAL time");
}

inline bool valid_annotation_byte(unsigned char c)
{
    return (c >= 32 && c != 127) || c == '\t' || c == '\n' || c == '\r';
}

// TAL bytes are stored consecutively, including all bytes of 16/24 bit words.
inline bool parse_tals(std::span<const char> bytes, bool first_channel, AnnotationMode mode,
                       std::chrono::nanoseconds& record_onset, std::vector<Annotation>& annotations)
{
    std::size_t p = 0;
    if (!first_channel && mode == AnnotationMode::none) return false;
    bool first = true;
    while (p < bytes.size()) {
        if (bytes[p] == '\0') {
            ++p;
            continue;
        }

        const auto begin = p;
        while (p < bytes.size() && bytes[p] != '\0')
            ++p;
        if (p == bytes.size()) throw Error("Unterminated annotation TAL");
        std::string_view tal(bytes.data() + begin, p - begin);
        ++p;

        auto sep = tal.find_first_of("\x14\x15");
        if (sep == tal.npos) throw Error("Invalid annotation onset");
        auto onset = tal_time(tal.substr(0, sep), false);
        std::optional<std::chrono::nanoseconds> duration;
        auto q = sep;
        if (tal[q] == '\x15') {
            auto e = tal.find('\x14', q + 1);
            if (e == tal.npos) throw Error("Invalid annotation duration");
            duration = tal_time(tal.substr(q + 1, e - q - 1), true);
            q = e;
        }

        if (first && first_channel) {
            if (q + 1 >= tal.size() || tal[q + 1] != '\x14' || duration) throw Error("Missing record timekeeping TAL");
            record_onset = onset;
            if (mode == AnnotationMode::none) return false;
            // Skip just the first empty description reserved for record
            // timekeeping. Subsequent descriptions in the same TAL may themselves
            // be events.
            ++q;
        }
        first = false;

        while (q + 1 < tal.size()) {
            if (tal[q] != '\x14') throw Error("Invalid annotation separator");
            auto e = tal.find('\x14', q + 1);
            if (e == tal.npos) throw Error("Unterminated annotation text");
            if (mode != AnnotationMode::none) {
                const auto text = tal.substr(q + 1, e - q - 1);
                if (!std::all_of(text.begin(), text.end(), valid_annotation_byte))
                    throw Error("Invalid annotation text");
                annotations.push_back({onset, duration, std::string(text)});
                if (mode == AnnotationMode::until_recording_ends && text.starts_with("Recording ends")) return true;
            }
            q = e;
        }
    }

    if (first && first_channel) throw Error("Missing record timekeeping TAL");
    return false;
}

inline std::chrono::nanoseconds record_onset(const RecordingInfo& info, std::uint64_t record)
{
    const auto duration = info.record_duration.count();
    const auto offset = info.subsecond();
    if (duration &&
        record > static_cast<std::uint64_t>(((std::numeric_limits<std::int64_t>::max)() - offset.count()) / duration))
        throw Error("record time overflow");
    return info.record_duration * static_cast<std::int64_t>(record) + offset;
}

inline std::string timekeeping(const RecordingInfo& info, std::uint64_t record)
{
    auto s = format_seconds(record_onset(info, record), true);
    s.append("\x14\x14\0", 3);
    return s;
}

inline std::string annotation_tal(const RecordingInfo& info, const Annotation& a)
{
    const auto offset = info.subsecond();
    if (a.onset.count() > (std::numeric_limits<std::int64_t>::max)() - offset.count())
        throw Error("annotation onset overflow");

    auto s = format_seconds(a.onset + offset, true);
    if (a.duration) {
        s += '\x15';
        s += format_seconds(*a.duration, false);
    }

    s += '\x14';
    s += a.text;
    s.append("\x14\0", 2);
    return s;
}

// Pack whole TALs in file order. Only the first channel of each record
// reserves space for timekeeping. Never revisit a gap after advancing.
struct AnnotationCursor
{
    std::uint64_t record{};
    std::size_t offset{};

    std::optional<std::size_t> reserve_in_record(const WriterOptions& options, std::size_t timekeeping_bytes,
                                                 std::size_t bytes)
    {
        const auto width = options.annotation_bytes_per_signal;
        if (!offset) offset = timekeeping_bytes;
        const auto remaining = width - offset % width;
        if (bytes > remaining) offset += remaining;
        if (bytes > width || offset == options.annotation_signals * width) {
            ++record;
            offset = 0;
            return std::nullopt;
        }
        return std::exchange(offset, offset + bytes);
    }

    std::optional<std::size_t> reserve(const RecordingInfo& info, const WriterOptions& options, std::uint64_t records,
                                       std::size_t bytes)
    {
        if (bytes > options.annotation_bytes_per_signal) return std::nullopt;
        while (record < records) {
            const auto prefix = offset ? 0 : timekeeping(info, record).size();
            if (auto pos = reserve_in_record(options, prefix, bytes)) return pos;
        }
        return std::nullopt;
    }
};

inline Error annotation_capacity_error(const RecordingInfo& info, const WriterOptions& options, std::size_t bytes)
{
    const auto width = options.annotation_bytes_per_signal;
    auto reason = bytes > width ? "annotation requires " + std::to_string(bytes) + " bytes and exceeds channel capacity"
                                : "annotation capacity exhausted across available records and channels";
    return Error(std::move(reason) + "; increase annotation_bytes_per_signal when creating the writer " +
                 "(currently " + std::to_string(width) + " bytes, use a multiple of " +
                 std::to_string(format_spec(info.format).sample_bytes) + ")");
}

} // namespace fastbdf::detail
