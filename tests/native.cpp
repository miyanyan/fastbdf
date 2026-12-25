#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <limits>
#include <list>
#include <span>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include <fastbdf/detail/sample_codec.hpp>
#include <fastbdf/fastbdf.hpp>
#include <fastbdf_dev/temp_directory.hpp>

using namespace std::chrono_literals;
using namespace fastbdf;
namespace fs = std::filesystem;
std::chrono::nanoseconds default_record_duration();

namespace
{
template<class R>
concept CanCreateCursor = requires(R&& reader) { std::forward<R>(reader).cursor(0); };

static_assert(!std::is_default_constructible_v<Reader>);
static_assert(CanCreateCursor<Reader&> && CanCreateCursor<const Reader&>);
static_assert(!CanCreateCursor<Reader> && !CanCreateCursor<const Reader>);
static_assert(std::is_constructible_v<Reader::Cursor, Reader&, std::size_t>);
static_assert(std::is_constructible_v<Reader::Cursor, const Reader&, std::size_t>);
static_assert(!std::is_constructible_v<Reader::Cursor, Reader&&, std::size_t>);
static_assert(!std::is_constructible_v<Reader::Cursor, const Reader&&, std::size_t>);

static_assert(std::is_nothrow_move_constructible_v<Writer>);
static_assert(!std::is_move_assignable_v<Writer>);
static_assert(std::is_same_v<decltype(std::declval<const Writer&>().info()), const RecordingInfo&>);
static_assert(std::is_same_v<decltype(std::declval<const Reader&>().header()), const RecordingInfo&>);
static_assert(std::is_same_v<decltype(std::declval<const Reader&>().signals()), const std::vector<SignalSpec>&>);

template<class R>
concept CanReadDigital = requires(const Reader& reader, Reader::Cursor& cursor, R&& out) {
    reader.read_digital_at(0, 0, std::forward<R>(out));
    cursor.read_digital(std::forward<R>(out));
    reader.read_digital(0, TimeRange{}, std::forward<R>(out));
};
template<class R>
concept CanReadPhysical = requires(const Reader& reader, Reader::Cursor& cursor, R&& out) {
    reader.read_physical_at(0, 0, std::forward<R>(out));
    cursor.read_physical(std::forward<R>(out));
    reader.read_physical(0, TimeRange{}, std::forward<R>(out));
};

static_assert(CanReadDigital<std::array<std::int16_t, 2>&> && CanReadDigital<std::int32_t (&)[2]>);
static_assert(!CanReadDigital<std::vector<float>&> && !CanReadDigital<std::span<double>> &&
              !CanReadDigital<std::array<std::uint16_t, 2>&> && !CanReadDigital<std::span<const std::int32_t>>);
static_assert(CanReadPhysical<std::vector<double>&> && CanReadPhysical<std::span<double, 2>> &&
              CanReadPhysical<std::array<float, 2>&>);
static_assert(!CanReadPhysical<std::span<const double>> && !CanReadPhysical<std::vector<double>> &&
              !CanReadPhysical<std::span<const float>> && !CanReadPhysical<std::vector<std::int32_t>&>);

template<class R>
concept CanReadDigitalRows = requires(const Reader& reader, std::span<const std::size_t> ids, R& rows) {
    reader.read_digital(ids, TimeRange{}, rows);
};
template<class R>
concept CanReadPhysicalRows = requires(const Reader& reader, std::span<const std::size_t> ids, R& rows) {
    reader.read_physical(ids, TimeRange{}, rows);
};

static_assert(!CanReadDigitalRows<std::vector<std::vector<float>>> && !CanReadDigitalRows<MatrixView<double>> &&
              !CanReadDigitalRows<std::span<std::span<float>>>);
static_assert(!CanReadPhysicalRows<std::vector<std::vector<std::int16_t>>> &&
              !CanReadPhysicalRows<MatrixView<std::int32_t>> &&
              !CanReadPhysicalRows<std::span<std::span<std::int32_t>>>);

template<class R>
concept CanWriteDigital = requires(Writer& w, const R& samples) {
    w.write_digital_record(samples);
    w.write_digital(samples);
    w.write_digital(0, samples);
};

template<class R>
concept CanWritePhysical = requires(Writer& w, const R& samples) {
    w.write_physical_record(samples);
    w.write_physical(samples);
    w.write_physical(0, samples);
};

static_assert(CanWriteDigital<std::int16_t[2]> && CanWriteDigital<std::array<std::int32_t, 2>>);
static_assert(CanWritePhysical<std::vector<float>> && CanWritePhysical<std::span<const double>>);
static_assert(!CanWriteDigital<std::vector<float>> && !CanWritePhysical<std::array<std::int32_t, 2>>);
static_assert(!CanWriteDigital<std::array<unsigned, 2>> && !CanWriteDigital<std::array<bool, 2>> &&
              !CanWriteDigital<std::vector<std::int64_t>> && !CanWritePhysical<std::list<float>>);

// Independent bytes exercise classic EDF/BDF and samples outside the declared
// digital range.
void classic_fixture(const fs::path& path, bool bdf)
{
    auto field = [](std::string s, unsigned n) {
        s.resize(n, ' ');
        return s;
    };
    std::string h = bdf ? std::string(
                              "\xff"
                              "BIOSEMI",
                              8)
                        : "0       ";
    h += field("patient-42", 80) + field("night", 80) + "31.12.24" + "23.59.58";
    h += field("768", 8) + field("", 44) + field("3", 8) + field("0.5", 8) + field("2", 4);
    const std::tuple<std::string, std::string, unsigned> fields[] = {
        {"EEG", "Temp", 16}, // label
        {"AgCl", "Therm", 80}, // transducer
        {"uV", "C", 8}, // unit
        {"10", "-100", 8}, // physical minimum
        {"-10", "100", 8}, // physical maximum
        {"-10", "-100", 8}, // digital minimum
        {"+10", "+100", 8}, // digital maximum
        {"HP:0.1Hz", "", 80}, // prefilter
        {"3", "1", 8}, // samples per record
        {"", "", 32}, // reserved
    };
    for (const auto& [eeg, temperature, width] : fields)
        h += field(eeg, width) + field(temperature, width);

    std::ofstream f(path, std::ios::binary);
    f << h;

    for (int value : {-100, -10, 0, 20, 1, 9, 100, 21, -3, -2, -1, 22}) {
        auto bits = static_cast<unsigned>(value);
        for (unsigned byte = 0; byte < (bdf ? 3u : 2u); ++byte)
            f.put(static_cast<char>(bits >> (8 * byte)));
    }
}

class ClassicFormats : public ::testing::TestWithParam<bool>
{
protected:
    fastbdf_dev::TempDirectory temp;
    const fs::path path = temp.path() / "classic.dat";

