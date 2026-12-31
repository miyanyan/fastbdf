#include <algorithm>
#include <array>
#include <barrier>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include <fastbdf/anonymize.hpp>
#include <fastbdf/detail/file_source.hpp>
#include <fastbdf/reader.hpp>
#include <fastbdf/writer.hpp>
#include <fastbdf_dev/temp_directory.hpp>
using namespace fastbdf;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

namespace
{
#define EXPECT_ERROR_CODE(statement, expected) \
    try {                                      \
        statement;                             \
        FAIL() << "Expected fastbdf::Error";   \
    }                                          \
    catch (const Error& error) {               \
        EXPECT_EQ(error.code(), expected);     \
    }

std::string field(std::string value, unsigned width)
{
    value.resize(width, ' ');
    return value;
}

void fixture(const fs::path& path, bool discontinuous = true, bool extreme = false)
{
    std::string h = "0       ";
    h += field("P M 01-JAN-2000 N", 80) + field("Startdate 01-JAN-2024 X X X", 80) + "01.01.24" + "00.00.00";
    h +=
        field("1024", 8) + field(discontinuous ? "EDF+D" : "EDF+C", 44) + field("2", 8) + field("1", 8) + field("3", 4);
    const std::tuple<std::string, std::string, std::string, unsigned> fields[] = {
        {"A", "B", "EDF Annotations", 16}, // label
        {"", "", "", 80}, // transducer
        {"uV", "C", "", 8}, // unit
        {extreme ? "-1e308" : "-1", "-1", "-1", 8}, // physical minimum
        {extreme ? "1e308" : "1", "1", "1", 8}, // physical maximum
        {"-10", "-10", "-32768", 8}, // digital minimum
        {"10", "10", "32767", 8}, // digital maximum
        {"", "", "", 80}, // prefilter
        {"2", "1", "32", 8}, // samples per record
        {"", "", "", 32}, // reserved
    };
    for (const auto& [channel_a, channel_b, annotation, width] : fields)
        h += field(channel_a, width) + field(channel_b, width) + field(annotation, width);

    std::ofstream out(path, std::ios::binary);
    out << h;

    for (int r = 0; r < 2; ++r) {
        for (int value : (extreme ? std::array<int, 3>{r ? 10 : -10, 0, 0} : std::array<int, 3>{-10, 10, 0})) {
            out.put(static_cast<char>(value));
            out.put(static_cast<char>(static_cast<unsigned>(value) >> 8));
        }

        auto onset = r ? (discontinuous ? "+2.125" : "+1.125") : "+0.125";
        std::string tal = onset;
        tal += '\x14';
        tal += '\x14';
        tal += '\0';
        if (!r) {
            tal += "+0.625";
            tal += '\x15';
            tal += "0.25";
            tal += '\x14';
            tal += "\xc3\xa9";
            tal += '\x14';
            tal += '\0';
        }
        tal.resize(64, '\0');
        out.write(tal.data(), tal.size());
    }
}

void patch(const fs::path& path, std::uint64_t at, std::string_view value)
{
    std::fstream f(path, std::ios::binary | std::ios::in | std::ios::out);
    f.seekp(static_cast<std::streamoff>(at));
    f.write(value.data(), static_cast<std::streamsize>(value.size()));
}

class ReaderTest : public ::testing::Test
{
protected:
    fastbdf_dev::TempDirectory temp;
    const fs::path path = temp.path() / "recording.edf";
};

TEST_F(ReaderTest, AnonymizeKeepsDiscontinuousTimingAndEvents)
{
    fixture(path);
    anonymize_in_place(path);
    const Reader reader(path);
    const auto& header = reader.header();
    EXPECT_EQ(header.patient, "X X X X");
    EXPECT_EQ(header.recording, "Startdate 01-JAN-2000 X X X");
    EXPECT_TRUE(header.patient_name.empty());
    EXPECT_TRUE(header.birthdate.empty());
    EXPECT_EQ(header.start, std::chrono::sys_days(std::chrono::year{2000} / 1 / 1) + 125ms);
    EXPECT_TRUE(reader.discontinuous());
    EXPECT_EQ(reader.record_start(1), 2s);
    ASSERT_EQ(reader.annotations().size(), 1);
    EXPECT_EQ(reader.annotations()[0].text, "\xc3\xa9");
}

TEST_F(ReaderTest, SelectResolvesOnlyUniqueLabelsAndPreservesOrder)
{
    fixture(path);
    {
        Reader reader(path);
        EXPECT_EQ(reader.select("B"), 1u);
        EXPECT_EQ(reader.select({"B"}), (std::vector<std::size_t>{1}));
        const std::array<std::string_view, 3> labels{"B", "A", "B"};
        EXPECT_EQ(reader.select(labels), (std::vector<std::size_t>{1, 0, 1}));
        EXPECT_TRUE(reader.select({}).empty());
        EXPECT_THROW(reader.select({"A", "missing"}), Error);
        EXPECT_THROW(reader.select("EDF Annotations"), Error);
    }
    // Duplicate the label of the first waveform in the second signal header.
    patch(path, 256 + 16, "A");
    Reader reader(path);
    EXPECT_THROW(reader.select("A"), Error);
    EXPECT_THROW(reader.select({"A", "A"}), Error);
    EXPECT_EQ(reader.sample_count(1), 2u);
}

TEST_F(ReaderTest, ReadsDiscontinuousMetadataAndWindows)
{
    fixture(path);
    Reader r(path);
    auto ids = r.select({"A", "B"});
    EXPECT_TRUE(r.discontinuous()) << "discontinuous metadata";
    EXPECT_EQ(r.record_onsets().size(), 2) << "discontinuous metadata";
    EXPECT_EQ(r.header().birthdate, "2000-01-01") << "structured metadata";
    EXPECT_EQ(r.header().subsecond(), 125ms) << "structured metadata";

    std::vector<std::vector<std::int32_t>> rows;
    r.read_digital(ids, {500ms, 2500ms}, rows);
    EXPECT_EQ(rows, (std::vector<std::vector<std::int32_t>>{{10, -10}, {0}})) << "discontinuous window";
    r.read_digital(r.select({"A", "A", "B", "B", "A"}), {500ms, 2500ms}, rows);
    EXPECT_EQ(rows, (std::vector<std::vector<std::int32_t>>{{10, -10}, {10, -10}, {0}, {0}, {10, -10}}));
    const auto after_gap = r.sample_time(ids[0], 2);
    EXPECT_EQ(after_gap.whole_nanoseconds, 2s) << "sample time includes the discontinuity";
    EXPECT_EQ(after_gap.numerator, 0) << "sample time includes the discontinuity";
    EXPECT_EQ(r.sample_index_at_or_after(ids[0], 1500ms), 2) << "sample time includes the discontinuity";
    r.read_digital(ids, {1s, 2s}, rows);
    EXPECT_EQ(rows, std::vector<std::vector<std::int32_t>>(2)) << "gap window";
}

TEST_F(ReaderTest, WholeReadsPreserveNativeLengthsAcrossGapsAndChannelOrder)
{
    fixture(path);
    const Reader reader(path);
    std::vector<std::vector<std::int16_t>> codes;
    reader.read_digital(codes);
    EXPECT_EQ(codes, (std::vector<std::vector<std::int16_t>>{{-10, 10, -10, 10}, {0, 0}}));

    std::vector<std::vector<double>> rows;
    const auto ids = reader.select({"B", "A", "B"});
    std::vector<std::vector<double>> expected;
    reader.read_physical(ids, {0s, 3s}, expected);
    reader.read_physical(ids, rows);
    ASSERT_EQ(rows, expected);
    ASSERT_EQ(rows.size(), 3u);
    EXPECT_EQ(rows[1], (std::vector<double>{-1, 1, -1, 1}));
    EXPECT_EQ(rows.front(), rows.back());
    reader.read_physical(std::span<const std::size_t>{}, rows);
    EXPECT_TRUE(rows.empty());

    std::vector<float> a;
    reader.read_physical(0, a);
    EXPECT_EQ(a, (std::vector<float>{-1, 1, -1, 1}));
    std::int32_t b[2]{42, 42};
    reader.read_digital(1, b);
    EXPECT_EQ(b[1], 0);
    std::array<float, 2> short_row{42, 42};
    EXPECT_THROW(reader.read_physical(0, short_row), Error);
    EXPECT_EQ(short_row.front(), 42);
    std::array<std::span<float>, 2> views{a, short_row};
    reader.read_physical(views);
    for (const auto value : short_row)
        EXPECT_NEAR(value, 0.0f, std::numeric_limits<float>::epsilon());
    std::array<float, 8> storage{};
    auto matrix = MatrixView<float>::row_major(storage, 2, 4);
    EXPECT_THROW(reader.read_physical(matrix), Error);
    reader.read_physical(reader.select({"A", "A"}), matrix);
    EXPECT_EQ(storage.back(), 1);
}

TEST_F(ReaderTest, NativeSampleRangesClipPerChannelAcrossGaps)
{
    fixture(path);
    const Reader reader(path);
    const SampleRange range{1, 3};
    EXPECT_EQ(reader.sample_count(0, range), 2u);
    EXPECT_EQ(reader.sample_count(1, range), 1u);
    std::vector<std::vector<std::int16_t>> rows;
    reader.read_digital(range, rows);
    EXPECT_EQ(rows, (std::vector<std::vector<std::int16_t>>{{10, -10}, {0}}));
    reader.read_digital(reader.select({"B", "A", "B"}), SampleRange{1}, rows);
    EXPECT_EQ(rows, (std::vector<std::vector<std::int16_t>>{{0}, {10, -10, 10}, {0}}));
    reader.read_digital(SampleRange{2, (std::numeric_limits<std::uint64_t>::max)()}, rows);
    EXPECT_EQ(rows, (std::vector<std::vector<std::int16_t>>{{-10, 10}, {}}));

    std::vector<float> samples;
    reader.read_physical(0, range, samples);
    EXPECT_EQ(samples, (std::vector<float>{1, -1}));
    reader.read_physical(0, SampleRange{4}, samples);
    EXPECT_TRUE(samples.empty());
    std::array<double, 4> data{};
    auto matrix = MatrixView<double>::column_major(data, 2, 2);
    reader.read_physical(reader.select({"A", "A"}), range, matrix);
    EXPECT_EQ(data, (std::array<double, 4>{1, 1, -1, -1}));
    std::array<std::int32_t, 2> codes{};
    reader.read_digital(0, range, codes);
    EXPECT_EQ(codes, (std::array<std::int32_t, 2>{10, -10}));
    std::array<std::span<std::int32_t>, 2> views{std::span(codes).first(1), std::span(codes).last(1)};
    reader.read_digital(SampleRange{0, 1}, views);
    EXPECT_EQ(codes, (std::array<std::int32_t, 2>{-10, 0}));
}

TEST_F(ReaderTest, InvalidSampleRangesLeaveAllOutputsUnchanged)
{
    fixture(path);
    const Reader reader(path);
    std::vector<std::vector<float>> rows{{42}};
    EXPECT_THROW(reader.read_physical(SampleRange{3}, rows), Error);
    EXPECT_THROW(reader.read_physical(std::span<const std::size_t>{}, SampleRange{2, 1}, rows), Error);
    EXPECT_EQ(rows, (std::vector<std::vector<float>>{{42}}));
    std::array<std::int16_t, 2> out{42, 43};
    EXPECT_THROW(reader.read_digital(0, SampleRange{3}, out), Error);
    EXPECT_THROW(reader.read_digital(0, SampleRange{2, 1}, out), Error);
    EXPECT_THROW(reader.sample_count(0, SampleRange{5}), Error);
    EXPECT_THROW(reader.sample_count(0, SampleRange{3, 2}), Error);
    EXPECT_EQ(out, (std::array<std::int16_t, 2>{42, 43}));
}

TEST_F(ReaderTest, SingleChannelWindowMatchesNativeRowsAcrossGapsAndEof)
{
    fixture(path);
    Reader reader(path);
    const auto channels = reader.select({"A", "B"});
    const TimeRange window{500ms, 2500ms};
    std::vector<std::vector<std::int32_t>> rows;
    reader.read_digital(channels, window, rows);
    std::int32_t codes[2]{};
    EXPECT_EQ(reader.sample_count(0, window), 2u);
    reader.read_digital(0, window, codes);
    EXPECT_EQ(std::vector<std::int32_t>(codes, codes + 2), rows.front());
    std::array<float, 2> values{};
    reader.read_physical(0, window, std::span(values));
    EXPECT_EQ(values, (std::array<float, 2>{1, -1}));

    std::vector<double> out;
    reader.read_physical(0, {0s, 5s}, out);
    EXPECT_EQ(out, (std::vector<double>{-1, 1, -1, 1}));
    const auto capacity = out.capacity();
    reader.read_physical(0, {2500ms, 4s}, out);
    EXPECT_EQ(out, (std::vector<double>{1}));
    for (auto empty : {TimeRange{1s, 2s}, TimeRange{2s, 2s}, TimeRange{4s, 5s}}) {
        EXPECT_EQ(reader.sample_count(0, empty), 0u);
        reader.read_physical(0, empty, out);
        EXPECT_TRUE(out.empty());
        reader.read_physical(0, empty, std::span<double>{});
    }
    EXPECT_EQ(out.capacity(), capacity);
}

TEST_F(ReaderTest, InvalidSingleChannelWindowLeavesOutputUnchanged)
{
    fixture(path);
    Reader reader(path);
    std::vector<float> out{42, 42};
    EXPECT_THROW(reader.read_physical(0, {0s, 500ms}, std::span(out)), Error);
    EXPECT_THROW(reader.read_physical(0, {0s, 3s}, std::span(out)), Error);
    EXPECT_THROW(reader.read_physical(2, {0s, 0s}, out), Error);
    EXPECT_THROW(reader.sample_count(2, {0s, 0s}), Error);
    for (auto invalid : {TimeRange{-1ns, 0s}, TimeRange{2s, 1s}}) {
        EXPECT_THROW(reader.sample_count(0, invalid), Error);
        EXPECT_THROW(reader.read_physical(0, invalid, out), Error);
        std::vector<std::vector<float>> rows;
        EXPECT_THROW(reader.read_physical({}, invalid, rows), Error);
    }
    EXPECT_EQ(out, (std::vector<float>{42, 42}));
}

TEST_F(ReaderTest, ReadsNativeEdfCodesAcrossRecordsAndAtEof)
{
    for (auto format : {Format::edf, Format::edf_plus}) {
        RecordingInfo info{.format = format};
        info.add_signal({.label = "A", .sample_rate_hz = 9});
        auto writer = Writer::create(path, info);
        const std::array<std::int16_t, 9> codes{-32768, -100, -1, 0, 1, 7, 8, 9, 32767};
        writer.write_digital_record(codes);
        writer.write_digital_record(codes);
        writer.close();
        for (auto access : {FileAccess::positional, FileAccess::mapped}) {
            Reader reader(path, {.annotations = AnnotationMode::none, .access = access});
            std::vector<std::int16_t> out;
            reader.read_digital(0, {0s, 2s}, out);
            ASSERT_EQ(out.size(), 18u);
            EXPECT_TRUE(std::ranges::equal(std::span(out).first(9), codes));
            EXPECT_TRUE(std::ranges::equal(std::span(out).last(9), codes));
            std::array<std::int16_t, 9> row{};
            reader.read_digital(0, {1s, 2s}, std::span(row));
            EXPECT_EQ(row, codes);

            std::int16_t tail[]{42, 42, 42};
            EXPECT_EQ(reader.read_digital_at(0, 16, tail), 2u);
            EXPECT_EQ(tail[0], 9);
            EXPECT_EQ(tail[1], 32767);
            EXPECT_EQ(tail[2], 42);
            auto cursor = reader.cursor(0);
            cursor.seek(8);
            EXPECT_EQ(cursor.read_digital(tail), 3u);
            EXPECT_EQ(cursor.tell(), 11u);
            EXPECT_EQ(tail[1], -32768);

            const std::array<std::size_t, 2> channels{0, 0};
            std::array<std::int16_t, 36> matrix{};
            using View = MatrixView<std::int16_t>;
            reader.read_digital(channels, {0s, 2s}, View::row_major(matrix, 2, 18));
            EXPECT_TRUE(std::ranges::equal(std::span(matrix).first(18), out));
            EXPECT_TRUE(std::ranges::equal(std::span(matrix).last(18), out));
            reader.read_digital(channels, {0s, 2s}, View::column_major(matrix, 2, 18));
            for (std::size_t i = 0; i < matrix.size(); ++i)
                EXPECT_EQ(matrix[i], out[i / 2]);
        }
    }
}

TEST_F(ReaderTest, ReadsMixedRateEdfCodesIntoInt16Rows)
{
    fixture(path);
    Reader reader(path);
    const std::array<std::size_t, 2> channels{1, 0};
    const TimeRange window{500ms, 2500ms};
    std::vector<std::vector<std::int16_t>> rows;
    reader.read_digital(channels, window, rows);
    EXPECT_EQ(rows, (std::vector<std::vector<std::int16_t>>{{0}, {10, -10}}));
    std::array<std::int16_t, 3> storage{42, 42, 42};
    const std::array<std::span<std::int16_t>, 2> spans{std::span(storage).first(1), std::span(storage).last(2)};
    reader.read_digital(channels, window, spans);
    EXPECT_EQ(storage, (std::array<std::int16_t, 3>{0, 10, -10}));
}

TEST_F(ReaderTest, RejectsInt16ForBdfBeforeResizingOrAdvancing)
{
    for (auto format : {Format::bdf, Format::bdf_plus}) {
        RecordingInfo info{.format = format};
        info.add_signal({.label = "A", .digital_range = DigitalRange{-10, 10}, .sample_rate_hz = 2});
        auto writer = Writer::create(path, info);
        writer.write_digital_record(std::array<std::int32_t, 2>{1, 2});
        writer.close();
        Reader reader(path);
        std::vector<std::int16_t> out{42, 43, 44};
        const auto original = out;
        EXPECT_ERROR_CODE(reader.read_digital(0, {0s, 1s}, out), Errc::invalid_argument);
        EXPECT_ERROR_CODE(reader.read_digital(0, {0s, 1s}, std::span(out).first(2)), Errc::invalid_argument);
        EXPECT_ERROR_CODE(reader.read_digital(0, {0s, 0s}, out), Errc::invalid_argument);
        EXPECT_ERROR_CODE((void)reader.read_digital_at(0, 2, out), Errc::invalid_argument);
        auto cursor = reader.cursor(0);
        EXPECT_ERROR_CODE((void)cursor.read_digital(out), Errc::invalid_argument);
        EXPECT_EQ(cursor.tell(), 0u);
        const std::array<std::size_t, 1> channels{0};
        std::vector<std::vector<std::int16_t>> rows{original, original};
        const auto before = rows;
        EXPECT_ERROR_CODE(reader.read_digital(channels, {0s, 1s}, rows), Errc::invalid_argument);
        EXPECT_ERROR_CODE(reader.read_digital(channels, {0s, 0s}, rows), Errc::invalid_argument);
        EXPECT_EQ(rows, before);
        std::span<std::int16_t> spans[]{std::span(out).first(2)};
        EXPECT_ERROR_CODE(reader.read_digital(channels, {0s, 1s}, spans), Errc::invalid_argument);
        auto matrix = MatrixView<std::int16_t>::row_major(out, 1, 2);
        EXPECT_ERROR_CODE(reader.read_digital(channels, {0s, 1s}, matrix), Errc::invalid_argument);
        EXPECT_EQ(out, original);
        std::array<std::int32_t, 2> wide{};
        EXPECT_EQ(cursor.read_digital(wide), 2u);
        EXPECT_EQ(wide, (std::array<std::int32_t, 2>{1, 2}));
    }
}

TEST_F(ReaderTest, CountsFractionalRateSamplesAtExactBoundaries)
{
    RecordingInfo info{.format = Format::edf, .record_duration = 2s};
    info.add_signal({.label = "A", .sample_rate_hz = 2.5});
    auto writer = Writer::create(path, info);
    writer.write_digital_record(std::array<std::int32_t, 5>{10, 11, 12, 13, 14});
    writer.close();
    Reader reader(path);
    EXPECT_EQ(reader.sample_count(0, {0s, 1s}), 3u);
    EXPECT_EQ(reader.sample_count(0, {1s, 2s}), 2u);
    std::array<std::int32_t, 2> out{};
    reader.read_digital(0, {400ms + 1ns, 1200ms + 1ns}, out);
    EXPECT_EQ(out, (std::array<std::int32_t, 2>{12, 13}));
}

TEST_F(ReaderTest, ReadsFloatWindowsAndCursorAcrossGap)
{
    fixture(path);
    Reader reader(path);
    const auto ids = reader.select({"B", "A"});
    const TimeRange range{500ms, 2500ms};
    std::vector<std::vector<double>> reference;
    reader.read_physical(ids, range, reference);
    ASSERT_EQ(reference.size(), 2u);
    ASSERT_EQ(reference[0].size(), 1u);
    // Fusing the midpoint calibration can leave a small residual at zero.
    EXPECT_NEAR(reference[0][0], 0.0, std::numeric_limits<double>::epsilon());
    const std::vector<std::vector<float>> expected{{static_cast<float>(reference[0][0])}, {1, -1}};
    std::vector<std::vector<float>> rows;
    reader.read_physical(ids, range, rows);
    EXPECT_EQ(rows, expected);

    auto cursor = reader.cursor(ids[1]);
    cursor.seek(1);
    std::array<float, 4> out{42, 42, 42, 42};
    EXPECT_EQ(cursor.read_physical(out), 3);
    EXPECT_EQ(out, (std::array<float, 4>{1, -1, 1, 42}));
}

TEST_F(ReaderTest, ReadsLazyUtf8AnnotationConcurrently)
{
    fixture(path);
    Reader r(path);
    std::barrier start(2);
    auto other_onset = std::async(std::launch::async, [&] {
        start.arrive_and_wait();
        return r.annotations().at(0).onset;
    });
    start.arrive_and_wait();
    const auto& a = r.annotations();
    EXPECT_EQ(other_onset.get(), 500ms);
    ASSERT_EQ(a.size(), 1) << "lazy UTF8 annotations";
    EXPECT_EQ(a[0].onset, 500ms) << "lazy UTF8 annotations";
    EXPECT_EQ(a[0].duration, 250ms) << "lazy UTF8 annotations";
    EXPECT_EQ(a[0].text, "\xc3\xa9") << "lazy UTF8 annotations";
}

TEST_F(ReaderTest, TreatsBdfAnnotationLabelAsDataInEdfPlus)
{
    fixture(path);
    patch(path, 256, field("BDF Annotations", 16));
    Reader reader(path);
    ASSERT_EQ(reader.signals().size(), 2);
    EXPECT_EQ(reader.signals()[0].label, "BDF Annotations");
    EXPECT_EQ(reader.annotations().size(), 1);
}

TEST_F(ReaderTest, TransfersLazyAndLoadedAnnotationsOnMove)
{
    fixture(path);
    Reader source(path);
    Reader destination(std::move(source));
    EXPECT_TRUE(source.annotations().empty());
    ASSERT_EQ(destination.annotations().size(), 1);
    EXPECT_EQ(destination.annotations().front().onset, 500ms);

    source = std::move(destination);
    EXPECT_TRUE(destination.annotations().empty());
    ASSERT_EQ(source.annotations().size(), 1);
    EXPECT_EQ(source.annotations().front().text, "\xc3\xa9");
}

TEST_F(ReaderTest, MovesMappedViewAndReleasesItOnDestruction)
{
    fixture(path);
    {
        Reader source(path, {.access = FileAccess::mapped});
        Reader destination(std::move(source));
        EXPECT_EQ(destination.sample_time(0, 2).whole_nanoseconds, 2s);
        source = std::move(destination);
        ASSERT_EQ(source.annotations().size(), 1u);
        std::vector<std::vector<std::int32_t>> rows;
        source.read_digital(TimeRange{500ms, 2500ms}, rows);
        EXPECT_EQ(rows, (std::vector<std::vector<std::int32_t>>{{10, -10}, {0}}));
        std::array<std::int32_t, 4> codes{};
        EXPECT_EQ(source.read_digital_at(0, 0, codes), codes.size());
        EXPECT_EQ(codes, (std::array<std::int32_t, 4>{-10, 10, -10, 10}));
    }
    fs::resize_file(path, 0);
    EXPECT_ERROR_CODE((Reader{path, {.access = FileAccess::mapped}}), Errc::invalid_file);
}

TEST_F(ReaderTest, CheckedFileViewsBorrowOnlyTheRequestedBytes)
{
    fixture(path);
    detail::FileSource mapped(path, FileAccess::mapped);
    detail::FileSource positional(path);
    const auto end = mapped.size();
    std::array<char, 16> buffer{};
    const auto copied = positional.read_view(end - 15, 15, buffer);
    const auto view = mapped.read_view(end - 15, 15, {});
    EXPECT_EQ(copied.data(), buffer.data());
    EXPECT_EQ(mapped.read_view(end - 15, 15, buffer).data(), view.data());
    EXPECT_EQ(view.size(), 15u);
    EXPECT_TRUE(std::ranges::equal(view, copied));
    EXPECT_TRUE(mapped.read_view(end, 0, {}).empty());
    EXPECT_TRUE(positional.read_view(end, 0, {}).empty());
    EXPECT_ERROR_CODE(mapped.read_view(end - 1, 2, {}), Errc::invalid_file);
    EXPECT_ERROR_CODE(mapped.read_view((std::numeric_limits<std::uint64_t>::max)(), 1, {}), Errc::invalid_file);
    EXPECT_ERROR_CODE(positional.read_view(end - 1, 2, buffer), Errc::invalid_file);
    EXPECT_ERROR_CODE(positional.read_at(end, buffer), Errc::invalid_file);
    EXPECT_ERROR_CODE(positional.read_view(0, 17, buffer), Errc::invalid_state);
}

TEST_F(ReaderTest, MappedAndPositionalReadsMatchThroughUnalignedRecordAndSimdTails)
{
    constexpr std::size_t rate = 513;
    constexpr std::size_t samples = 3 * rate;
    const std::array<std::size_t, 3> ids{2, 1, 2};
    for (auto format : {Format::edf, Format::bdf}) {
        RecordingInfo info{.format = format};
        for (auto label : {"prefix", "A", "B"})
            info.add_signal({.label = label, .sample_rate_hz = rate});
        auto writer = Writer::create(path, info);
        std::array<std::int32_t, 3 * rate> record;
        for (int r = 0; r < 3; ++r) {
            for (std::size_t i = 0; i < record.size(); ++i)
                record[i] = r * 2000 + static_cast<int>(i) - 2500;
            writer.write_digital_record(record);
        }
        writer.close();

        Reader positional(path);
        std::vector<std::vector<std::int32_t>> expected;
        positional.read_digital(ids, {0s, 3s}, expected);
        std::vector<std::vector<std::int32_t>> actual;
        {
            Reader mapped(path, {.annotations = AnnotationMode::none, .access = FileAccess::mapped});
            mapped.read_digital(ids, {0s, 3s}, actual);
            if (format == Format::edf) {
                std::vector<std::vector<std::int16_t>> native;
                mapped.read_digital(ids, {0s, 3s}, native);
                ASSERT_EQ(native.size(), expected.size());
                for (std::size_t i = 0; i < native.size(); ++i)
                    EXPECT_TRUE(std::ranges::equal(native[i], expected[i]));
            }
            for (std::size_t n = 1; n <= 33; ++n) {
                std::array<std::int32_t, 34> tail{};
                tail[n] = 42;
                ASSERT_EQ(mapped.read_digital_at(2, samples - n, tail), n);
                EXPECT_TRUE(std::ranges::equal(std::span(tail).first(n), std::span(expected[0]).last(n)));
                EXPECT_EQ(tail[n], 42);
            }
            std::vector<std::int32_t> single;
            mapped.read_digital(2, {0s, 3s}, single);
            EXPECT_EQ(single, expected[0]);
            mapped.read_digital(2, {2s, 3s}, single);
            EXPECT_TRUE(std::ranges::equal(single, std::span(expected[0]).last(rate)));

            std::vector<float> a(ids.size() * samples), b(a.size());
            positional.read_physical(ids, {0s, 3s}, MatrixView<float>::column_major(a, ids.size(), samples));
            mapped.read_physical(ids, {0s, 3s}, MatrixView<float>::column_major(b, ids.size(), samples));
            EXPECT_EQ(a, b);
        }
        EXPECT_EQ(actual, expected);
    }
}

TEST_F(ReaderTest, DefaultShortReadsYieldToWritersAndTruncation)
{
    fixture(path);
    Reader reader(path);
    std::array<std::int32_t, 1> code{};
    for (int i = 0; i < 4; ++i) {
        ASSERT_EQ(reader.read_digital_at(0, 0, code), 1u);
        ASSERT_EQ(code[0], -10);
    }
    patch(path, 1024, std::string_view("\x07\0", 2));
    ASSERT_EQ(reader.read_digital_at(0, 0, code), 1u);
    EXPECT_EQ(code[0], 7);
    fs::resize_file(path, 1024);
    EXPECT_THROW((void)reader.read_digital_at(0, 0, code), Error);
}

TEST_F(ReaderTest, DefaultShortReadsFollowOpenedFileAfterRename)
{
    fixture(path);
    Reader reader(path);
    const auto renamed = temp.path() / "renamed.edf";
    fs::rename(path, renamed);
    fixture(path);
    patch(path, 1024, std::string_view("\x07\0", 2));
    std::array<std::int32_t, 1> code{};
    for (int i = 0; i < 4; ++i) {
        ASSERT_EQ(reader.read_digital_at(0, 0, code), 1u);
        EXPECT_EQ(code[0], -10);
    }
}

TEST_F(ReaderTest, DefaultShortReadsObserveAnExistingWriter)
{
    fixture(path);
    std::fstream writer(path, std::ios::binary | std::ios::in | std::ios::out);
    ASSERT_TRUE(writer);
    Reader reader(path);
    std::array<std::int32_t, 1> code{};
    for (char value : {1, 2, 3, 4}) {
        writer.seekp(1024);
        writer.put(value).put(0).flush();
        ASSERT_TRUE(writer);
        ASSERT_EQ(reader.read_digital_at(0, 0, code), 1u);
        EXPECT_EQ(code[0], value);
    }
}

TEST_F(ReaderTest, InitializesStartFromFileHeader)
{
    fixture(path);
    patch(path, 176, "13.45.12");
    Reader reader(path);
    const auto expected = std::chrono::sys_days{2024y / 1 / 1} + 13h + 45min + 12s + 125ms;
    EXPECT_EQ(reader.header().start, expected);
}

TEST_F(ReaderTest, ReusesWindowOutputCapacity)
{
    fixture(path);
    Reader r(path);
    const auto ids = r.select({"A", "B"});
    std::vector<std::vector<std::int32_t>> reuse;
    r.read_digital(ids, {0s, 3s}, reuse);
    ASSERT_EQ(reuse.size(), 2);
    auto capacity = reuse[0].capacity();

    r.read_digital(ids, {0s, 500ms}, reuse);
    ASSERT_EQ(reuse.size(), 2);
    EXPECT_EQ(reuse[0], std::vector<std::int32_t>{-10}) << "reused window capacity";
    EXPECT_EQ(reuse[0].capacity(), capacity) << "reused window capacity";
}

TEST_F(ReaderTest, ValidatesAllWindowRowsBeforeWritingSamples)
{
    fixture(path);
    Reader reader(path);
    const auto ids = reader.select({"A", "B"});
    const TimeRange range{0s, 1s};
    std::array<std::int32_t, 2> a{42, 42}, b{42, 42};
    std::array<std::span<std::int32_t>, 2> rows{a, b};
    EXPECT_THROW(reader.read_digital(ids, range, rows), Error);
    EXPECT_EQ(a, (std::array<std::int32_t, 2>{42, 42}));
    EXPECT_EQ(b, (std::array<std::int32_t, 2>{42, 42}));

    rows[1] = std::span(b).first(1);
    reader.read_digital(ids, range, rows);
    EXPECT_EQ(a, (std::array<std::int32_t, 2>{-10, 10}));
    EXPECT_EQ(b, (std::array<std::int32_t, 2>{0, 42}));
}

TEST_F(ReaderTest, RejectsOverlappingDestinationsBeforeAnyRead)
{
    fixture(path, false);
    Reader reader(path);
    const auto channels = reader.select({"A", "A"});
    std::array<std::int32_t, 5> storage{42, 42, 42, 42, 42};
    const auto before = storage;
    const std::span<std::int32_t> rows[]{std::span(storage).first(4), std::span(storage).last(4)};
    EXPECT_THROW(reader.read_digital(channels, {0s, 2s}, rows), Error);
    EXPECT_EQ(storage, before);
    const std::span<float> empty[2]{};
    reader.read_physical(channels, {1s, 1s}, empty);
}

TEST_F(ReaderTest, ChecksMatrixShapeBeforeWritingAndAcceptsEmptyWindows)
{
    fixture(path);
    Reader reader(path);
    const auto ids = reader.select({"A", "B"});
    using View = MatrixView<std::int32_t>;
    std::array<std::int32_t, 4> out{42, 42, 42, 42};
    const auto untouched = out;
    EXPECT_THROW(reader.read_digital(ids, {0s, 1s}, View::row_major(out, 1, 2)), Error);
    EXPECT_THROW(reader.read_digital(reader.select({"A", "A"}), {0s, 1s}, View::row_major(out, 2, 1)), Error);
    // Channel B uses a different grid.
    EXPECT_THROW(reader.read_digital(ids, {0s, 1s}, View::column_major(out, 2, 2)), Error);
    reader.read_digital(reader.select({"A", "A"}), {1s, 2s}, View::row_major({}, 2, 0));
    reader.read_digital({}, {0s, 1s}, View::column_major({}, 0, 3));
    EXPECT_EQ(out, untouched);

    reader.read_digital(std::span(ids).first(1), {0s, 1s},
                        View::strided(out, 1, 2, MatrixStrides{.channel = 0, .sample = 3}));
    EXPECT_EQ(out, (std::array<std::int32_t, 4>{-10, 42, 42, 10}));
}

TEST_F(ReaderTest, WritesOnlyContiguousSamplesOfPaddedMatrixRows)
{
    fixture(path);
    Reader reader(path);
    const auto ids = reader.select({"A", "A"});
    std::array<double, 8> storage;
    storage.fill(42);
    const auto view = MatrixView<double>::strided(std::span(storage).subspan(1), 2, 2, 4, 1);
    reader.read_physical(ids, {0s, 1s}, view);
    EXPECT_EQ(storage, (std::array<double, 8>{42, -1, 1, 42, 42, -1, 1, 42}));
}

TEST(MatrixViewTest, NamedStridesMatchTheConvenienceLayouts)
{
    std::array<double, 8> data{};
    const auto named_rows = MatrixView<double>::strided(data, 2, 2, MatrixStrides{.channel = 2, .sample = 1});
    const auto rows = MatrixView<double>::row_major(data, 2, 2);
    EXPECT_EQ(named_rows.channel_stride(), rows.channel_stride());
    EXPECT_EQ(named_rows.sample_stride(), rows.sample_stride());

    const auto named_columns = MatrixView<double>::strided(data, 2, 2, MatrixStrides{.channel = 1, .sample = 2});
    const auto columns = MatrixView<double>::column_major(data, 2, 2);
    EXPECT_EQ(named_columns.channel_stride(), columns.channel_stride());
    EXPECT_EQ(named_columns.sample_stride(), columns.sample_stride());
}

TEST(MatrixViewTest, RejectsOverlappingAndOutOfBoundsLayouts)
{
    using View = MatrixView<double>;
    std::array<double, 32> data;
    EXPECT_THROW(View::strided(data, 2, 2, MatrixStrides{.channel = 0, .sample = 1}), Error);
    EXPECT_THROW(View::strided(data, 2, 2, MatrixStrides{.channel = 1, .sample = 0}), Error);
    // Two channel steps of 3 collide with three sample steps of 2.
    EXPECT_THROW(View::strided(data, 3, 4, MatrixStrides{.channel = 3, .sample = 2}), Error);
    EXPECT_NO_THROW(View::strided(data, 3, 3, MatrixStrides{.channel = 3, .sample = 2}));
    EXPECT_THROW(View::column_major(data, 3, 11), Error);
    const auto huge = (std::numeric_limits<std::size_t>::max)();
    EXPECT_THROW(View::strided(data, 3, 2, MatrixStrides{.channel = huge, .sample = 1}), Error);
    EXPECT_THROW(View::strided(data, 2, 3, MatrixStrides{.channel = 1, .sample = huge}), Error);
    EXPECT_THROW(View::row_major({}, 1, 1), Error);
}

TEST_F(ReaderTest, SeeksRelativeToCurrentPositionAndEnd)
{
    fixture(path);
    Reader r(path);
    auto cursor = r.cursor(0);
    cursor.seek(-1, std::ios_base::end);
    EXPECT_EQ(cursor.tell(), 3) << "end seek";
    cursor.seek(-2, std::ios_base::cur);
    EXPECT_EQ(cursor.tell(), 1) << "relative seek";
    cursor.rewind();
    EXPECT_EQ(cursor.tell(), 0) << "rewind";

    EXPECT_ERROR_CODE(cursor.seek(std::numeric_limits<std::int64_t>::min(), std::ios_base::cur),
                      Errc::invalid_argument);
    EXPECT_ERROR_CODE(cursor.seek(1, std::ios_base::end), Errc::invalid_argument);
}

TEST_F(ReaderTest, SparseMixedRateWindowsAtNonzeroChannelAndRecordOffsets)
{
    RecordingInfo info{.format = Format::bdf_plus};
    info.record_duration = 1s;
    info.add_signal({.label = "prefix", .sample_rate_hz = 32});
    info.add_signal({.label = "A", .sample_rate_hz = 4});
    info.add_signal({.label = "B", .sample_rate_hz = 2});
    info.add_signal({.label = "C", .sample_rate_hz = 3});
    info.add_signal({.label = "D", .sample_rate_hz = 1});
    info.add_signal({.label = "suffix", .sample_rate_hz = 64});

    // The annotation channel separates B and C, which have consecutive waveform IDs.
    auto writer = Writer::create(path, info, {.annotation_position = AnnotationPosition::middle});
    for (int record = 0; record < 6; ++record) {
        std::array<std::int32_t, 106> samples;
        for (std::size_t i = 0; i < samples.size(); ++i)
            samples[i] = record * 1000 + static_cast<int>(i);
        writer.write_digital_record(samples);
    }
    writer.close();

    Reader reader(path);
    const TimeRange window{1250ms, 4250ms};
    const std::vector<std::int32_t> a{1033, 1034, 1035, 2032, 2033, 2034, 2035, 3032, 3033, 3034, 3035, 4032};
    const std::vector<std::int32_t> b{1037, 2036, 2037, 3036, 3037, 4036};
    std::vector<std::vector<std::int32_t>> rows;
    reader.read_digital(reader.select({"A", "B"}), window, rows);
    EXPECT_EQ(rows, (std::vector{a, b}));
    reader.read_digital(reader.select({"B", "A", "B"}), window, rows);
    EXPECT_EQ(rows, (std::vector{b, a, b}));
    const std::vector<std::int32_t> c{1039, 1040, 2038, 2039, 2040, 3038, 3039, 3040, 4038};
    const std::vector<std::int32_t> d{2041, 3041, 4041};

    const auto ids = reader.select({"D", "B", "A", "C", "B"});
    reader.read_digital(ids, window, rows);
    EXPECT_EQ(rows, (std::vector{d, b, a, c, b}));

    Reader mapped(path, {.annotations = AnnotationMode::none, .access = FileAccess::mapped});
    std::vector<std::vector<std::int32_t>> mapped_rows;
    mapped.read_digital(ids, window, mapped_rows);
    EXPECT_EQ(mapped_rows, rows);
    mapped.read_digital(mapped.select({"A", "B"}), window, mapped_rows);
    EXPECT_EQ(mapped_rows, (std::vector{a, b}));

    // B and C each have one sample, at 500 ms and 333 1/3 ms respectively.
    const auto mixed = reader.select({"B", "C"});
    std::array<double, 2> storage{42, 42};
    const auto matrix = MatrixView<double>::row_major(storage, 2, 1);
    EXPECT_THROW(reader.read_physical(mixed, {250ms, 600ms}, matrix), Error);
    EXPECT_THROW(reader.read_physical(mixed, {1s, 1s}, MatrixView<double>::row_major({}, 2, 0)), Error);
    EXPECT_EQ(storage, (std::array<double, 2>{42, 42}));

    const std::array<std::span<double>, 2> separate{std::span(storage).last(1), std::span(storage).first(1)};
    reader.read_physical(mixed, {250ms, 600ms}, separate);
    EXPECT_NE(storage[0], 42);
    EXPECT_NE(storage[1], 42);

    std::array<double, 12> shared{};
    std::vector<std::span<double>> out;
    for (const auto id : ids)
        out.push_back(std::span(shared).first(reader.sample_count(id, window)));
    EXPECT_THROW(reader.read_physical(ids, window, out), Error);
    EXPECT_EQ(shared, (std::array<double, 12>{}));
}

TEST_F(ReaderTest, ReadsPartialAndFullRecordsOfOneSparseBdfChannel)
{
    RecordingInfo info{.format = Format::bdf};
    info.add_signal({.label = "data", .sample_rate_hz = 1024});
    info.add_signal({.label = "other", .sample_rate_hz = 22000});
    auto writer = Writer::create(path, info);
    std::vector<std::int32_t> record(1024 + 22000);
    for (int r = 0; r < 3; ++r) {
        for (int i = 0; i < 1024; ++i)
            record[i] = r * 1024 + i;
        writer.write_digital_record(record);
    }
    writer.close();

    Reader reader(path);
    Reader mapped(path, {.annotations = AnnotationMode::none, .access = FileAccess::mapped});
    const auto check = [&](std::size_t first, std::size_t count) {
        std::vector<std::int32_t> out(count), mapped_out(count);
        ASSERT_EQ(reader.read_digital_at(0, first, out), count);
        ASSERT_EQ(mapped.read_digital_at(0, first, mapped_out), count);
        EXPECT_EQ(mapped_out, out);
        for (std::size_t i = 0; i < count; ++i)
            ASSERT_EQ(out[i], static_cast<std::int32_t>(first + i));
    };
    check(1008, 64);   // Two small fragments across a large record boundary.
    check(400, 700);   // The first fragment needs the largest buffer.
    check(1008, 700);  // The second fragment needs the largest buffer.
    check(1008, 1300); // A full record lies between two partial records.
}

TEST_F(ReaderTest, ExtremePhysicalInterpolation)
{
    fixture(path, false, true);
    Reader extreme(path);
    std::array<double, 4> physical{};
    ASSERT_EQ(extreme.read_physical_at(0, 0, physical), physical.size());
    EXPECT_EQ(physical, (std::array<double, 4>{-1e308, 0, 1e308, 0}));
}

TEST_F(ReaderTest, RejectsTruncatedFile)
{
    fixture(path);
    fs::resize_file(path, fs::file_size(path) - 1);
    EXPECT_ERROR_CODE(Reader{path}, Errc::invalid_file);
}

TEST_F(ReaderTest, InfersCompleteRecordsFromAnUnfinishedRecording)
{
    fixture(path);
    patch(path, 236, "-1      ");
    EXPECT_EQ(Reader(path).ignored_tail_bytes(), 0);
    fs::resize_file(path, fs::file_size(path) - 1);
    EXPECT_ERROR_CODE(Reader{path}, Errc::invalid_file);
    for (auto access : {FileAccess::positional, FileAccess::mapped}) {
        Reader reader(path, {.access = access, .record_count_policy = RecordCountPolicy::infer});
        EXPECT_EQ(reader.declared_record_count(), -1);
        EXPECT_EQ(reader.ignored_tail_bytes(), 69);
        EXPECT_EQ(reader.record_count(), 1);
        EXPECT_EQ(reader.record_onsets().size(), 1);
        EXPECT_EQ(reader.sample_count(0), 2);
        std::array<std::int32_t, 3> samples{};
        EXPECT_EQ(reader.read_digital_at(0, 0, samples), 2);
        EXPECT_EQ(samples, (std::array<std::int32_t, 3>{-10, 10, 0}));
        ASSERT_EQ(reader.annotations().size(), 1);
        EXPECT_EQ(reader.annotations().front().onset, 500ms);
    }

    fs::resize_file(path, 1025); // Complete header and one byte of the first record.
    Reader empty(path, {.annotations = AnnotationMode::all, .record_count_policy = RecordCountPolicy::infer});
    EXPECT_EQ(empty.record_count(), 0);
    EXPECT_EQ(empty.ignored_tail_bytes(), 1);
    EXPECT_EQ(empty.sample_count(0), 0);
    EXPECT_TRUE(empty.annotations().empty());
}

TEST_F(ReaderTest, RefreshesFlushedRecordsAndFirstPlusStart)
{
    for (auto format : {Format::edf, Format::bdf, Format::edf_plus, Format::bdf_plus}) {
        const bool plus = format == Format::edf_plus || format == Format::bdf_plus;
        const auto start = std::chrono::sys_days(std::chrono::year{2024} / 1 / 1) + 375ms;
        RecordingInfo info{.format = format, .start = start, .record_duration = 100ms};
        info.add_signal({.label = "EEG", .sample_rate_hz = 250});
        info.add_signal({.label = "Status", .sample_rate_hz = 250});
        info.add_signal({.label = "Temp", .sample_rate_hz = 50});
        auto writer = Writer::create(path, info);
        writer.flush();
        Reader reader(path);
        Reader no_annotations(path, {.annotations = AnnotationMode::none});
        auto cursor = reader.cursor(0);
        EXPECT_EQ(reader.record_count(), 0);
        EXPECT_EQ(reader.header().start, std::chrono::floor<std::chrono::seconds>(start));
        EXPECT_EQ(reader.refresh(), 0);

        std::vector<std::vector<std::int32_t>> rows{std::vector<std::int32_t>(25, 11), std::vector<std::int32_t>(25, 0),
                                                    std::vector<std::int32_t>(5, 21)};
        const bool bdf = format == Format::bdf || format == Format::bdf_plus;
        rows[1][24] = bdf ? -8388544 : 64;
        writer.write_digital(rows);
        writer.flush();
        std::array<std::int32_t, 25> output{};
        EXPECT_EQ(cursor.read_digital(output), 0);
        EXPECT_EQ(reader.refresh(), 1);
        EXPECT_EQ(no_annotations.refresh(), 1);
        EXPECT_EQ(reader.record_count(), 1);
        EXPECT_EQ(reader.sample_count(2), 5);
        EXPECT_EQ(reader.header().start, Reader(path).header().start);
        EXPECT_EQ(reader.header().start, plus ? start : std::chrono::floor<std::chrono::seconds>(start));
        EXPECT_EQ(no_annotations.header().start, reader.header().start);
        ASSERT_EQ(cursor.read_digital(output), output.size());
        EXPECT_TRUE(std::ranges::equal(output, rows[0]));
        std::vector<std::vector<std::int32_t>> actual;
        reader.read_digital(actual);
        EXPECT_EQ(actual, rows);

        // A second record has distinct waveform samples; the held trigger crosses the boundary.
        std::ranges::fill(rows[0], 12);
        rows[1][0] = rows[1][24];
        rows[1][24] = 0;
        writer.write_digital(rows);
        writer.flush();
        EXPECT_EQ(reader.refresh(), 1);
        EXPECT_EQ(reader.refresh(), 0);
        EXPECT_EQ(reader.record_count(), 2);
        EXPECT_EQ(reader.header().start, plus ? start : std::chrono::floor<std::chrono::seconds>(start));
        ASSERT_EQ(cursor.read_digital(output), output.size());
        EXPECT_TRUE(std::ranges::equal(output, rows[0]));
        reader.read_digital(reader.select({"EEG", "Status"}), SampleRange{25, 50}, actual);
        EXPECT_EQ(actual[0], rows[0]);
        EXPECT_EQ(actual[1], rows[1]);
        // Mixed-rate time range includes the same record for every channel.
        reader.read_digital(reader.select({"EEG", "Status", "Temp"}), TimeRange{100ms, 200ms}, actual);
        EXPECT_EQ(actual, rows);
        writer.close();
        EXPECT_EQ(reader.refresh(), 0);
        EXPECT_EQ(reader.declared_record_count(), -1);
        EXPECT_EQ(Reader(path).declared_record_count(), 2);
    }
}

TEST_F(ReaderTest, RefreshIgnoresIncompleteRecordAndKeepsAnnotationScope)
{
    fixture(path, false);
    std::ifstream in(path, std::ios::binary);
    const std::string source{std::istreambuf_iterator<char>(in), {}};
    in.close();
    patch(path, 236, "-1      ");
    fs::resize_file(path, 1024 + 70);
    Reader cached(path), lazy(path);
    ASSERT_EQ(cached.annotations().size(), 1);
    auto append = [&](std::string_view bytes) {
        std::ofstream out(path, std::ios::binary | std::ios::app);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        ASSERT_TRUE(out);
    };
    // The full EEG channel of the second record is present; the rest is not.
    append(std::string_view(source).substr(1024 + 70, 4));
    EXPECT_EQ(cached.refresh(), 0);
    EXPECT_EQ(cached.ignored_tail_bytes(), 4);
    EXPECT_EQ(cached.record_count(), 1);
    EXPECT_EQ(cached.sample_count(0), 2);
    EXPECT_EQ(cached.sample_count(1), 1);
    std::array<std::int32_t, 2> output{99, 99};
    EXPECT_EQ(cached.read_digital_at(0, 2, output), 0);
    EXPECT_EQ(output, (std::array<std::int32_t, 2>{99, 99}));
    EXPECT_ERROR_CODE(Reader{path}, Errc::invalid_file);
    Reader inferred(path, {.record_count_policy = RecordCountPolicy::infer});
    EXPECT_EQ(inferred.record_count(), 1);
    append(std::string_view(source).substr(1024 + 74));
    // Make the second record distinct, with a new software annotation.
    patch(path, 1024 + 70, std::string_view("\x07\0", 2));
    patch(path, 1024 + 70 + 6 + 9, std::string_view("+1.375\x14new\x14\0", 12));
    EXPECT_EQ(cached.refresh(), 1);
    EXPECT_EQ(lazy.refresh(), 1);
    EXPECT_EQ(inferred.refresh(), 1);
    EXPECT_EQ(cached.ignored_tail_bytes(), 0);
    EXPECT_EQ(cached.record_count(), 2);
    EXPECT_EQ(cached.sample_count(1), 2);
    ASSERT_EQ(cached.read_digital_at(0, 2, output), 2);
    EXPECT_EQ(output, (std::array<std::int32_t, 2>{7, 10}));
    EXPECT_EQ(cached.annotations().size(), 1);
    EXPECT_EQ(lazy.annotations().size(), 1);
    EXPECT_EQ(Reader(path).annotations().size(), 2);
}

TEST_F(ReaderTest, RefreshRejectsMalformedFirstTimekeepingWithoutAdvancing)
{
    fixture(path, false);
    std::ifstream in(path, std::ios::binary);
    const std::string source{std::istreambuf_iterator<char>(in), {}};
    in.close();
    patch(path, 236, "-1      ");
    fs::resize_file(path, 1024);
    Reader reader(path);
    const auto start = reader.header().start;
    {
        std::ofstream out(path, std::ios::binary | std::ios::app);
        out.write(source.data() + 1024, 70);
    }
    patch(path, 1024 + 6, "x");
    EXPECT_ERROR_CODE(reader.refresh(), Errc::invalid_file);
    EXPECT_EQ(reader.record_count(), 0);
    EXPECT_EQ(reader.header().start, start);
    patch(path, 1024 + 6, "+");
    EXPECT_EQ(reader.refresh(), 1);
    EXPECT_EQ(reader.header().start, start + 125ms);
    EXPECT_EQ(reader.refresh(), 0);
    EXPECT_EQ(reader.header().start, start + 125ms);
}

TEST_F(ReaderTest, RefreshRejectsUnsupportedAccessAndTruncation)
{
    fixture(path);
    {
        Reader discontinuous(path);
        EXPECT_ERROR_CODE(discontinuous.refresh(), Errc::invalid_state);
    }
    fixture(path, false);
    {
        Reader mapped(path, {.access = FileAccess::mapped});
        EXPECT_ERROR_CODE(mapped.refresh(), Errc::invalid_state);
    }
    Reader reader(path);
    fs::resize_file(path, 1024 + 70);
    EXPECT_ERROR_CODE(reader.refresh(), Errc::invalid_file);
    EXPECT_EQ(reader.record_count(), 2);
}

TEST_F(ReaderTest, RefreshFollowsOpenedFileAfterRename)
{
    fixture(path, false);
    std::ifstream in(path, std::ios::binary);
    const std::string source{std::istreambuf_iterator<char>(in), {}};
    in.close();
    patch(path, 236, "-1      ");
    fs::resize_file(path, 1024 + 70);
    Reader reader(path);
    const auto renamed = temp.path() / "renamed.edf";
    fs::rename(path, renamed);
    fixture(path, false);
    EXPECT_EQ(reader.refresh(), 0);
    {
        std::ofstream out(renamed, std::ios::binary | std::ios::app);
        out.write(source.data() + 1024 + 70, 70);
    }
    EXPECT_EQ(reader.refresh(), 1);
    EXPECT_EQ(reader.record_count(), 2);
}

TEST_F(ReaderTest, InferredCountsStillValidateHeadersAndCompleteRecords)
{
    fixture(path);
    auto open = [&] {
        return Reader(path, {.annotations = AnnotationMode::all, .record_count_policy = RecordCountPolicy::infer});
    };
    patch(path, 236, "-2      ");
    EXPECT_ERROR_CODE(open(), Errc::invalid_file);
    patch(path, 236, "invalid ");
    EXPECT_ERROR_CODE(open(), Errc::invalid_file);
    patch(path, 236, "-1      ");
    fs::resize_file(path, fs::file_size(path) - 1);
    patch(path, 1024 + 6, "x"); // Invalid timekeeping in the complete record.
    EXPECT_ERROR_CODE(open(), Errc::invalid_file);
    fs::resize_file(path, 1023);
    EXPECT_ERROR_CODE(open(), Errc::invalid_file);
}

TEST_F(ReaderTest, DenseWindowsKeepRowOrderAndCheckRecordEnd)
{
    RecordingInfo info{.format = Format::edf};
    for (const auto* label : {"prefix", "A", "B", "suffix"})
        info.add_signal({.label = label, .sample_rate_hz = 4});
    auto writer = Writer::create(path, info);
    const std::array<std::int32_t, 16> samples{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    writer.write_digital_record(samples);
    writer.write_digital_record(samples);
    writer.close();

    Reader reader(path);
    const auto ids = reader.select({"B", "A", "B"});
    const TimeRange range{1250ms, 1750ms};
    std::vector<std::vector<std::int32_t>> rows;
    reader.read_digital(ids, range, rows);
    const std::vector<std::int32_t> a{5, 6}, b{9, 10};
    EXPECT_EQ(rows, (std::vector{b, a, b}));

    const TimeRange across{750ms, 1250ms};
    reader.read_digital(ids, across, rows);
    EXPECT_EQ(rows, (std::vector<std::vector<std::int32_t>>{{11, 8}, {7, 4}, {11, 8}}));

    const auto all = reader.select({"prefix", "A", "B", "suffix"});
    const auto failure = [&](const auto& channels, TimeRange window) {
        try {
            reader.read_digital(channels, window, rows);
        }
        catch (const Error& e) {
            return std::pair{e.code(), std::string(e.what())};
        }
        ADD_FAILURE() << "Expected a truncated record error";
        return std::pair{Errc::invalid_state, std::string{}};
    };
    const auto size = fs::file_size(path);
    // EOF after the selected channels, inside the skipped prefix, and before the record.
    for (const auto missing : {1, 25, 60, 64}) {
        fs::resize_file(path, size - missing);
        EXPECT_EQ(failure(ids, range), failure(all, range));
        EXPECT_EQ(failure(ids, across), failure(all, across));
    }
}

TEST_F(ReaderTest, RejectsInvalidDate)
{
    fixture(path);
    patch(path, 168, "32.01.24");
    EXPECT_ERROR_CODE(Reader{path}, Errc::invalid_file);
}

TEST_F(ReaderTest, RejectsInconsistentPlusStartDate)
{
    fixture(path);
    patch(path, 88, field("Startdate 02-JAN-2024 X X X", 80));
    EXPECT_ERROR_CODE(Reader{path}, Errc::invalid_file);
}

TEST_F(ReaderTest, RoundTripsPlusIdentificationFields)
{
    RecordingInfo info{.format = Format::edf_plus};
    info.patient_code = "Test 42";
    info.patient_name = "Sample Subject";
    info.birthdate = "2000-02-29";
    info.sex = "F";
    info.patient_additional = "group_A  visit 2";
    info.admin_code = "Session 1";
    info.technician = "Test Operator";
    info.equipment = "Device A";
    info.recording_additional = "setup_B  revision 3";
    info.add_signal({.label = "EEG", .sample_rate_hz = 1});
    auto writer = Writer::create(path, info);
    writer.write_digital_record(std::array<std::int16_t, 1>{42});
    writer.close();

    Reader reader(path);
    const auto& header = reader.header();
    EXPECT_EQ(header.patient_code, info.patient_code);
    EXPECT_EQ(header.patient_name, info.patient_name);
    EXPECT_EQ(header.birthdate, info.birthdate);
    EXPECT_EQ(header.sex, info.sex);
    EXPECT_EQ(header.patient_additional, info.patient_additional);
    EXPECT_EQ(header.admin_code, info.admin_code);
    EXPECT_EQ(header.technician, info.technician);
    EXPECT_EQ(header.equipment, info.equipment);
    EXPECT_EQ(header.recording_additional, info.recording_additional);
}

TEST_F(ReaderTest, RequiresDigitsInDateAndTimeComponents)
{
    const std::pair<std::uint64_t, std::string_view> cases[] = {
        {168, "+1.01.24"}, {168, "01. 1.24"}, {168, "01.01.-1"},        {176, "-0.00.00"},
        {176, "00.0 .00"}, {176, "00.00.+1"}, {8, "P M 01-JAN-+123 N"}, {88, "Startdate +1-JAN-2024 X X X"}};
    for (const auto& [offset, value] : cases) {
        SCOPED_TRACE(value);
        fixture(path);
        patch(path, 88, field("Startdate X X X X", 80));
        patch(path, offset, value);
        EXPECT_ERROR_CODE(Reader{path}, Errc::invalid_file);
    }
}

TEST_F(ReaderTest, RejectsMalformedLazyAndEagerAnnotations)
{
    fixture(path, false);
    patch(path, 1024 + 70 + 6, "x");
    Reader lazy(path);
    const ReaderOptions skip_events{.annotations = AnnotationMode::none};
    EXPECT_TRUE(Reader(path, skip_events).annotations().empty());
    EXPECT_ERROR_CODE(lazy.annotations(), Errc::invalid_file);
    EXPECT_ERROR_CODE((Reader{path, {.annotations = AnnotationMode::all}}), Errc::invalid_file);

    patch(path, 1024 + 70 + 6, "+");
    const auto& annotations = lazy.annotations();
    ASSERT_EQ(annotations.size(), 1);
    EXPECT_EQ(annotations.front().onset, 500ms);
}

TEST_F(ReaderTest, PreservesRawAnnotationBytes)
{
    fixture(path);
    patch(path, 1024 + 6 + 9 + 6 + 1 + 4 + 1, std::string_view("\xc0\xaf", 2));
    Reader utf(path);
    EXPECT_EQ(utf.annotations().at(0).text, "\xc0\xaf") << "preserve raw annotation bytes";
}
} // namespace
