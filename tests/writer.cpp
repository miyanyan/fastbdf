#include <algorithm>
#include <array>
#include <fstream>
#include <iterator>
#include <limits>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include <fastbdf/writer.hpp>
#include <fastbdf_test/temp_directory.hpp>

using namespace fastbdf;
namespace
{
std::string contents(const std::filesystem::path& p)
{
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}
int sample(const std::string& s, std::size_t p)
{
    const auto n = static_cast<unsigned char>(s.at(p)) | (static_cast<unsigned char>(s.at(p + 1)) << 8);
    return n >= 32768 ? n - 65536 : n;
}
class WriterTest : public ::testing::Test
{
protected:
    fastbdf_test::TempDirectory temp;
    const std::filesystem::path path = temp.path() / "recording.edf";
    RecordingInfo info;
    void SetUp() override
    {
        SignalSpec signal;
        signal.label = "x";
        signal.samples_per_record = 3;
        signal.digital_range = DigitalRange{-100, 100};
        info.signals = {signal, signal};
    }
};
class AnnotationPositions : public WriterTest, public ::testing::WithParamInterface<AnnotationPosition>
{
};
TEST_P(AnnotationPositions, ClipsSamplesAndPreservesLifecycleAndAnnotations)
{
    const auto position = GetParam();
    WriterOptions options;
    options.annotation_position = position;
    auto w = Writer::create(path, info, options);
    std::int32_t digital[] = {-101, 0, 101};
    w.write_samples(digital);
    EXPECT_THROW(w.finish(), Error);
    double bad[] = {0, std::numeric_limits<double>::quiet_NaN(), 1};
    EXPECT_THROW(w.write_samples(bad), Error);
    double physical[] = {-1e300, 0, 1e300};
    w.write_samples(physical);
    w.add_annotation({std::chrono::nanoseconds{1}, {}, "late \xc3\xa9"});
    w.flush();
    w.finish();
    w.finish();
    EXPECT_THROW(w.flush(), Error);
    EXPECT_THROW(w.write_record(digital), Error);
    auto bytes = contents(path);
    EXPECT_EQ(bytes.substr(236, 8), "1       ");
    auto first = position == AnnotationPosition::start ? 1264u : 1024u;
    auto second = position == AnnotationPosition::end ? 1030u : 1270u;
    EXPECT_EQ(sample(bytes, first), -100);
    EXPECT_EQ(sample(bytes, first + 4), 100);
    EXPECT_EQ(sample(bytes, second), -100);
    EXPECT_EQ(sample(bytes, second + 4), 100);
    EXPECT_NE(bytes.find("late \xc3\xa9"), std::string::npos);
}
TEST_F(WriterTest, RejectsNegativeDurationAndEmptyFinish)
{
    auto w = Writer::create(path, info);
    EXPECT_THROW(w.add_annotation({std::chrono::nanoseconds{}, std::chrono::nanoseconds{-1}, "negative duration"}),
                 Error);
    EXPECT_THROW(w.finish(), Error);
    EXPECT_FALSE(w.finished());
}
TEST_F(WriterTest, FlushesCompleteRecordsAfterMove)
{
    info.format = Format::edf;
    auto source = Writer::create(path, info);
    std::array<std::byte, 12> packed;
    packed.fill(std::byte{0x17});
    source.write_packed_record(packed);
    packed.fill(std::byte{0});

    Writer writer(std::move(source));
    const std::array<std::int16_t, 3> channel{1, 2, 3};
    writer.write_samples(channel);
    writer.flush();
    const auto flushed = contents(path);
    EXPECT_EQ(flushed.substr(236, 8), "-1      ");
    EXPECT_EQ(flushed.substr(768), std::string(12, '\x17'));

    writer.write_samples(channel);
    writer.finish();
    const auto finished = contents(path);
    EXPECT_EQ(finished.substr(236, 8), "2       ");
    ASSERT_EQ(finished.size(), 768 + 24);
    EXPECT_EQ(sample(finished, 768 + 12), 1);
    EXPECT_EQ(sample(finished, 768 + 22), 3);
}
TEST_F(WriterTest, RetainsCompleteRecordsWhenDestroyedBeforeFinish)
{
    info.format = Format::edf;
    {
        auto writer = Writer::create(path, info);
        const std::array<std::int16_t, 6> record{1, 2, 3, 4, 5, 6};
        writer.write_record(record);
    }
    const auto bytes = contents(path);
    EXPECT_EQ(bytes.substr(236, 8), "-1      ");
    ASSERT_EQ(bytes.size(), 768 + 12);
    EXPECT_EQ(sample(bytes, 768 + 10), 6);
}
TEST_F(WriterTest, PreservesRecordOrderAcrossTheBatchBoundary)
{
    info.signals.resize(1);
    WriterOptions options;
    options.annotation_position = AnnotationPosition::start;
    for (const unsigned samples : {32767u, 32768u, 32769u}) {
        SCOPED_TRACE(samples);
        info.signals.front().samples_per_record = samples;
        auto writer = Writer::create(path, info, options);
        std::vector<std::byte> packed(2 * samples, std::byte{0x11});
        writer.write_packed_record(packed);
        std::fill(packed.begin(), packed.end(), std::byte{0x22});
        writer.write_packed_record(packed);
        writer.add_annotation({std::chrono::seconds(1), {}, "late"});
        writer.finish();
        const auto bytes = contents(path);
        const auto record_bytes = 240 + packed.size();
        ASSERT_EQ(bytes.size(), 768 + 2 * record_bytes);
        EXPECT_NE(bytes.substr(768, 240).find("late"), std::string::npos);
        EXPECT_EQ(bytes.substr(768 + 240, packed.size()), std::string(packed.size(), '\x11'));
        EXPECT_EQ(bytes.substr(768 + record_bytes + 240), std::string(packed.size(), '\x22'));
    }
}
class WriterFormats : public WriterTest, public ::testing::WithParamInterface<Format>
{
};
TEST_P(WriterFormats, AcceptsDataAfterEmptyFinish)
{
    info.format = GetParam();
    auto w = Writer::create(path, info);
    EXPECT_THROW(w.finish(), Error);
    std::int32_t data[6]{};
    w.write_record(data);
    w.finish();
}
TEST_F(WriterTest, RejectsReservedAnnotationLabels)
{
    auto reserved = info;
    reserved.signals[0].label = "EDF Annotations ";
    EXPECT_THROW({ auto w = Writer::create(path, reserved); }, Error);
    reserved.signals[0].label = " EDF Annotations";
    EXPECT_THROW({ auto w = Writer::create(path, reserved); }, Error);
    reserved.format = Format::bdf_plus;
    EXPECT_THROW({ auto w = Writer::create(path, reserved); }, Error);
    reserved.signals[0].label = " BDF Annotations";
    EXPECT_THROW({ auto w = Writer::create(path, reserved); }, Error);
}
TEST_F(WriterTest, WritesExtendedAnnotationCapacity)
{
    WriterOptions opts;
    opts.annotation_bytes_per_signal = 600;
    auto w = Writer::create(path, info, opts);
    std::int32_t data[6]{};
    w.write_record(data);
    w.add_annotation({std::chrono::nanoseconds{}, {}, std::string(512, 'a')});
    w.finish();
    EXPECT_NE(contents(path).find(std::string(40, 'a') + '\x14'), std::string::npos);
}
TEST_F(WriterTest, FormatsAncientBirthdate)
{
    auto young = info;
    young.birthdate = "0001-01-01";
    auto w = Writer::create(path, young);
    std::int32_t data[6]{};
    w.write_record(data);
    w.finish();
    EXPECT_NE(contents(path).find("01-JAN-0001"), std::string::npos);
}
TEST_F(WriterTest, WritesAnnotationOnlyRecording)
{
    RecordingInfo only;
    auto w = Writer::create(path, only);
    for (int i = 0; i < 20; ++i)
        w.add_annotation({std::chrono::nanoseconds{i}, {}, "latin\xe9"});
    w.finish();
    EXPECT_GT(w.records_written(), 0);
    EXPECT_NE(contents(path).find("latin\xe9"), std::string::npos);
}
TEST_F(WriterTest, PacksAnnotationsAcrossSignalsAndRecords)
{
    // A 32-byte channel has room for 22 description bytes after the
    // five-byte timekeeping TAL and five bytes of event framing.
    WriterOptions opts;
    opts.annotation_bytes_per_signal = 32;
    opts.annotation_signals = 2;
    RecordingInfo only;
    auto w = Writer::create(path, only, opts);
    w.add_annotation({std::chrono::nanoseconds{}, {}, std::string(22, 'a')});
    w.add_annotation({std::chrono::nanoseconds{}, {}, std::string(27, 'b')});
    w.add_annotation({std::chrono::nanoseconds{}, {}, "c"});
    w.finish();
    EXPECT_EQ(w.records_written(), 2);
    const auto bytes = contents(path);
    EXPECT_EQ(bytes.substr(768 + 8, 22), std::string(22, 'a'));
    EXPECT_EQ(bytes.substr(768 + 32 + 3, 27), std::string(27, 'b'));
    EXPECT_EQ(bytes.at(768 + 64 + 8), 'c');
}
TEST_F(WriterTest, RecoversFromInsufficientAnnotationCapacity)
{
    WriterOptions opts;
    opts.annotation_bytes_per_signal = 32;
    auto w = Writer::create(path, info, opts);
    std::int32_t data[6]{};
    w.write_record(data);
    w.add_annotation({std::chrono::nanoseconds{}, {}, std::string(22, 'a')});
    w.add_annotation({std::chrono::nanoseconds{}, {}, "later"});
    EXPECT_THROW(w.finish(), Error);
    EXPECT_EQ(w.records_written(), 1);
    w.write_record(data);
    w.finish();
    EXPECT_EQ(w.records_written(), 2);
    EXPECT_NE(contents(path).find("later"), std::string::npos);
}
TEST_F(WriterTest, RejectsOversizedAnnotation)
{
    WriterOptions opts;
    opts.annotation_bytes_per_signal = 32;
    auto w = Writer::create(path, RecordingInfo{}, opts);
    w.add_annotation({std::chrono::nanoseconds{}, {}, std::string(23, 'a')});
    EXPECT_THROW(w.finish(), Error);
    EXPECT_EQ(w.records_written(), 0);
}
TEST_F(WriterTest, RejectsAnnotationCapacityOverflow)
{
    WriterOptions opts;
    opts.annotation_bytes_per_signal = std::numeric_limits<std::size_t>::max() - 1;
    EXPECT_THROW({ auto w = Writer::create(path, info, opts); }, Error);
}
TEST_F(WriterTest, WritesTinyPhysicalRange)
{
    RecordingInfo tiny = info;
    tiny.signals[0].physical_range = {1e-9, 2e-9};
    auto w = Writer::create(path, tiny);
    std::int32_t data[6]{};
    w.write_record(data);
    w.finish();
}
TEST_F(WriterTest, InterpolatesHugePhysicalRange)
{
    RecordingInfo huge = info;
    for (auto& s : huge.signals) {
        s.physical_range = {-1e308, 1e308};
    }
    auto w = Writer::create(path, huge);
    double data[] = {-1e308, 0, 1e308, -1e308, 0, 1e308};
    w.write_record(data);
    w.finish();
    auto b = contents(path);
    EXPECT_EQ(sample(b, 1024), -100);
    EXPECT_EQ(sample(b, 1026), 0);
    EXPECT_EQ(sample(b, 1028), 100);
}
TEST_F(WriterTest, WritesZeroDurationAnnotationRecords)
{
    RecordingInfo only;
    only.record_duration = std::chrono::nanoseconds{0};
    auto w = Writer::create(path, only);
    for (int i = 0; i < 30; ++i)
        w.add_annotation({std::chrono::nanoseconds{i}, std::chrono::nanoseconds{0}, "zero duration"});
    w.finish();
    EXPECT_GT(w.records_written(), 1);
    EXPECT_EQ(contents(path).substr(244, 8), "0       ");
}
TEST_F(WriterTest, WritesPackedAndShortBdfRecords)
{
    auto bdf = info;
    bdf.format = Format::bdf_plus;
    auto w = Writer::create(path, bdf);
    const std::byte packed[] = {std::byte{0xff}, std::byte{0xff}, std::byte{0xff}, std::byte{0}, std::byte{0},
                                std::byte{0},    std::byte{1},    std::byte{0},    std::byte{0}, std::byte{2},
                                std::byte{0},    std::byte{0},    std::byte{3},    std::byte{0}, std::byte{0},
                                std::byte{4},    std::byte{0},    std::byte{0}};
    w.write_packed_record(packed);
    std::int16_t short_data[] = {-101, 0, 101, -101, 0, 101};
    w.write_record(short_data);
    w.finish();
    const auto b = contents(path);
    EXPECT_EQ(b.substr(1024, sizeof(packed)), std::string(reinterpret_cast<const char*>(packed), sizeof(packed)));
    const auto second = 1024 + 18 + 240;
    EXPECT_EQ(static_cast<unsigned char>(b.at(second)), 156);
    EXPECT_EQ(static_cast<unsigned char>(b.at(second + 1)), 255);
    EXPECT_EQ(static_cast<unsigned char>(b.at(second + 2)), 255);
}
INSTANTIATE_TEST_SUITE_P(AllPositions, AnnotationPositions,
                         ::testing::Values(AnnotationPosition::start, AnnotationPosition::middle,
                                           AnnotationPosition::end),
                         [](const ::testing::TestParamInfo<AnnotationPosition>& info) {
                             switch (info.param) {
                                 case AnnotationPosition::start:
                                     return "Start";
                                 case AnnotationPosition::middle:
                                     return "Middle";
                                 case AnnotationPosition::end:
                                     return "End";
                             }
                             return "Unknown";
                         });
INSTANTIATE_TEST_SUITE_P(AllFormats, WriterFormats,
                         ::testing::Values(Format::edf, Format::bdf, Format::edf_plus, Format::bdf_plus),
                         [](const ::testing::TestParamInfo<Format>& info) {
                             switch (info.param) {
                                 case Format::edf:
                                     return "Edf";
                                 case Format::bdf:
                                     return "Bdf";
                                 case Format::edf_plus:
                                     return "EdfPlus";
                                 case Format::bdf_plus:
                                     return "BdfPlus";
                             }
                             return "Unknown";
                         });
} // namespace
