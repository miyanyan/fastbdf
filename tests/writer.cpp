#include <algorithm>
#include <array>
#include <fstream>
#include <iterator>
#include <limits>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include <fastbdf/writer.hpp>
#include <fastbdf_dev/temp_directory.hpp>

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
    fastbdf_dev::TempDirectory temp;
    const std::filesystem::path path = temp.path() / "recording.edf";
    RecordingInfo info;

    void SetUp() override
    {
        SignalSpec signal;
        signal.label = "x";
        signal.sample_rate_hz = 3;
        signal.digital_range = DigitalRange{-100, 100};
        info.signals = {signal, signal};
    }
};

class AnnotationPositions : public WriterTest, public ::testing::WithParamInterface<AnnotationPosition>
{
};

TEST_F(WriterTest, WriteHelperMatchesDirectWriter)
{
    const std::array<double, 3> samples{-1, 0, 1};
    const auto direct = temp.path() / "direct.edf";
    RecordingInfo recording;
    recording.add_signal({.label = "Ch1", .sample_rate_hz = 3});
    auto writer = Writer::create(direct, recording);
    writer.write_physical_record(samples);
    writer.close();

    fastbdf::write(path, samples, 3, {.start = recording.start});
    EXPECT_EQ(contents(path), contents(direct));
}

TEST_F(WriterTest, ChecksHeaderFieldWidthsBeforeOverwriting)
{
    info.format = Format::edf;
    info.patient.assign(80, 'P');
    info.signals[0].label.assign(16, 'A');
    Writer::create(path, info).close();

    const auto bytes = contents(path);
    EXPECT_EQ(bytes.substr(8, 80), info.patient);
    EXPECT_EQ(bytes.substr(256, 16), info.signals[0].label);
    EXPECT_EQ(bytes.substr(272, 16), "x               ");

    info.patient += 'P';
    EXPECT_THROW(Writer::create(path, info), Error);
    info.patient.pop_back();
    info.signals[0].label += 'A';
    EXPECT_THROW(Writer::create(path, info), Error);
    EXPECT_EQ(contents(path), bytes);
}

TEST_P(AnnotationPositions, ClipsSamplesAndPreservesLifecycleAndAnnotations)
{
    const auto position = GetParam();
    WriterOptions options;
    options.annotation_position = position;
    auto w = Writer::create(path, info, options);
    EXPECT_TRUE(w.is_open());
    std::int32_t digital[] = {-101, 0, 101};
    w.write_digital(digital);
    EXPECT_THROW(w.close(), Error);
    EXPECT_TRUE(w.is_open());
    double bad[] = {0, std::numeric_limits<double>::quiet_NaN(), 1};
    EXPECT_THROW(w.write_physical(bad), Error);
    double physical[] = {-1e300, 0, 1e300};
    w.write_physical(physical);
    w.add_annotation({std::chrono::nanoseconds{1}, {}, "late \xc3\xa9"});
    w.flush();
    const auto live = contents(path);
    EXPECT_EQ(live.substr(236, 8), "-1      ");
    EXPECT_NE(live.find("late \xc3\xa9"), std::string::npos);
    w.close();
    EXPECT_FALSE(w.is_open());
    w.close();
    EXPECT_THROW(w.flush(), Error);
    EXPECT_THROW(w.write_digital_record(digital), Error);

    auto bytes = contents(path);
    EXPECT_EQ(live.substr(1024), bytes.substr(1024));
    EXPECT_EQ(bytes.substr(236, 8), "1       ");
    const auto first = 1024 + (position == AnnotationPosition::start ? options.annotation_bytes_per_signal : 0);
    const auto second = 1030 + (position == AnnotationPosition::end ? 0 : options.annotation_bytes_per_signal);
    EXPECT_EQ(sample(bytes, first), -100);
    EXPECT_EQ(sample(bytes, first + 4), 100);
    EXPECT_EQ(sample(bytes, second), -100);
    EXPECT_EQ(sample(bytes, second + 4), 100);
    EXPECT_NE(bytes.find("late \xc3\xa9"), std::string::npos);
}

TEST_F(WriterTest, RejectsNegativeAnnotationDuration)
{
    auto w = Writer::create(path, info);
    EXPECT_THROW(w.add_annotation({std::chrono::nanoseconds{}, std::chrono::nanoseconds{-1}, "negative duration"}),
                 Error);
    w.close();
    EXPECT_EQ(w.records_written(), 0);
}