    void SetUp() override { classic_fixture(path, GetParam()); }
};

std::string file_bytes(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}

TEST_P(ClassicFormats, AnonymizesOnlyTheFixedIdentificationFields)
{
    const auto original = file_bytes(path);
    const auto copy = temp.path() / "copy.dat";
    anonymize(path, copy);
    EXPECT_EQ(file_bytes(path), original);

    auto expected = original;
    expected.replace(8, 160, 160, ' ');
    expected.replace(168, 16, "01.01.0000.00.00");
    EXPECT_EQ(file_bytes(copy), expected);
    anonymize_in_place(path);
    EXPECT_EQ(file_bytes(path), expected);
    const Reader reader(path);
    EXPECT_TRUE(reader.header().patient.empty());
    EXPECT_TRUE(reader.header().recording.empty());
    EXPECT_EQ(reader.header().start, std::chrono::sys_days(std::chrono::year{2000} / 1 / 1));
}

TEST_P(ClassicFormats, AnonymizeRejectsExistingOutputsAndIncompleteInputs)
{
    const auto original = file_bytes(path);
    const auto copy = temp.path() / "copy.dat";
    std::ofstream(copy) << "keep";
    EXPECT_THROW(anonymize(path, path), Error);
    EXPECT_THROW(anonymize(path, copy), Error);
    EXPECT_EQ(file_bytes(path), original);
    EXPECT_EQ(file_bytes(copy), "keep");

    fs::remove(copy);
    fs::resize_file(path, original.size() - 1);
    EXPECT_THROW(anonymize(path, copy), Error);
    EXPECT_THROW(anonymize_in_place(path), Error);
    EXPECT_FALSE(fs::exists(copy));
    EXPECT_EQ(file_bytes(path), original.substr(0, original.size() - 1));
}

TEST_P(ClassicFormats, ReadsMetadataAndClippedPhysicalAndDigitalSamples)
{
    Reader file(path);
    EXPECT_EQ(file.record_count(), 3) << "mixed sample rates";
    EXPECT_EQ(file.sample_rate(0), 6) << "mixed sample rates";
    EXPECT_EQ(file.sample_rate(1), 2) << "mixed sample rates";
    EXPECT_EQ(file.header().patient, "patient-42") << "classic metadata";
    EXPECT_EQ(file.signals()[0].transducer, "AgCl") << "classic metadata";

    std::array<std::int32_t, 12> x{};
    EXPECT_EQ(file.read_digital_at(0, 0, x), 9) << "digital clipping and EOF";
    EXPECT_EQ(x[0], -10) << "digital clipping and EOF";
    EXPECT_EQ(x[5], 10) << "digital clipping and EOF";

    std::array<double, 3> phys{};
    EXPECT_EQ(file.read_physical_at(0, 1, phys), 3);
    EXPECT_EQ(phys, (std::array<double, 3>{10, 0, -1}));
}

TEST_P(ClassicFormats, FillsMatrixWindowsInRequestedChannelOrder)
{
    const auto matrix_file = temp.path() / "matrix.dat";
    RecordingInfo info{.format = GetParam() ? Format::bdf : Format::edf};
    constexpr std::size_t samples = 600;
    for (const auto* label : {"A", "B"})
        info.add_signal({.label = label,
                         .physical_range = {-2000, 2000},
                         .digital_range = DigitalRange{-2000, 2000},
                         .sample_rate_hz = samples});
    auto writer = Writer::create(matrix_file, info);
    for (int record = 0; record < 2; ++record) {
        std::array<std::int32_t, 2 * samples> codes;
        for (std::size_t i = 0; i < samples; ++i) {
            codes[i] = record * 1000 + static_cast<int>(i);
            codes[samples + i] = -codes[i];
        }
        writer.write_digital_record(codes);
    }
    writer.close();

    Reader reader(matrix_file);
    const std::array<std::size_t, 3> ids{1, 0, 1};
    const TimeRange range{500ms, 1500ms};
    std::vector<std::vector<std::int32_t>> reference;
    reader.read_digital(ids, range, reference);
    std::vector<std::int32_t> rows(ids.size() * samples);
    std::vector<double> columns(ids.size() * samples);
    std::vector<float> padded(8 * samples, 9000);
    auto expected_padded = padded;
    reader.read_digital(ids, range, MatrixView<std::int32_t>::row_major(rows, ids.size(), samples));
    reader.read_physical(ids, range, MatrixView<double>::column_major(columns, ids.size(), samples));
    reader.read_physical(ids, range,
                         MatrixView<float>::strided(std::span(padded).subspan(1), ids.size(), samples,
                                                    MatrixStrides{.channel = 2, .sample = 8}));
    for (std::size_t c = 0; c < ids.size(); ++c) {
        ASSERT_EQ(reference[c].size(), samples);
        for (std::size_t s = 0; s < samples; ++s) {
            EXPECT_EQ(rows[c * samples + s], reference[c][s]);
            EXPECT_EQ(columns[s * ids.size() + c], reference[c][s]);
            expected_padded[1 + c * 2 + s * 8] = static_cast<float>(reference[c][s]);
        }
    }
    EXPECT_EQ(padded, expected_padded);
}

TEST_P(ClassicFormats, RepresentsFractionalSampleTimesExactly)
{
    Reader file(path);
    const auto t = file.sample_time(0, 4); // 0.5 s + 1/6 s
    EXPECT_EQ(t.whole_nanoseconds, 666'666'666ns) << "exact fractional nanosecond for a sample in the second record";
    EXPECT_EQ(t.numerator * 3, 2 * t.denominator) << "exact fractional nanosecond for a sample in the second record";
    EXPECT_EQ(file.sample_index_at_or_after(0, t.whole_nanoseconds), 4)
        << "lookup on either side of a fractional sample time";
    EXPECT_EQ(file.sample_index_at_or_after(0, t.whole_nanoseconds + 1ns), 5)
        << "lookup on either side of a fractional sample time";
    EXPECT_THROW(file.sample_time(0, file.sample_count(0)), Error);
}

TEST_P(ClassicFormats, ReadsHalfOpenMixedRateWindows)
{
    Reader file(path);
    auto ids = file.select({"Temp", "EEG"});
    std::vector<std::vector<std::int32_t>> data;
    file.read_digital(ids, {250ms, 1s}, data);
    EXPECT_EQ(data, (std::vector<std::vector<std::int32_t>>{{21}, {0, 1, 9, 10}})) << "half-open mixed-rate window";
    file.read_digital(ids, {500ms, 500ms}, data);
    EXPECT_EQ(data, std::vector<std::vector<std::int32_t>>(2)) << "empty window";
}

TEST_P(ClassicFormats, MaintainsIndependentDigitalAndPhysicalCursors)
{
    Reader file(path);
    std::array<std::int32_t, 12> x{};
    auto one = file.cursor(0);
    auto two = file.cursor(0);
    one.seek(8);
    EXPECT_EQ(one.read_digital(x), 1) << "independent cursors";
    EXPECT_EQ(one.tell(), 9) << "independent cursors";
    EXPECT_EQ(two.tell(), 0) << "independent cursors";
    EXPECT_EQ(one.read_digital(x), 0) << "cursor EOF";

    std::array<double, 1> physical_sample{};
    EXPECT_EQ(two.read_physical(physical_sample), 1) << "independent physical cursor";
    EXPECT_EQ(physical_sample[0], 10) << "independent physical cursor";
    EXPECT_EQ(two.tell(), 1) << "independent physical cursor";

    EXPECT_EQ(file.read_physical_at(0, 0, physical_sample), 1);
    EXPECT_EQ(two.tell(), 1);
}

TEST_P(ClassicFormats, RejectsInvalidChannelAndWindow)
{
    Reader file(path);
    std::array<std::int32_t, 12> x{};
    const auto ids = file.select({"Temp", "EEG"});
    EXPECT_THROW(file.select("absent"), Error);
    EXPECT_THROW((void)file.read_digital_at(2, 0, x), Error);
    std::vector<std::vector<std::int32_t>> rows;
    EXPECT_THROW(file.read_digital(ids, {2s, 1s}, rows), Error);
}

TEST_P(ClassicFormats, SupportsConcurrentReads)
{
    Reader file(path);
    std::array<std::int32_t, 12> x{};
    auto background = std::async(std::launch::async, [&] {
        std::array<std::int32_t, 6> out{};
        for (int i = 0; i < 256; i++) {
            SCOPED_TRACE(i);
            EXPECT_EQ(file.read_digital_at(0, 1, out), 6) << "concurrent EEG read";
            EXPECT_EQ(out[5], -3) << "concurrent EEG read";
        }
    });
    for (int i = 0; i < 256; i++) {
        SCOPED_TRACE(i);
        EXPECT_EQ(file.read_digital_at(1, 2, x), 1) << "concurrent Temp read";
        EXPECT_EQ(x[0], 22) << "concurrent Temp read";
    }
    background.get();
}

class NativeTest : public ::testing::Test
{
protected:
    fastbdf_dev::TempDirectory temp;
};

TEST_F(NativeTest, RejectsTruncatedClassicFile)
{
    const auto p = temp.path() / "recording.dat";
    classic_fixture(p, false);
    fs::resize_file(p, fs::file_size(p) - 1);
    EXPECT_THROW({ Reader bad(p); }, Error);
}

TEST_F(NativeTest, ShortReadAcrossRecordsSkipsOtherSignalsAndAnnotations)
{
    const auto path = temp.path() / "boundary.bdf";
    constexpr std::uint32_t samples = 32768;
    RecordingInfo info{.format = Format::bdf_plus};
    info.add_signal({.label = "slow", .sample_rate_hz = 1});
    info.add_signal({.label = "fast",
                     .physical_range = {-100, 100},
                     .digital_range = DigitalRange{-100, 100},
                     .sample_rate_hz = samples});

    auto writer = Writer::create(path, info, {.annotation_position = AnnotationPosition::middle});
    for (const std::int16_t value : {10, 20}) {
        writer.write_digital(std::array<std::int16_t, 1>{-1});
        writer.write_digital(std::vector<std::int16_t>(samples, value));
    }
    writer.close();

    Reader reader(path);
    std::array<std::int32_t, 4> codes{};
    ASSERT_EQ(reader.read_digital_at(1, samples - 1, codes), codes.size());
    EXPECT_EQ(codes, (std::array<std::int32_t, 4>{10, 20, 20, 20}));
    std::array<double, 3> values{};
    ASSERT_EQ(reader.read_physical_at(1, samples - 2, values), values.size());
    EXPECT_EQ(values, (std::array<double, 3>{10, 10, 20}));
}

TEST_F(NativeTest, RejectsInconsistentRecordCount)
{
    const auto p = temp.path() / "recording.dat";
    classic_fixture(p, false);
    {
        std::fstream f(p, std::ios::binary | std::ios::in | std::ios::out);
        f.seekp(236);
        f << "10      ";
    }
    EXPECT_THROW({ Reader bad(p); }, Error);
}

TEST_F(NativeTest, LongRecording)
{
    const auto path = temp.path() / "recording.dat";
    RecordingInfo info;
    info.format = Format::edf;
    info.record_duration = 99999999s;
    info.add_signal({.label = "x", .sample_rate_hz = 1.0 / 99999999});
    const auto last_in_range = (std::chrono::nanoseconds::max)().count() / info.record_duration.count();
    auto writer = Writer::create(path, info);
    for (std::int64_t r = 0; r <= last_in_range + 1; ++r)
        writer.write_digital_record(std::array{static_cast<std::int32_t>(r)});
    writer.close();

    Reader reader(path);
    auto start = reader.record_start(last_in_range);
    EXPECT_EQ(start, info.record_duration * last_in_range) << "last representable start";
    EXPECT_THROW(reader.record_start(last_in_range + 1), Error);
    std::vector<std::vector<std::int32_t>> rows;
    reader.read_digital(std::array<std::size_t, 1>{0}, {start, (std::chrono::nanoseconds::max)()}, rows);
    EXPECT_EQ(rows, std::vector<std::vector<std::int32_t>>{{static_cast<std::int32_t>(last_in_range)}})
        << "window at nanosecond limit";

    std::array<std::int32_t, 1> sample{};
    EXPECT_EQ(reader.read_digital_at(0, last_in_range + 1, sample), 1) << "sample beyond nanosecond limit";
    EXPECT_EQ(sample[0], last_in_range + 1) << "sample beyond nanosecond limit";
    reader.read_digital(rows);
    ASSERT_EQ(rows.size(), 1u);
    ASSERT_EQ(rows.front().size(), reader.sample_count(0));
    EXPECT_EQ(rows.front().back(), last_in_range + 1);
}

TEST_F(NativeTest, RecordingStartPrecision)
{
    const auto before = std::chrono::system_clock::now();
    const RecordingInfo defaults;
    EXPECT_GE(defaults.start, before);
    EXPECT_LE(defaults.start, std::chrono::system_clock::now());

    const auto path = temp.path() / "start.dat";
    const auto midnight = std::chrono::sys_days{2025y / 1 / 1};
    for (const auto format : {Format::edf, Format::bdf, Format::edf_plus, Format::bdf_plus}) {
        SCOPED_TRACE(static_cast<int>(format));
        const bool plus = format == Format::edf_plus || format == Format::bdf_plus;
        RecordingInfo info{.format = format, .start = midnight - 1ns};
        info.add_signal({.label = "x", .sample_rate_hz = 1});
        auto writer = Writer::create(path, info);
        writer.write_digital_record(std::array<std::int32_t, 1>{0});
        if (plus) writer.add_annotation({2ns, std::nullopt, "next day"});
        writer.close();

        Reader reader(path);
        EXPECT_EQ(reader.header().start, plus ? info.start : midnight - 1s);
        EXPECT_EQ(reader.record_start(0), 0ns);
        if (plus) {
            ASSERT_EQ(reader.annotations().size(), 1);
            EXPECT_EQ(reader.annotations()[0].onset, 2ns);
        }
    }
}

TEST_F(NativeTest, AnnotationNanoseconds)
{
    const auto path = temp.path() / "recording.dat";
    using std::chrono::nanoseconds;
    const auto maximum = (nanoseconds::max)();
    const auto minimum = (nanoseconds::min)();
    auto writer = Writer::create(path, RecordingInfo{});
    writer.add_annotation({minimum, maximum, "limits"});
    writer.add_annotation({-1ns, 1ns, "one nanosecond"});
    writer.close();

    Reader reader(path);
    const auto& events = reader.annotations();
    ASSERT_EQ(events.size(), 2) << "signed nanosecond annotation round-trip";
    EXPECT_EQ(events[0].onset, minimum) << "signed nanosecond annotation round-trip";
    EXPECT_EQ(events[0].duration, maximum) << "signed nanosecond annotation round-trip";
    EXPECT_EQ(events[1].onset, -1ns) << "signed nanosecond annotation round-trip";
    EXPECT_EQ(events[1].duration, 1ns) << "signed nanosecond annotation round-trip";
}

TEST_F(NativeTest, SampleOffsetOverflow)
{
    const auto path = temp.path() / "recording.dat";
    RecordingInfo info;
    info.format = Format::edf;
    info.record_duration = 90'000'000s;
    constexpr unsigned samples = 25'005;
    info.add_signal({.label = "x", .sample_rate_hz = samples / 90'000'000.0});

    auto writer = Writer::create(path, info);
    writer.write_digital_record(std::vector<std::int16_t>(samples));
    writer.close();

    Reader reader(path);
    // At 14/15 of this record, elapsed nanoseconds times samples exceeds UINT64_MAX.
    const std::chrono::nanoseconds boundary = 84'000'000s;
    constexpr auto index = samples / 15 * 14;
    const auto t = reader.sample_time(0, index);
    EXPECT_EQ(t.whole_nanoseconds, boundary) << "sample time when index times duration overflows";
    EXPECT_EQ(t.numerator, 0) << "sample time when index times duration overflows";
    EXPECT_EQ(reader.sample_index_at_or_after(0, boundary - 1ns), index)
        << "exact sample boundaries when the intermediate product overflows";
    EXPECT_EQ(reader.sample_index_at_or_after(0, boundary), index)
        << "exact sample boundaries when the intermediate product overflows";
    EXPECT_EQ(reader.sample_index_at_or_after(0, boundary + 1ns), index + 1)
        << "exact sample boundaries when the intermediate product overflows";
    EXPECT_EQ(reader.sample_index_at_or_after(0, info.record_duration - 1ns), samples)
        << "exact sample boundaries when the intermediate product overflows";
}

TEST_F(NativeTest, WriteSamples)
{
    const auto path = temp.path() / "recording.dat";
    RecordingInfo info;
    for (const char* label : {"A", "B"}) {
        info.add_signal({.label = label, .digital_range = DigitalRange{-100, 100}, .sample_rate_hz = 2});
    }

    auto w = Writer::create(path, info);
    const std::int16_t first[] = {-20, 30};
    EXPECT_THROW(w.write_digital(1, first), Error);
    w.write_digital(first);
    w.write_digital(1, std::array<std::int32_t, 2>{-200, 200});
    const std::vector<float> physical{-0.5f, 0.5f};
    w.write_physical(0, physical);
    const double second[] = {0.5, -0.5};
    w.write_physical(std::span{second});
    w.close();

    Reader reader(path);
    std::vector<std::vector<std::int32_t>> rows;
    reader.read_digital(reader.select({"A", "B"}), {0s, 2s}, rows);
    EXPECT_EQ(rows, (std::vector<std::vector<std::int32_t>>{{-20, 30, -50, 50}, {-100, 100, 50, -50}}))
        << "typed channel writes";
}

TEST_F(NativeTest, SelectsCommonDurationForMixedRates)
{
    const auto path = temp.path() / "rates.edf";
    RecordingInfo info;
    EXPECT_EQ(info.record_duration, auto_record_duration);
    info.add_signal({.label = "EEG", .unit = "uV", .physical_range = {-80, 80}, .sample_rate_hz = 2.5});
    info.add_signal({.label = "Temp", .sample_rate_hz = 1});
    EXPECT_EQ(info.signals[0].samples_per_record, 0);
    auto writer = Writer::create(path, info);
    EXPECT_EQ(writer.info().record_duration, 2s);
    EXPECT_EQ(writer.info().signals[0].samples_per_record, 5);
    EXPECT_EQ(writer.info().signals[1].samples_per_record, 2);
    EXPECT_EQ(info.record_duration, auto_record_duration);
    EXPECT_EQ(info.signals[0].samples_per_record, 0);
    writer.write_digital_record(std::array<std::int16_t, 7>{1, 2, 3, 4, 5, 6, 7});
    writer.close();

    Reader reader(path);
    EXPECT_EQ(reader.header().record_duration, 2s);
    EXPECT_EQ(reader.signals()[0].sample_rate_hz, 2.5);
    EXPECT_EQ(reader.sample_rate(0), 2.5);
    EXPECT_EQ(reader.sample_rate(1), 1);
    EXPECT_EQ(reader.signals()[0].samples_per_record, 5);
    EXPECT_EQ(reader.signals()[0].unit, "uV");
    EXPECT_EQ(reader.signals()[0].physical_range.max, 80);
    EXPECT_EQ(reader.sample_count(1), 2);
}

TEST_F(NativeTest, ReusingRecordingInfoRecalculatesCountsFromRatesAndDuration)
{
    RecordingInfo info;
    info.add_signal({.label = "EEG", .sample_rate_hz = 2.5});
    const auto source = temp.path() / "original.edf";
    auto writer = Writer::create(source, info);
    writer.write_digital_record(std::array<std::int16_t, 5>{});
    writer.close();

    RecordingInfo copy = Reader(source).header();
    ASSERT_EQ(copy.signals[0].samples_per_record, 5);
    copy.record_duration = 1s;
    const auto target = temp.path() / "copy.edf";
    EXPECT_THROW(Writer::create(target, copy), Error);
    EXPECT_FALSE(fs::exists(target));

    copy.signals[0].sample_rate_hz = 4;
    copy.add_signal({.label = "Temp", .sample_rate_hz = 1});
    auto second = Writer::create(target, copy);
    EXPECT_EQ(second.info().signals[0].samples_per_record, 4);
    EXPECT_EQ(second.info().signals[1].samples_per_record, 1);
    EXPECT_EQ(copy.signals[0].samples_per_record, 5);
    EXPECT_EQ(copy.signals[1].samples_per_record, 0);
    second.write_digital_record(std::array<std::int16_t, 5>{});
    second.close();

    const Reader reader(target);
    EXPECT_EQ(reader.sample_rate(0), 4);
    EXPECT_EQ(reader.signals()[0].samples_per_record, 4);
    EXPECT_EQ(reader.header().record_duration, 1s);
}

TEST_F(NativeTest, ResolvesRatesAtCreationAndHonorsExplicitDurations)
{
    const auto path = temp.path() / "fixed.edf";
    RecordingInfo info;
    info.add_signal({.label = "slow", .sample_rate_hz = 0.07});
    auto writer = Writer::create(path, info);
    EXPECT_EQ(writer.info().record_duration, 100s);
    EXPECT_EQ(writer.info().signals[0].samples_per_record, 7);
    writer.write_digital_record(std::array<std::int16_t, 7>{});
    writer.close();

    info.record_duration = 1s;
    EXPECT_THROW(Writer::create(path, info), Error);
    EXPECT_EQ(Reader(path).header().record_duration, 100s);
    info.record_duration = 200s;
    auto fixed = Writer::create(path, info);
    EXPECT_EQ(fixed.info().record_duration, 200s);
    EXPECT_EQ(fixed.info().signals[0].samples_per_record, 14);
    fixed.write_digital_record(std::array<std::int16_t, 14>{});
    fixed.close();
}

TEST_F(NativeTest, AutomaticDurationKeepsOneSecondAboveSixtyKiB)
{
    for (const auto format : {Format::edf, Format::edf_plus}) {
        const auto path = temp.path() / "blocks.edf";
        RecordingInfo info;
        info.format = format;
        info.signals.assign(64, SignalSpec{.label = "EEG", .sample_rate_hz = 1000});
        auto writer = Writer::create(path, info);
        EXPECT_EQ(writer.info().record_duration, 1s);
        EXPECT_EQ(writer.info().signals[0].samples_per_record, 1000);
        writer.write_digital_record(std::vector<std::int16_t>(64 * 1000));
        writer.close();
        EXPECT_EQ(Reader(path).sample_rate(0), 1000);
    }
}

TEST_F(NativeTest, CombinesReducedRateDenominatorsInWholeSeconds)
{
    RecordingInfo info;
    info.add_signal({.label = "A", .sample_rate_hz = 1.0 / 3});
    info.add_signal({.label = "B", .sample_rate_hz = 2.5});
    auto mixed = Writer::create(temp.path() / "fractional.edf", info);
    EXPECT_EQ(mixed.info().record_duration, 6s);
    EXPECT_EQ(mixed.info().signals[0].samples_per_record, 2);
    EXPECT_EQ(mixed.info().signals[1].samples_per_record, 15);
    mixed.write_digital_record(std::array<std::int16_t, 17>{});
    mixed.close();

    info.signals[0].sample_rate_hz = 0.04;
    auto slow = Writer::create(temp.path() / "slow.edf", info);
    EXPECT_EQ(slow.info().record_duration, 50s);
    EXPECT_EQ(slow.info().signals[0].samples_per_record, 2);
    EXPECT_EQ(slow.info().signals[1].samples_per_record, 125);
    slow.write_digital_record(std::array<std::int16_t, 127>{});
    slow.close();

    info.signals[0].sample_rate_hz = 30000;
    auto large = Writer::create(temp.path() / "large.edf", info);
    EXPECT_EQ(large.info().record_duration, 2s);
    EXPECT_EQ(large.info().signals[0].samples_per_record, 60000);
    EXPECT_EQ(large.info().signals[1].samples_per_record, 5);
    large.write_digital_record(std::vector<std::int16_t>(60005));
    large.close();

    info.record_duration = 800ms;
    auto subsecond = Writer::create(temp.path() / "subsecond.edf", info);
    EXPECT_EQ(subsecond.info().record_duration, 800ms);
    EXPECT_EQ(subsecond.info().signals[0].samples_per_record, 24000);
    EXPECT_EQ(subsecond.info().signals[1].samples_per_record, 2);
    subsecond.write_digital_record(std::vector<std::int16_t>(24002));
    subsecond.close();
}

TEST_F(NativeTest, RoundTripsLargeRecordsAndReadsShortAndFullWindows)
{
    constexpr std::size_t rate = 2'621'441;
    for (auto format : {Format::edf_plus, Format::bdf_plus}) {
        const auto path = temp.path() / "large-record.dat";
        RecordingInfo info;
        info.format = format;
        info.add_signal({.label = "A", .sample_rate_hz = rate});
        info.add_signal({.label = "B", .sample_rate_hz = rate});
        auto writer = Writer::create(path, info, {.annotation_position = AnnotationPosition::middle});
        EXPECT_EQ(writer.info().record_duration, 1s);
        std::vector<std::int16_t> data(2 * rate);
        data[0] = 17;
        data[rate] = -23;
        data.back() = 42;
        writer.write_digital_record(data);
        writer.write_digital_record(data);
        writer.add_annotation({1s, {}, "mark"});
        writer.close();

        const Reader reader(path);
        EXPECT_EQ(reader.annotations().at(0).text, "mark");
        std::array<std::int32_t, 2> edge{};
        ASSERT_EQ(reader.read_digital_at(1, rate - 1, edge), 2);
        EXPECT_EQ(edge[0], 42);
        EXPECT_EQ(edge[1], -23);
        std::vector<std::vector<std::int32_t>> rows;
        reader.read_digital(reader.select({"A", "B"}), {1s, 1s + 1ns}, rows);
        EXPECT_EQ(rows, (std::vector<std::vector<std::int32_t>>{{17}, {-23}}));

        reader.read_digital(reader.select({"A", "B"}), {0s, 2s}, rows);
        for (std::size_t channel = 0; channel < 2; ++channel) {
            const auto expected = std::span(data).subspan(channel * rate, rate);
            ASSERT_EQ(rows[channel].size(), 2 * rate);
            EXPECT_TRUE(std::ranges::equal(std::span(rows[channel]).first(rate), expected));
            EXPECT_TRUE(std::ranges::equal(std::span(rows[channel]).last(rate), expected));
        }
    }
}

TEST_F(NativeTest, WholeSecondDurationMustFitTheHeader)
{
    const auto path = temp.path() / "long.edf";
    RecordingInfo info;
    info.add_signal({.label = "A", .sample_rate_hz = 1.0 / 99999999});
    auto writer = Writer::create(path, info);
    EXPECT_EQ(writer.info().record_duration, 99999999s);
    EXPECT_EQ(writer.info().signals[0].samples_per_record, 1);
    writer.write_digital_record(std::array<std::int16_t, 1>{});
    writer.close();

    info.add_signal({.label = "B", .sample_rate_hz = 1.0 / 99999998});
    EXPECT_THROW(Writer::create(path, info), Error);
    EXPECT_EQ(Reader(path).header().record_duration, 99999999s);
}

TEST_F(NativeTest, AutomaticDurationBoundsFractionsByTheFastestSampleCount)
{
    const auto path = temp.path() / "bounded.edf";
    RecordingInfo info;
    info.add_signal({.label = "A", .sample_rate_hz = 512.0001000000009});
    auto writer = Writer::create(path, info);
    EXPECT_EQ(writer.info().record_duration, 10000s);
    EXPECT_EQ(writer.info().signals[0].sample_rate_hz, 512.0001);
    EXPECT_EQ(writer.info().signals[0].samples_per_record, 5'120'001);
    writer.write_digital_record(std::vector<std::int16_t>(5'120'001));
    writer.close();
    EXPECT_DOUBLE_EQ(Reader(path).sample_rate(0), 512.0001);

    // Even the first channel's denominator must leave room for the faster channel.
    info.signals[0].sample_rate_hz = 0.0001000000009;
    info.add_signal({.label = "B", .sample_rate_hz = 512});
    auto mixed = Writer::create(path, info);
    EXPECT_EQ(mixed.info().record_duration, 10000s);
    EXPECT_EQ(mixed.info().signals[0].samples_per_record, 1);
    EXPECT_EQ(mixed.info().signals[1].samples_per_record, 5'120'000);
    mixed.write_digital_record(std::vector<std::int16_t>(5'120'001));
    mixed.close();
}

TEST_F(NativeTest, AutomaticDurationAcceptsPositiveApproximationsAtTheDurationLimit)
{
    const auto path = temp.path() / "minimum-rate.edf";
    constexpr double minimum = 1.0 / 99'999'999;
    for (const auto hz : {minimum - 5e-13, 1.0 / 100'000'000}) {
        RecordingInfo info;
        info.add_signal({.label = "A", .sample_rate_hz = hz});
        auto writer = Writer::create(path, info);
        EXPECT_EQ(writer.info().record_duration, 99'999'999s);
        EXPECT_EQ(writer.info().signals[0].sample_rate_hz, minimum);
        EXPECT_EQ(writer.info().signals[0].samples_per_record, 1);
        writer.write_digital_record(std::array<std::int16_t, 1>{});
        writer.close();
        info.record_duration = 99'999'999s;
        EXPECT_THROW(Writer::create(path, info), Error);
        EXPECT_DOUBLE_EQ(Reader(path).sample_rate(0), minimum);
    }
}

TEST_F(NativeTest, AutomaticDurationNormalizesNoisyFractionalRates)
{
    RecordingInfo info;
    info.add_signal({.label = "A", .sample_rate_hz = 2.5000000000002});
    info.add_signal({.label = "B", .sample_rate_hz = 0.25});
    const auto path = temp.path() / "rounded.edf";
    auto writer = Writer::create(path, info);
    EXPECT_EQ(writer.info().record_duration, 4s);
    EXPECT_EQ(writer.info().signals[0].sample_rate_hz, 2.5);
    EXPECT_EQ(writer.info().signals[0].samples_per_record, 10);
    writer.write_digital_record(std::array<std::int16_t, 11>{});
    writer.close();
    info.record_duration = 4s;
    EXPECT_THROW(Writer::create(path, info), Error);
    EXPECT_EQ(Reader(path).sample_rate(0), 2.5);
}

TEST_F(NativeTest, AutomaticDurationNormalizesRatesNearPositiveIntegers)
{
    const auto path = temp.path() / "near-integer.edf";
    RecordingInfo info;
    constexpr double noisy = 200.0000000000002;
    info.add_signal({.label = "A", .sample_rate_hz = noisy});
    info.add_signal({.label = "B", .sample_rate_hz = 200 - 9e-13});
    auto writer = Writer::create(path, info);
    EXPECT_EQ(writer.info().record_duration, 1s);
    for (const auto& signal : writer.info().signals) {
        EXPECT_EQ(signal.sample_rate_hz, 200);
        EXPECT_EQ(signal.samples_per_record, 200);
    }
    EXPECT_EQ(info.signals[0].sample_rate_hz, noisy);
    writer.write_digital_record(std::array<std::int16_t, 400>{});
    writer.close();

    info.record_duration = 1s;
    EXPECT_THROW(Writer::create(path, info), Error);
    info.record_duration = auto_record_duration;
    info.signals[0].sample_rate_hz = 200 + 2e-12;
    EXPECT_THROW(Writer::create(path, info), Error);
    info.signals[0].sample_rate_hz = 1e-14;
    EXPECT_THROW(Writer::create(path, info), Error);
    const Reader reader(path);
    EXPECT_EQ(reader.sample_rate(0), 200);
    EXPECT_EQ(reader.sample_rate(1), 200);
}

TEST_F(NativeTest, ChannelCountIncludesAnnotationsAndUsesAllFourDigits)
{
    const auto path = temp.path() / "many.edf";
    RecordingInfo info;
    info.signals.assign(9999 - 65, SignalSpec{.label = "EEG", .sample_rate_hz = 1});
    WriterOptions options{.annotation_signals = 65};
    auto writer = Writer::create(path, info, options);
    std::vector<std::int16_t> data(info.signals.size());
    data.back() = 123;
    writer.write_digital_record(data);
    writer.close();

    ++options.annotation_signals;
    EXPECT_THROW(Writer::create(path, info, options), Error);
    options.annotation_signals = (std::numeric_limits<std::size_t>::max)();
    EXPECT_THROW(Writer::create(path, info, options), Error);
    const Reader reader(path);
    ASSERT_EQ(reader.signals().size(), data.size());
    std::array<std::int32_t, 1> last{};
    ASSERT_EQ(reader.read_digital_at(data.size() - 1, 0, last), 1);
    EXPECT_EQ(last[0], 123);
}

TEST_F(NativeTest, PerChannelSampleCountUsesEightDigitsIncludingAnnotations)
{
    const auto path = temp.path() / "fields.edf";
    RecordingInfo info;
    info.add_signal({.label = "EEG", .sample_rate_hz = 100'000'000});
    EXPECT_THROW(Writer::create(path, info), Error);
    info.record_duration = 1s;
    EXPECT_THROW(Writer::create(path, info), Error);
    info.signals[0].sample_rate_hz = 99'999'999;
    EXPECT_THROW(Writer::create(path, info, {.annotation_bytes_per_signal = 200'000'000}), Error);
    EXPECT_FALSE(fs::exists(path));
    auto writer = Writer::create(path, info, {.annotation_bytes_per_signal = 199'999'998});
    EXPECT_EQ(writer.info().signals[0].samples_per_record, 99'999'999);
}

TEST_F(NativeTest, RejectsInvalidAndUnrepresentableRatesBeforeOpeningTheFile)
{
    const auto path = temp.path() / "invalid.edf";
    RecordingInfo info;
    EXPECT_THROW(info.add_signal({.label = "missing Hz", .samples_per_record = 10}), Error);
    for (const double hz : {0., -1., std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()})
        EXPECT_THROW(info.add_signal({.label = "invalid", .sample_rate_hz = hz}), Error);
    EXPECT_TRUE(info.signals.empty());
    for (const auto hz : {0., 1e-80, 1e80, 1.0 / 99'999'999 - 2e-12, 2.5 + 2e-12}) {
        info.signals = {{.label = "invalid", .sample_rate_hz = hz}};
        EXPECT_THROW(Writer::create(path, info), Error);
    }
    info.signals = {{.label = "valid", .sample_rate_hz = 1}};
    for (const auto duration : {0s, -1s}) {
        info.record_duration = duration;
        EXPECT_THROW(Writer::create(path, info), Error);
    }
    EXPECT_FALSE(fs::exists(path));
}

TEST_F(NativeTest, ResolvesDigitalRangesFromFinalFormat)
{
    RecordingInfo info;
    info.add_signal({.label = "full", .sample_rate_hz = 1});
    info.add_signal({.label = "limited", .digital_range = DigitalRange{-100, 100}, .sample_rate_hz = 1});
    const float endpoints[] = {1.0f, -1.0f};

    for (const auto format : {Format::edf, Format::bdf, Format::edf_plus, Format::bdf_plus}) {
        info.format = format;
        const bool bdf = format == Format::bdf || format == Format::bdf_plus;
        const auto path = temp.path() / "range.dat";
        auto writer = Writer::create(path, info);
        writer.write_physical_record(endpoints);
        writer.close();

        Reader reader(path);
        const auto& full = reader.signals()[0].digital_range.value();
        const auto& limited = reader.signals()[1].digital_range.value();
        EXPECT_EQ(full.min, bdf ? -8388608 : -32768);
        EXPECT_EQ(full.max, bdf ? 8388607 : 32767);
        EXPECT_EQ(limited.min, -100);
        EXPECT_EQ(limited.max, 100);
        std::vector<std::vector<std::int32_t>> rows;
        reader.read_digital(reader.select({"full", "limited"}), {0s, 1s}, rows);
        EXPECT_EQ(rows, (std::vector<std::vector<std::int32_t>>{{full.max}, {limited.min}}));
    }
}

TEST_F(NativeTest, RejectsDigitalRangeOutsideFinalFormat)
{
    RecordingInfo info{.format = Format::bdf};
    info.add_signal({.label = "wide", .digital_range = DigitalRange{-8388608, 8388607}, .sample_rate_hz = 1});
    info.format = Format::edf;
    EXPECT_THROW(Writer::create(temp.path() / "range.edf", info), Error);
}

TEST_F(NativeTest, PreservesTruncationAtNonBinaryGainBoundary)
{
    const auto path = temp.path() / "boundary.edf";
    RecordingInfo info{.format = Format::edf};
    info.add_signal({.label = "EEG", .physical_range = {-250, 250}, .sample_rate_hz = 3});

    auto writer = Writer::create(path, info);
    // At this input, division yields code 1 but multiplying by the reciprocal yields 0.
    constexpr double boundary = 1.5 * (500.0 / 65535.0);
    writer.write_physical_record(std::array{std::nextafter(boundary, 0.0), boundary, std::nextafter(boundary, 1.0)});
    writer.close();

    Reader reader(path);
    std::array<std::int32_t, 3> digital{};
    ASSERT_EQ(reader.read_digital_at(0, 0, digital), digital.size());
    EXPECT_EQ(digital, (std::array<std::int32_t, 3>{0, 1, 1}));
}

TEST_F(NativeTest, PreservesMidpointWhenCalibrationGainUnderflows)
{
    const auto path = temp.path() / "calibration.edf";
    for (double bound : {1e-320, -1e-320, 1e-319, -1e-319}) {
        SCOPED_TRACE(bound);
        RecordingInfo info{.format = Format::edf};
        info.add_signal({.label = "tiny",
                         .physical_range = {-bound, bound},
                         .digital_range = DigitalRange{-32766, 32766},
                         .sample_rate_hz = 2});

        auto writer = Writer::create(path, info);
        writer.write_physical_record(std::array{0.0, bound / 2});
        writer.write_digital_record(std::array<std::int32_t, 2>{0, 16383});
        writer.close();

        Reader reader(path);
        std::array<std::int32_t, 2> digital{};
        ASSERT_EQ(reader.read_digital_at(0, 0, digital), 2);
        EXPECT_EQ(digital, (std::array<std::int32_t, 2>{0, 16383}));
        std::array<double, 2> physical{};
        ASSERT_EQ(reader.read_physical_at(0, 2, physical), 2);
        EXPECT_EQ(physical[0], 0.0);
        EXPECT_NEAR(physical[1], bound / 2, std::numeric_limits<double>::denorm_min());
    }
}

TEST(NativeLinkage, HeaderOnlyCrossTranslationUnit)
{
    EXPECT_EQ(default_record_duration(), fastbdf::auto_record_duration);
}

TEST_F(NativeTest, WritesCompleteDigitalChannelsAndEvents)
{
    const auto path = temp.path() / "pair.BDF";
    const auto start = std::chrono::sys_days{std::chrono::year{2024} / 1 / 1} + 125ms;
    const std::vector<std::vector<std::int32_t>> codes{{-8388608, 0, 8388607}, {12, 34, 56}};
    const WriteMetadata metadata{
        .labels = {"A", "B"}, .unit = "uV", .annotations = {{250ms, 125ms, "start"}}, .start = start};
    fastbdf::write(path, codes, 3, metadata);

    const Reader reader(path);
    EXPECT_EQ(reader.header().format, Format::bdf_plus);
    EXPECT_EQ(reader.header().start, start);
    EXPECT_EQ(reader.header().record_duration, 1s);
    EXPECT_EQ(reader.record_count(), 1);
    EXPECT_EQ(reader.sample_rate(0), 3);
    EXPECT_EQ(reader.signals().at(1).unit, "uV");
    std::array<double, 3> values{};
    ASSERT_EQ(reader.read_physical_at(reader.select("A"), 0, values), 3);
    EXPECT_EQ(values, (std::array<double, 3>{-8388608, 0, 8388607}));
    std::vector<std::int32_t> result(3);
    ASSERT_EQ(reader.read_digital_at(reader.select("B"), 0, result), 3);
    EXPECT_EQ(result, codes[1]);
    ASSERT_EQ(reader.annotations().size(), 1);
    EXPECT_EQ(reader.annotations()[0].onset, 250ms);
    EXPECT_EQ(reader.annotations()[0].duration, 125ms);
    EXPECT_EQ(reader.annotations()[0].text, "start");
}

TEST_F(NativeTest, WritesSingleChannelAndCalibratesRowsIndependently)
{
    const auto path = temp.path() / "data.edf";
    const double samples[]{-0.123456789, 0, 1.25};
    fastbdf::write(path, samples, 3, {.format = Format::bdf});
    {
        const Reader reader(path);
        EXPECT_EQ(reader.header().format, Format::bdf);
        EXPECT_EQ(reader.header().record_duration, 1s);
        EXPECT_EQ(reader.sample_count(0), 3);
    }

    const std::array<double, 3> constant{3.5, 3.5, 3.5};
    const std::span<const double> channels[]{samples, constant};
    fastbdf::write(path, channels, 3);
    const Reader reader(path);
    EXPECT_EQ(reader.header().format, Format::edf_plus);
    const auto range = reader.signals().at(0).physical_range;
    EXPECT_LE(range.min, samples[0]);
    EXPECT_GE(range.max, samples[2]);
    std::array<double, 3> out{};
    ASSERT_EQ(reader.read_physical_at(reader.select("Ch1"), 0, out), 3);
    for (std::size_t i = 0; i < out.size(); ++i)
        EXPECT_NEAR(out[i], samples[i], (range.max - range.min) / 65535);
    ASSERT_EQ(reader.read_physical_at(reader.select("Ch2"), 0, out), 3);
    EXPECT_EQ(out, constant);
}

TEST_F(NativeTest, InvalidCompleteRecordingPreservesDestination)
{
    const auto path = temp.path() / "existing.edf";
    const std::array<std::int16_t, 2> codes{1, 2};
    fastbdf::write(path, codes, 2);
    const std::vector<std::vector<float>> unequal{{1, 2}, {3}};
    EXPECT_THROW(fastbdf::write(path, unequal, 2), Error);
    EXPECT_THROW(fastbdf::write(path, codes, 4), Error);
    EXPECT_THROW(fastbdf::write(path, codes, 2, {.annotations = {{0s, {}, std::string(120, 'x')}}}), Error);
    auto invalid_path = path;
    invalid_path += std::string{"\0.edf", 5};
    EXPECT_THROW(fastbdf::write(invalid_path, codes, 2), Error);
    EXPECT_THROW(fastbdf::write(path, std::vector<float>{}, 2), Error);
    EXPECT_THROW(fastbdf::write(path, std::vector<std::int32_t>{32768}, 1), Error);
    EXPECT_THROW(fastbdf::write(path, codes, 2, {.labels = {"A", "B"}}), Error);
    EXPECT_THROW(fastbdf::write(path, codes, 2, {.annotations = {{0s, -1ns, "negative"}}}), Error);
    EXPECT_THROW(fastbdf::write(path, codes, 2, {.annotations = {{0s, {}, "bad\x14"}}}), Error);
    EXPECT_THROW(fastbdf::write(path, codes, 2, {.annotations = {{0s, {}, "event"}}, .format = Format::edf}), Error);
    const Reader reader(path);
    std::array<std::int32_t, 2> out{};
    ASSERT_EQ(reader.read_digital_at(0, 0, out), 2);
    EXPECT_EQ(out, (std::array<std::int32_t, 2>{1, 2}));
}

TEST_F(NativeTest, CompleteRecordingUsesWriterDefaults)
{
    const auto path = temp.path() / "defaults.edf";
    const auto start = std::chrono::sys_days{std::chrono::year{2024} / 1 / 1};
    const std::array<std::int16_t, 10> samples{};
    const std::string text(110, 'x'); // A 115-byte event and 5 bytes of timekeeping fill one record.
    fastbdf::write(path, samples, 2.5, {.annotations = {{0s, {}, text}, {2s, {}, text}}, .start = start});
    const Reader reader(path);
    EXPECT_EQ(reader.header().record_duration, 2s);
    EXPECT_EQ(reader.record_count(), 2);
    EXPECT_EQ(reader.annotations().size(), 2);
    EXPECT_EQ(fs::file_size(path), 768 + sizeof(samples) + 2 * WriterOptions{}.annotation_bytes_per_signal);
}

TEST(SampleCodec, DecodesUnpaddedRowsAcrossBlockBoundaries)
{
    for (unsigned width : {2u, 3u}) {
        const auto limits = width == 2 ? detail::edf_spec.digital_range : detail::bdf_spec.digital_range;
        const std::array<std::int32_t, 19> codes{limits.min,
                                                 limits.max,
                                                 -1,
                                                 0,
                                                 limits.min / 7,
                                                 1,
                                                 0x1234,
                                                 -0x1234,
                                                 limits.min + 1,
                                                 limits.max / 3,
                                                 -2,
                                                 256,
                                                 -256,
                                                 0x81,
                                                 -0x81,
                                                 42,
                                                 -42,
                                                 755,
                                                 -955};
        for (const auto digital : {limits, DigitalRange{-768, 845}}) {
            const SignalSpec spec{.physical_range = {42.0 - 2 * digital.min, 42.0 - 2 * digital.max},
                                  .digital_range = digital};
            for (std::size_t n = 0; n <= codes.size(); ++n) {
                std::vector<unsigned char> bytes(1 + width * n);
                for (std::size_t i = 0; i < n; ++i) {
                    const auto raw = static_cast<std::uint32_t>(codes[i]);
                    for (unsigned j = 0; j < width; ++j)
                        bytes[1 + width * i + j] = static_cast<unsigned char>(raw >> (8 * j));
                }
                std::vector<std::int32_t> out(n);
                std::vector<double> physical(n);
                std::vector<float> single(n);
                const auto* input = n == 0 ? nullptr : bytes.data() + 1;
                detail::decode(width, input, std::span(out), spec);
                detail::decode(width, input, std::span(physical), spec);
                detail::decode(width, input, std::span(single), spec);
                if (width == 2) {
                    std::vector<std::int16_t> narrow(n);
                    detail::decode(width, input, std::span(narrow), spec);
                    EXPECT_TRUE(std::ranges::equal(narrow, out));
                }
                for (std::size_t i = 0; i < n; ++i) {
                    const auto clipped = std::clamp(codes[i], digital.min, digital.max);
                    EXPECT_EQ(out[i], clipped);
                    EXPECT_EQ(physical[i], 42.0 - 2 * clipped);
                    EXPECT_EQ(single[i], static_cast<float>(physical[i]));
                }
            }
        }
    }
}

TEST(SampleCodec, PreservesEndpointsInBlocksAndTail)
{
    for (unsigned width : {2u, 3u}) {
        const auto limits = width == 2 ? detail::edf_spec.digital_range : detail::bdf_spec.digital_range;
        std::vector<unsigned char> bytes(10 * width);
        for (unsigned i = 0; i < 10; ++i) {
            const auto raw = static_cast<std::uint32_t>(i % 2 ? limits.max : limits.min);
            for (unsigned j = 0; j < width; ++j)
                bytes[i * width + j] = static_cast<unsigned char>(raw >> (8 * j));
        }
        for (const auto digital : {limits, DigitalRange{-50, 75}}) {
            for (const auto physical :
                 {PhysicalRange{-0.0, 1}, PhysicalRange{-1e20, 1}, PhysicalRange{100, -0.0}, PhysicalRange{-0.1, 0.5},
                  PhysicalRange{-0.1, 0.3}, PhysicalRange{-1e308, 1e308}, PhysicalRange{0, 1e-310}}) {
                const SignalSpec spec{.physical_range = physical, .digital_range = digital};
                std::array<double, 10> values;
                std::array<float, 10> single;
                std::array<std::int32_t, 10> codes;
                detail::decode(width, bytes.data(), std::span<double>(values), spec);
                detail::decode(width, bytes.data(), std::span<float>(single), spec);
                detail::decode(width, bytes.data(), std::span<std::int32_t>(codes), spec);
                for (std::size_t i = 0; i < values.size(); ++i) {
                    const auto expected = i % 2 ? physical.max : physical.min;
                    EXPECT_EQ(values[i], expected);
                    EXPECT_EQ(std::signbit(values[i]), std::signbit(expected));
                    EXPECT_EQ(single[i], static_cast<float>(values[i]));
                    EXPECT_EQ(std::signbit(single[i]), std::signbit(expected));
                    EXPECT_EQ(codes[i], i % 2 ? digital.max : digital.min);
                }
            }
        }
    }
}

TEST(SampleCodec, BdfDigitalBlocksAndTailRespectRangeAndDestinationBounds)
{
    const std::array<std::int32_t, 9> samples{-8388609, -8388608, -103, -1, 0, 7, 1001, 8388607, 8388608};
    for (const auto range : {detail::bdf_spec.digital_range, DigitalRange{-102, 1000}, DigitalRange{8, 450}}) {
        const SignalSpec signal{.digital_range = range};
        for (std::size_t n = 0; n <= samples.size(); ++n) {
            std::vector<char> expected(3 * n + 2, '!');
            auto encoded = expected;
            for (std::size_t i = 0; i < n; ++i) {
                const auto code = static_cast<std::uint32_t>(std::clamp(samples[i], range.min, range.max));
                for (unsigned j = 0; j < 3; ++j)
                    expected[1 + 3 * i + j] = static_cast<char>(code >> (8 * j));
            }
            detail::encode_samples<3>(std::span(samples).first(n), signal, encoded.data() + 1);
            EXPECT_EQ(encoded, expected);
        }
    }
}

TEST(SampleCodec, QuantizedBytesMatchScalarAtCodeBoundaries)
{
    for (unsigned width : {2u, 3u}) {
        const auto full = width == 2 ? detail::edf_spec.digital_range : detail::bdf_spec.digital_range;
        for (const auto digital : {full, DigitalRange{-100, 200}, DigitalRange{11, 249}}) {
            for (const auto physical : {PhysicalRange{-100, 100}, PhysicalRange{100, -100}, PhysicalRange{19, -7}}) {
                const SignalSpec signal{.physical_range = physical, .digital_range = digital};
                const double gain = (physical.max - physical.min) / (digital.max - digital.min);
                const double offset = physical.max / gain - digital.max;
                const auto check = [&]<class T>() {
                    const auto largest = (std::numeric_limits<T>::max)();
                    std::vector<T> samples{-largest, largest, T(physical.min), T(physical.max), -T(0), T(0)};
                    for (const int code : {digital.min + 1, (digital.min + digital.max) / 2, digital.max - 1}) {
                        const T boundary = static_cast<T>((code + offset) * gain);
                        samples.push_back(std::nextafter(boundary, -largest));
                        samples.push_back(boundary);
                        samples.push_back(std::nextafter(boundary, largest));
                    }
                    // Independent scalar reference, with the original endpoint overrides and truncation.
                    std::vector<char> expected(1, '!');
                    for (double x : samples) {
                        auto code = digital.min;
                        if (gain > 0 ? x >= physical.max : x <= physical.max)
                            code = digital.max;
                        else if (gain > 0 ? x > physical.min : x < physical.min)
                            code = static_cast<std::int32_t>(
                                std::clamp(x / gain - offset, double(digital.min), double(digital.max)));
                        for (unsigned j = 0; j < width; ++j)
                            expected.push_back(static_cast<char>(static_cast<std::uint32_t>(code) >> (8 * j)));
                    }
                    expected.push_back('!');
                    std::vector<char> encoded(expected.size(), '!');
                    detail::encode_channel(width, std::span<const T>(samples), signal, encoded.data() + 1);
                    EXPECT_EQ(encoded, expected);
                };
                check.template operator()<float>();
                check.template operator()<double>();
            }
        }
    }
}

TEST_F(NativeTest, RejectsNonAsciiSignalLabel)
{
    RecordingInfo invalid_header;
    invalid_header.add_signal({.label = "Andr\xe9", .sample_rate_hz = 1});
    EXPECT_THROW(Writer::create(temp.path() / "non-ascii.edf", invalid_header), Error);
}

TEST_F(NativeTest, BdfEndpointsAndSanitizedAnnotationRoundTrip)
{
    RecordingInfo info;
    info.add_signal({.label = "Fp1", .physical_range = {-1e20, 1}, .sample_rate_hz = 2});
    info.format = Format::bdf_plus;
    auto path = temp.path() / "endpoints.bdf";
    const std::array<std::int32_t, 2> endpoints{-8388608, 8388607};
    {
        auto writer = Writer::create(path, info);
        writer.write_digital_record(endpoints);
        writer.add_annotation({std::chrono::nanoseconds{},
                               {},
                               "a\x7f"
                               "b"});
        writer.close();
    }
    Reader reader(path);
    std::array<std::int32_t, 2> data{};
    EXPECT_EQ(reader.read_digital_at(0, 0, data), data.size()) << "BDF digital endpoint round-trip";
    EXPECT_EQ(data, endpoints) << "BDF digital endpoint round-trip";

    std::array<double, 2> physical{};
    EXPECT_EQ(reader.read_physical_at(0, 0, physical), physical.size());
    EXPECT_EQ(physical, (std::array<double, 2>{-1e20, 1}));
    EXPECT_EQ(reader.annotations().at(0).text, "a.b") << "DEL annotation round-trip";
}

INSTANTIATE_TEST_SUITE_P(EdfAndBdf, ClassicFormats, ::testing::Bool(),
                         [](const ::testing::TestParamInfo<bool>& info) { return info.param ? "Bdf" : "Edf"; });
}  // namespace