template<PhysicalSample T>
void check_nonfinite_batch(const std::filesystem::path& path, RecordingInfo info)
{
    info.format = Format::edf;
    auto writer = Writer::create(path, info);
    using Limits = std::numeric_limits<T>;
    std::array<T, 9> samples{};
    const std::array<std::int16_t, 9> digital{};
    const std::array<Writer::SignalSamples, 2> batch{std::span(digital), std::span(samples)};
    samples[0] = -(Limits::max)();
    samples[1] = (Limits::max)();
    samples[2] = Limits::denorm_min();
    writer.write_mixed(batch);
    for (const auto invalid : {Limits::infinity(), -Limits::infinity(), Limits::quiet_NaN(), Limits::signaling_NaN()}) {
        for (auto& value : samples) {
            const auto saved = std::exchange(value, invalid);
            try {
                writer.write_mixed(batch);
                FAIL() << "Accepted a non-finite sample";
            }
            catch (const Error& e) {
                EXPECT_EQ(e.code(), Errc::invalid_argument);
                EXPECT_STREQ(e.what(), "non-finite physical sample");
            }
            EXPECT_EQ(writer.records_written(), 3u);
            value = saved;
        }
    }
    writer.write_mixed(batch);
    EXPECT_EQ(writer.records_written(), 6u);
    writer.close();
}

TEST_F(WriterTest, RejectsNonFiniteBatchBeforeWritingAnyOfItsRecords)
{
    check_nonfinite_batch<float>(path, info);
    check_nonfinite_batch<double>(path, info);
}

TEST_F(WriterTest, ClampsNonFiniteSamplesToPhysicalEndpoints)
{
    info.format = Format::edf;
    info.signals[0].physical_range = {-100, 100};
    info.signals[1].physical_range = {100, -100};
    using Limits = std::numeric_limits<double>;
    const std::array values{Limits::quiet_NaN(), -Limits::infinity(), Limits::infinity()};
    auto writer = Writer::create(path, info, {.non_finite = NonFinitePolicy::clamp});
    writer.write_physical(values);
    writer.write_physical(values);
    writer.close();

    const auto bytes = contents(path);
    const std::array expected{-100, -100, 100, 100, 100, -100};
    for (std::size_t i = 0; i < expected.size(); ++i)
        EXPECT_EQ(sample(bytes, 768 + 2 * i), expected[i]);
}

TEST_F(WriterTest, PacksEdfDigitalBlocksAndTailInChannelRange)
{
    info.format = Format::edf;
    info.signals.resize(1);
    using Limits = std::numeric_limits<std::int32_t>;
    const std::array<std::int32_t, 17> codes{
        (Limits::min)(), -32769, -32768,          -101, -100, -99, -1, 0, 1, 98, 99, 100, 101,
        32767,           32768,  (Limits::max)(), -102};
    info.signals.front().sample_rate_hz = static_cast<double>(codes.size());
    for (auto range : {DigitalRange{-32768, 32767}, DigitalRange{-100, 100}, DigitalRange{5, 123}}) {
        info.signals.front().digital_range = range;
        auto writer = Writer::create(path, info);
        writer.write_digital_record(codes);
        std::array<std::int16_t, codes.size()> narrow;
        std::ranges::transform(codes, narrow.begin(), [](std::int32_t code) {
            return static_cast<std::int16_t>(std::clamp(code, -32768, 32767));
        });
        writer.write_digital_record(narrow);
        writer.close();
        const auto bytes = contents(path);
        for (std::size_t i = 0; i < codes.size(); ++i) {
            EXPECT_EQ(sample(bytes, 512 + i * 2), std::clamp(codes[i], range.min, range.max));
            EXPECT_EQ(sample(bytes, 512 + (codes.size() + i) * 2), std::clamp<int>(narrow[i], range.min, range.max));
        }
    }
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
    EXPECT_FALSE(source.is_open());
    EXPECT_TRUE(writer.is_open());
    const std::array<std::int16_t, 3> channel{1, 2, 3};
    writer.write_digital(channel);
    writer.flush();
    const auto flushed = contents(path);
    EXPECT_EQ(flushed.substr(236, 8), "-1      ");
    EXPECT_EQ(flushed.substr(768), std::string(12, '\x17'));

    writer.write_digital(channel);
    writer.close();
    const auto finished = contents(path);
    EXPECT_EQ(finished.substr(236, 8), "2       ");
    ASSERT_EQ(finished.size(), 768 + 24);
    EXPECT_EQ(sample(finished, 768 + 12), 1);
    EXPECT_EQ(sample(finished, 768 + 22), 3);
}

TEST_F(WriterTest, ClosesCompleteRecordsOnDestruction)
{
    info.format = Format::edf;
    {
        auto writer = Writer::create(path, info);
        const std::array<std::int16_t, 6> record{1, 2, 3, 4, 5, 6};
        writer.write_digital_record(record);
    }

    const auto bytes = contents(path);
    EXPECT_EQ(bytes.substr(236, 8), "1       ");
    ASSERT_EQ(bytes.size(), 768 + 12);
    EXPECT_EQ(sample(bytes, 768 + 10), 6);
}

TEST_F(WriterTest, FinalizesAnnotationsOnDestructionAfterMove)
{
    {
        auto source = Writer::create(path, info);
        const std::int32_t data[6]{};
        source.write_digital_record(data);
        source.add_annotation({{}, {}, "last event"});
        Writer writer(std::move(source));
    }
    const auto bytes = contents(path);
    EXPECT_EQ(bytes.substr(236, 8), "1       ");
    EXPECT_NE(bytes.find("last event"), std::string::npos);
}

TEST_F(WriterTest, LeavesPartialRecordUnfinishedOnDestruction)
{
    {
        auto writer = Writer::create(path, info);
        const std::int32_t channel[3]{};
        writer.write_digital(channel);
    }
    EXPECT_EQ(contents(path).substr(236, 8), "-1      ");
}

TEST_F(WriterTest, FinalizesCompleteRecordsAndEventsDuringStackUnwinding)
{
    struct Interrupted
    {
    };

    const auto interrupted = [&] {
        auto writer = Writer::create(path, info);
        const std::int32_t data[6]{};
        writer.write_digital_record(data);
        writer.add_annotation({{}, {}, "pending event"});
        throw Interrupted{};
    };
    EXPECT_THROW(interrupted(), Interrupted);
    const auto bytes = contents(path);
    EXPECT_EQ(bytes.substr(236, 8), "1       ");
    EXPECT_NE(bytes.find("pending event"), std::string::npos);
}

TEST_F(WriterTest, PreservesRecordOrderAcrossTheBatchBoundary)
{
    info.signals.resize(1);
    info.record_duration = std::chrono::seconds{1};
    WriterOptions options;
    options.annotation_position = AnnotationPosition::start;
    for (const unsigned samples : {32767u, 32768u, 32769u}) {
        SCOPED_TRACE(samples);
        info.signals.front().sample_rate_hz = samples;
        auto writer = Writer::create(path, info, options);
        const std::size_t waveform_bytes = 2 * samples;
        std::vector<std::byte> packed(2 * waveform_bytes, std::byte{0x11});
        std::fill(packed.begin() + waveform_bytes, packed.end(), std::byte{0x22});
        writer.write_packed_records(packed);
        writer.add_annotation({std::chrono::seconds(1), {}, "late"});
        writer.close();

        const auto bytes = contents(path);
        const auto annotation_bytes = options.annotation_bytes_per_signal;
        const auto record_bytes = annotation_bytes + waveform_bytes;
        ASSERT_EQ(bytes.size(), 768 + 2 * record_bytes);
        EXPECT_NE(bytes.substr(768, annotation_bytes).find("late"), std::string::npos);
        EXPECT_EQ(bytes.substr(768 + annotation_bytes, waveform_bytes), std::string(waveform_bytes, '\x11'));
        EXPECT_EQ(bytes.substr(768 + record_bytes + annotation_bytes), std::string(waveform_bytes, '\x22'));
    }
}

class WriterFormats : public WriterTest, public ::testing::WithParamInterface<Format>
{
};

TEST_P(WriterFormats, SignalBatchesMatchIndividualWritesAcrossChunksAndCalls)
{
    info.format = GetParam();
    constexpr std::size_t fast_rate = 257, slow_rate = 3, records = 173;
    info.signals[0].sample_rate_hz = fast_rate;
    std::vector<std::int16_t> fast(records * fast_rate);
    std::vector<double> slow(records * slow_rate);
    for (std::size_t i = 0; i < fast.size(); ++i)
        fast[i] = static_cast<std::int16_t>(static_cast<int>(i % 201) - 100);
    for (std::size_t i = 0; i < slow.size(); ++i)
        slow[i] = (static_cast<int>(i % 17) - 8) / 8.0;
    const bool plus = info.format == Format::edf_plus || info.format == Format::bdf_plus;
    const auto reference = temp.path() / "reference";
    for (const auto position : {AnnotationPosition::start, AnnotationPosition::middle, AnnotationPosition::end}) {
        WriterOptions options;
        options.annotation_position = position;
        options.annotation_signals = 2;
        auto single = Writer::create(reference, info, options);
        auto batch = Writer::create(path, info, options);
        const auto write_one = [&](Writer& writer, std::size_t i) {
            writer.write_digital(std::span{fast}.subspan(i * fast_rate, fast_rate));
            writer.write_physical(std::span{slow}.subspan(i * slow_rate, slow_rate));
        };
        const auto write_batch = [&](std::size_t i, std::size_t count) {
            batch.write_mixed(
                std::array<Writer::SignalSamples, 2>{std::span{fast}.subspan(i * fast_rate, count * fast_rate),
                                                     std::span{slow}.subspan(i * slow_rate, count * slow_rate)});
            ASSERT_EQ(batch.records_written(), i + count);
        };
        for (std::size_t i = 0; i < records; ++i)
            write_one(single, i);
        write_batch(0, 1);
        write_batch(1, records - 3);
        write_one(batch, records - 2);
        write_batch(records - 1, 1);
        single.flush();
        batch.flush();
        EXPECT_EQ(contents(reference), contents(path));
        if (plus) {
            const Annotation event{std::chrono::seconds{2}, {}, "event"};
            single.add_annotation(event);
            batch.add_annotation(event);
        }
        single.close();
        batch.close();
        EXPECT_EQ(contents(reference), contents(path));
    }
}

TEST_P(WriterFormats, PackedBatchMatchesIndividualRecords)
{
    info.format = GetParam();
    info.signals.front().sample_rate_hz = 2;
    const bool bdf = info.format == Format::bdf || info.format == Format::bdf_plus;
    const bool plus = info.format == Format::edf_plus || info.format == Format::bdf_plus;
    if (plus) info.start = std::chrono::floor<std::chrono::seconds>(info.start) + std::chrono::milliseconds(125);
    const std::size_t stride = 5 * (bdf ? 3 : 2);
    constexpr std::size_t count = 301;
    std::vector<std::byte> payload(count * stride);
    for (std::size_t i = 0; i < payload.size(); ++i)
        payload[i] = static_cast<std::byte>(i % 251);
    const std::span bytes{payload};

    const auto reference = temp.path() / "reference";
    for (const auto position : {AnnotationPosition::start, AnnotationPosition::middle, AnnotationPosition::end}) {
        SCOPED_TRACE(static_cast<int>(position));
        WriterOptions options;
        options.annotation_signals = 2;
        options.annotation_position = position;
        auto single = Writer::create(reference, info, options);
        auto batch = Writer::create(path, info, options);
        for (std::size_t i = 0; i < count; ++i)
            single.write_packed_record(bytes.subspan(i * stride, stride));
        batch.write_packed_record(bytes.first(stride));
        batch.write_packed_records(bytes.subspan(stride, (count - 2) * stride));
        batch.write_packed_records(bytes.last(stride));
        ASSERT_EQ(batch.records_written(), count);
        single.flush();
        batch.flush();
        EXPECT_EQ(contents(reference), contents(path));

        if (plus) {
            const Annotation event{std::chrono::seconds(2), {}, "late event"};
            single.add_annotation(event);
            batch.add_annotation(event);
        }
        single.close();
        batch.close();
        EXPECT_EQ(contents(reference), contents(path));
    }
}

TEST_F(WriterTest, RejectsInvalidPackedBatchBeforeWriting)
{
    auto writer = Writer::create(path, info);
    std::array<std::byte, 24> pair{};
    writer.write_packed_records({});
    EXPECT_THROW(writer.write_packed_records(std::span{pair}.first(23)), Error);
    EXPECT_THROW(writer.write_packed_record(pair), Error);
    const std::array<std::int16_t, 3> channel{};
    writer.write_digital(channel);
    EXPECT_THROW(writer.write_packed_records(pair), Error);
    EXPECT_EQ(writer.records_written(), 0);

    writer.write_digital(channel);
    writer.write_packed_records(pair);
    writer.close();
    EXPECT_EQ(writer.records_written(), 3);
    EXPECT_THROW(writer.write_packed_records({}), Error);
}

TEST_P(WriterFormats, HomogeneousBatchesMatchVariantInputsAtDifferentRates)
{
    info.format = GetParam();
    info.signals[1].sample_rate_hz = 1;
    const std::vector<std::vector<std::int32_t>> channels{{1, 2, 3, 4, 5, 6}, {-10, -20}};
    const std::array views{std::span{channels[0]}, std::span{channels[1]}};
    auto writer = Writer::create(path, info);
    const std::array incomplete{views[0], views[1].first(1)};
    EXPECT_THROW(writer.write_digital(incomplete), Error);
    EXPECT_EQ(writer.records_written(), 0u);
    writer.write_digital(channels);
    writer.write_digital(views);
    EXPECT_EQ(writer.records_written(), 4u);
    writer.close();

    const auto reference = temp.path() / "reference";
    auto mixed = Writer::create(reference, info);
    const std::array<Writer::SignalSamples, 2> batch{views[0], views[1]};
    mixed.write_mixed(batch);
    mixed.write_mixed(batch);
    mixed.close();
    EXPECT_EQ(contents(path), contents(reference));
}

TEST_F(WriterTest, ValidatesSignalBatchBeforeWritingOversizedRecords)
{
    info.format = Format::edf;
    info.signals.resize(1);
    info.record_duration = std::chrono::seconds{1};
    constexpr std::size_t samples = 40000;
    info.signals[0].sample_rate_hz = samples;
    std::vector<double> data(2 * samples, 0.25);
    const std::array channels{std::span{data}};
    auto writer = Writer::create(path, info);
    data.back() = std::numeric_limits<double>::quiet_NaN();
    EXPECT_THROW(writer.write_physical(channels), Error);
    EXPECT_EQ(writer.records_written(), 0u);
    data.back() = -0.5;
    writer.write_physical(channels);
    EXPECT_EQ(writer.records_written(), 2u);
    writer.close();
    const auto reference = temp.path() / "reference";
    auto single = Writer::create(reference, info);
    single.write_physical_record(std::span{data}.first(samples));
    single.write_physical_record(std::span{data}.last(samples));
    single.close();
    EXPECT_EQ(contents(path), contents(reference));
}

TEST_F(WriterTest, RejectsBatchWithUnrepresentableFinalOnset)
{
    info.record_duration = std::chrono::seconds(99999999);
    for (auto& s : info.signals)
        s.sample_rate_hz = 3.0 / 99999999;
    auto writer = Writer::create(path, info);
    const std::array<std::byte, 100 * 12> bytes{};
    EXPECT_THROW(writer.write_packed_records(bytes), Error);
    EXPECT_EQ(writer.records_written(), 0);

    writer.write_packed_records(std::span{bytes}.first(24));
    writer.close();
    EXPECT_EQ(writer.records_written(), 2);
}

TEST_F(WriterTest, EmptyPackedBatchAddsNoAnnotationOnlyRecords)
{
    auto writer = Writer::create(path, RecordingInfo{});
    writer.write_packed_records({});
    const std::array<std::byte, 1> data{};
    EXPECT_THROW(writer.write_packed_records(data), Error);
    EXPECT_EQ(writer.records_written(), 0);
    writer.write_packed_record({});
    EXPECT_EQ(writer.records_written(), 1);
    writer.close();
}

TEST_P(WriterFormats, FinalizesEmptyRecordingsWithZeroRecords)
{
    info.format = GetParam();
    for (bool explicit_close : {true, false}) {
        {
            auto writer = Writer::create(path, info);
            if (explicit_close) {
                writer.close();
                EXPECT_FALSE(writer.is_open());
                EXPECT_EQ(writer.records_written(), 0);
                writer.close();
                EXPECT_THROW(writer.write_digital_record(std::array<std::int16_t, 6>{}), Error);
            }
        }
        const auto bytes = contents(path);
        const bool plus = info.format == Format::edf_plus || info.format == Format::bdf_plus;
        EXPECT_EQ(bytes.size(), plus ? 1024 : 768);
        EXPECT_EQ(bytes.substr(236, 8), "0       ");
        EXPECT_EQ(bytes.substr(244, 8), "1       ");
    }
}

TEST_F(WriterTest, PreservesPendingAnnotationsUntilAWaveformRecordIsAvailable)
{
    auto w = Writer::create(path, info);
    w.add_annotation({{}, {}, "pending event"});
    EXPECT_THROW(w.flush(), Error);
    EXPECT_THROW(w.close(), Error);
    EXPECT_TRUE(w.is_open());
    std::int32_t data[6]{};
    w.write_digital_record(data);
    w.flush();
    EXPECT_NE(contents(path).find("pending event"), std::string::npos);
    w.close();
    EXPECT_NE(contents(path).find("pending event"), std::string::npos);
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
    w.write_digital_record(data);
    w.add_annotation({std::chrono::nanoseconds{}, {}, std::string(512, 'a')});
    w.close();
    EXPECT_NE(contents(path).find(std::string(512, 'a') + '\x14'), std::string::npos);
}

TEST_F(WriterTest, FormatsAncientBirthdate)
{
    auto young = info;
    young.birthdate = "0001-01-01";
    auto w = Writer::create(path, young);
    std::int32_t data[6]{};
    w.write_digital_record(data);
    w.close();
    EXPECT_NE(contents(path).find("01-JAN-0001"), std::string::npos);
}

TEST_F(WriterTest, RejectsInvalidMetadataBeforeTruncatingExistingFile)
{
    std::ofstream(path, std::ios::binary) << "original";
    info.birthdate = "2001-02-29";
    EXPECT_THROW(Writer::create(path, info), Error);
    info.birthdate.clear();
    info.sex = "invalid";
    EXPECT_THROW(Writer::create(path, info), Error);
    info.sex.clear();
    info.patient_code.assign(73, 'A');
    EXPECT_THROW(Writer::create(path, info), Error);
    EXPECT_EQ(contents(path), "original");
}

TEST_F(WriterTest, RejectsPhysicalEndpointsThatRoundToTheSameHeaderValue)
{
    info.signals[0].physical_range = {1.23456789, 1.23456791};
    EXPECT_THROW(Writer::create(path, info), Error);
    EXPECT_FALSE(std::filesystem::exists(path));
}

TEST_F(WriterTest, PreservesSmallNonzeroLimitsWhenReducingHeaderPrecision)
{
    info.signals[0].physical_range = {-1.234567891e-12, 123.00000001};
    auto writer = Writer::create(path, info);
    const auto range = writer.info().signals[0].physical_range;
    EXPECT_NEAR(range.min, -1.234567891e-12, 5e-14);
    EXPECT_EQ(range.max, 123.0);
    writer.write_physical_record(std::array<double, 6>{range.min, 0, range.max, 0, 0, 0});
    writer.close();
    const auto bytes = contents(path);
    EXPECT_EQ(sample(bytes, 1024), -100);
    EXPECT_EQ(sample(bytes, 1028), 100);
}

TEST_F(WriterTest, WritesAnnotationOnlyRecording)
{
    RecordingInfo only;
    auto w = Writer::create(path, only);
    EXPECT_EQ(w.info().record_duration, std::chrono::nanoseconds::zero());
    EXPECT_EQ(only.record_duration, auto_record_duration);
    for (int i = 0; i < 20; ++i)
        w.add_annotation({std::chrono::nanoseconds{i}, {}, "latin\xe9"});
    w.close();
    EXPECT_GT(w.records_written(), 1);
    EXPECT_EQ(contents(path).substr(244, 8), "0       ");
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
    only.start = std::chrono::floor<std::chrono::seconds>(only.start);
    auto w = Writer::create(path, only, opts);
    w.add_annotation({std::chrono::nanoseconds{}, {}, std::string(22, 'a')});
    w.flush();
    EXPECT_EQ(w.records_written(), 1);
    w.add_annotation({std::chrono::nanoseconds{}, {}, std::string(27, 'b')});
    w.flush();
    EXPECT_EQ(w.records_written(), 1);
    w.add_annotation({std::chrono::nanoseconds{}, {}, "c"});
    w.flush();
    EXPECT_EQ(w.records_written(), 2);
    EXPECT_EQ(contents(path).at(768 + 64 + 8), 'c');
    w.close();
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
    info.start = std::chrono::floor<std::chrono::seconds>(info.start);
    auto w = Writer::create(path, info, opts);
    std::int32_t data[6]{};
    w.write_digital_record(data);
    w.add_annotation({std::chrono::nanoseconds{}, {}, std::string(22, 'a')});
    w.add_annotation({std::chrono::nanoseconds{}, {}, "later"});
    EXPECT_THROW(w.flush(), Error);
    EXPECT_NE(contents(path).find(std::string(22, 'a')), std::string::npos);
    EXPECT_THROW(w.close(), Error);
    EXPECT_EQ(w.records_written(), 1);
    w.write_digital_record(data);
    w.flush();
    EXPECT_NE(contents(path).find("later"), std::string::npos);
    w.close();
    EXPECT_EQ(w.records_written(), 2);
    EXPECT_NE(contents(path).find("later"), std::string::npos);
}

TEST_P(AnnotationPositions, StreamsQueuedAndLateEventsAcrossBatches)
{
    info.start = std::chrono::floor<std::chrono::seconds>(info.start);
    WriterOptions opts;
    opts.annotation_position = GetParam();
    opts.annotation_bytes_per_signal = 32;
    opts.annotation_signals = 2;
    auto writer = Writer::create(path, info, opts);
    // Fill both channels in each record, including the first channel's timekeeping.
    for (char c = 'a'; c <= 'g'; ++c)
        writer.add_annotation({{}, {}, std::string((c - 'a') % 2 ? 27 : 22, c)});
    const std::array<std::int16_t, 6> channel{1, 2, 3, 4, 5, 6};
    // Reject mismatched record counts without consuming the queued annotations.
    const std::array<Writer::SignalSamples, 2> incomplete{std::span{channel}, std::span{channel}.first(3)};
    EXPECT_THROW(writer.write_mixed(incomplete), Error);
    EXPECT_EQ(writer.records_written(), 0u);
    writer.write_digital(std::array{channel, channel});
    EXPECT_THROW(writer.flush(), Error);
    EXPECT_NE(contents(path).find(std::string(27, 'd')), std::string::npos);

    std::array<std::byte, 24> packed{};
    packed.fill(std::byte{0x17});
    writer.write_packed_records(packed);
    writer.flush();
    const auto first = contents(path);
    EXPECT_NE(first.find(std::string(22, 'g')), std::string::npos);
    writer.write_digital(std::span{channel}.first(3));
    writer.add_annotation({{}, {}, "late"});
    writer.flush();
    const auto second = contents(path);
    EXPECT_EQ(first.size(), second.size());
    EXPECT_NE(second.find("late"), std::string::npos);
    writer.flush();
    EXPECT_EQ(contents(path), second);
    writer.write_digital(std::span{channel}.last(3));
    writer.close();

    const auto reference = temp.path() / "reference.edf";
    auto single = Writer::create(reference, info, opts);
    single.write_digital(std::array{channel, channel});
    single.write_packed_records(packed);
    single.write_digital_record(channel);
    for (char c = 'a'; c <= 'g'; ++c)
        single.add_annotation({{}, {}, std::string((c - 'a') % 2 ? 27 : 22, c)});
    single.add_annotation({{}, {}, "late"});
    single.close();
    EXPECT_EQ(contents(path), contents(reference));
}

TEST_F(WriterTest, RejectsOversizedAnnotation)
{
    WriterOptions opts;
    opts.annotation_bytes_per_signal = 32;
    auto w = Writer::create(path, RecordingInfo{}, opts);
    w.add_annotation({std::chrono::nanoseconds{}, {}, std::string(23, 'a')});
    EXPECT_THROW(w.flush(), Error);
    EXPECT_THROW(w.close(), Error);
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
    w.write_digital_record(data);
    w.close();
}

TEST_F(WriterTest, InterpolatesHugePhysicalRange)
{
    RecordingInfo huge = info;
    for (auto& s : huge.signals) {
        s.physical_range = {-1e308, 1e308};
    }
    auto w = Writer::create(path, huge);
    double data[] = {-1e308, 0, 1e308, -1e308, 0, 1e308};
    w.write_physical_record(data);
    w.close();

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
    w.close();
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
    w.write_digital_record(short_data);
    w.close();

    const auto b = contents(path);
    EXPECT_EQ(b.substr(1024, sizeof(packed)), std::string(reinterpret_cast<const char*>(packed), sizeof(packed)));
    const auto second = 1024 + 18 + WriterOptions{}.annotation_bytes_per_signal;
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
