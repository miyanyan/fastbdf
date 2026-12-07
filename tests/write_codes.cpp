#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <edflib.h>
#include <gtest/gtest.h>

#include <fastbdf/fastbdf.hpp>
#include <fastbdf_test/temp_directory.hpp>

namespace
{
class UpstreamFile
{
public:
    explicit UpstreamFile(int handle)
        : handle_(handle)
    {
    }

    UpstreamFile(const UpstreamFile&) = delete;
    UpstreamFile& operator=(const UpstreamFile&) = delete;

    ~UpstreamFile() { close(); }

    int close()
    {
        if (handle_ < 0) return 0;
        const int handle = handle_;
        handle_ = -1;
        return edfclose_file(handle);
    }

private:
    int handle_;
};
}  // namespace

using namespace fastbdf;

namespace
{
using Codes = std::vector<int>;

// A record contains consecutive channel blocks. Read each file through both
// libraries and compare to explicit codes, including the returned sample count.
void check_codes(const std::filesystem::path& path, const RecordingInfo& info, const std::vector<Codes>& records)
{
    SCOPED_TRACE(path.string());
    Reader reader(path);
    auto hdr = std::make_unique<edflib_hdr_t>();
    ASSERT_EQ(edfopen_file_readonly(path.string().c_str(), hdr.get(), EDFLIB_READ_ALL_ANNOTATIONS), 0) << "open result";
    UpstreamFile hdr_file(hdr->handle);
    {
        {
            ASSERT_EQ(reader.record_count(), records.size()) << "record count";
            ASSERT_EQ(hdr->datarecords_in_file, static_cast<long long>(records.size())) << "record count";
        }

        for (size_t r = 0; r < records.size(); ++r) {
            size_t offset = 0;
            for (size_t c = 0; c < info.signals.size(); ++c) {
                int n = static_cast<int>(info.signals[c].samples_per_record);
                std::vector<std::int32_t> fast(n);
                Codes ref(n);
                {
                    ASSERT_EQ(reader.read_at(c, r * info.signals[c].samples_per_record, fast), fast.size())
                        << "read count";
                    ASSERT_EQ(edfread_digital_samples(hdr->handle, static_cast<int>(c), n, ref.data()), n)
                        << "read count";
                }
                for (int i = 0; i < n; ++i) {
                    int expected = records[r].at(offset++);
                    SCOPED_TRACE(testing::Message()
                                 << path.filename() << " record=" << r << " channel=" << c << " sample=" << i);
                    EXPECT_EQ(fast[i], expected);
                    EXPECT_EQ(ref[i], expected);
                }
            }
            ASSERT_EQ(offset, records[r].size()) << "fixture record size";
        }
    }
    ASSERT_EQ(hdr_file.close(), 0) << "close result";
}

template<class Write>
void compare_writers(const std::filesystem::path& dir, const char* name, const RecordingInfo& info,
                     const std::vector<Codes>& expected, Write write, const std::vector<Codes>& reference_expected = {})
{
    bool bdf = info.format == Format::bdf_plus;
    auto prefix = std::string(name);
    auto fast = dir / (prefix + "-fast" + (bdf ? ".bdf" : ".edf"));
    auto ref = dir / (prefix + "-ref" + (bdf ? ".bdf" : ".edf"));

    auto writer = Writer::create(fast, info);
    int h = edfopen_file_writeonly(ref.string().c_str(), bdf ? EDFLIB_FILETYPE_BDFPLUS : EDFLIB_FILETYPE_EDFPLUS,
                                   static_cast<int>(info.signals.size()));
    ASSERT_GE(h, 0) << "create reference";
    UpstreamFile h_file(h);
    {
        for (size_t c = 0; c < info.signals.size(); ++c) {
            const auto& s = info.signals[c];
            const auto range =
                s.digital_range.value_or(bdf ? DigitalRange{-8388608, 8388607} : DigitalRange{-32768, 32767});
            int id = static_cast<int>(c);
            {
                ASSERT_EQ(edf_set_samplefrequency(h, id, s.samples_per_record), 0) << "configure reference";
                ASSERT_EQ(edf_set_digital_minimum(h, id, range.min), 0) << "configure reference";
                ASSERT_EQ(edf_set_digital_maximum(h, id, range.max), 0) << "configure reference";
                ASSERT_EQ(edf_set_physical_minimum(h, id, s.physical_range.min), 0) << "configure reference";
                ASSERT_EQ(edf_set_physical_maximum(h, id, s.physical_range.max), 0) << "configure reference";
            }
        }

        ASSERT_NO_FATAL_FAILURE(write(writer, h));
        writer.finish();
    }
    ASSERT_EQ(h_file.close(), 0) << "finish reference";
    check_codes(ref, info, reference_expected.empty() ? expected : reference_expected);
    check_codes(fast, info, expected);
}

void short_edf(const std::filesystem::path& dir)
{
    RecordingInfo info;
    info.add_signal({.label = "full", .samples_per_record = 5});
    info.add_signal({.label = "limited", .digital_range = DigitalRange{-10, 10}, .samples_per_record = 4});

    std::vector<short> first{-32768, -32767, 0, 32766, 32767, -11, -10, 10, 11};
    std::vector<short> second{32767, 1, -1, 0, -32768, 9, -9, 32767, -32768};
    compare_writers(dir, "short", info,
                    {{-32768, -32767, 0, 32766, 32767, -10, -10, 10, 10}, {32767, 1, -1, 0, -32768, 9, -9, 10, -10}},
                    [&](Writer& w, int h) {
                        w.write_samples(std::span(first).first(5));
                        w.write_samples(std::span(first).subspan(5));
                        {
                            ASSERT_EQ(edfwrite_digital_short_samples(h, first.data()), 0) << "write short channels";
                            ASSERT_EQ(edfwrite_digital_short_samples(h, first.data() + 5), 0) << "write short channels";
                        }
                        w.write_record(second);
                        ASSERT_EQ(edf_blockwrite_digital_short_samples(h, second.data()), 0) << "write short block";
                    });
}

void digital_bdf(const std::filesystem::path& dir)
{
    RecordingInfo info;
    info.format = Format::bdf_plus;
    info.add_signal({.label = "A", .samples_per_record = 7});
    info.add_signal({.label = "B", .samples_per_record = 4});
    constexpr int lo = -8388608;
    constexpr int hi = 8388607;
    Codes block{lo - 1, lo, lo + 1, -1, 0, 1, hi - 1, hi, hi + 1, 0x123456, -0x123456};
    Codes clipped = block;
    clipped.front() = lo;
    clipped[8] = hi;
    Codes packed_codes{hi, hi - 1, 1, 0, -1, lo + 1, lo, -65537, 65536, 255, -256};

    std::vector<std::byte> packed;
    for (int code : packed_codes)
        for (unsigned shift : {0u, 8u, 16u})
            packed.push_back(static_cast<std::byte>((static_cast<std::uint32_t>(code) >> shift) & 255));
    compare_writers(dir, "digital24", info, {clipped, packed_codes}, [&](Writer& w, int h) {
        w.write_record(block);
        ASSERT_EQ(edf_blockwrite_digital_samples(h, block.data()), 0) << "write int block";
        w.write_packed_record(packed);
        ASSERT_EQ(edf_blockwrite_digital_3byte_samples(h, packed.data()), 0) << "write packed block";
    });
}

void negative_gain(const std::filesystem::path& dir, Format fmt)
{
    RecordingInfo info;
    info.format = fmt;
    info.add_signal(
        {.label = "exact", .physical_range = {4, -4}, .digital_range = DigitalRange{-2, 2}, .samples_per_record = 11});
    info.add_signal({.label = "asymmetric",
                     .physical_range = {19, -7},
                     .digital_range = DigitalRange{-100, 200},
                     .samples_per_record = 5});
    std::vector<double> samples{5,
                                4,
                                std::nextafter(2., 4.),
                                2.,
                                std::nextafter(2., 0.),
                                0.,
                                std::nextafter(-2., 0.),
                                -2.,
                                std::nextafter(-2., -4.),
                                -4,
                                -5,
                                20,
                                19,
                                6,
                                -7,
                                -8};
    Codes expected{-2, -2, -1, -1, 0, 0, 0, 1, 1, 2, 2, -100, -100, 50, 200, 200};
    Codes reference = expected;
    // At physical_min = 19, EDFlib truncates -99.99999999999999 to -99.
    reference[12] = -99;
    compare_writers(dir, "negative", info, {expected, expected},
                    [&](Writer& w, int h) {
                        w.write_samples(std::span(samples).first(11));
                        w.write_samples(std::span(samples).subspan(11));
                        {
                            ASSERT_EQ(edfwrite_physical_samples(h, samples.data()), 0) << "write physical channels";
                            ASSERT_EQ(edfwrite_physical_samples(h, samples.data() + 11), 0)
                                << "write physical channels";
                        }
                        w.write_record(samples);
                        ASSERT_EQ(edf_blockwrite_physical_samples(h, samples.data()), 0) << "write physical block";
                    },
                    {reference, reference});
}
} // namespace

TEST(WriteCodes, EdfShortChannelsAndBlocks)
{
    fastbdf_test::TempDirectory directory;
    short_edf(directory.path());
}

TEST(WriteCodes, BdfDigitalAndPackedBlocks)
{
    fastbdf_test::TempDirectory directory;
    digital_bdf(directory.path());
}

class NegativeGain : public testing::TestWithParam<Format>
{
};

TEST_P(NegativeGain, PhysicalChannelsAndBlocks)
{
    fastbdf_test::TempDirectory directory;
    negative_gain(directory.path(), GetParam());
}

INSTANTIATE_TEST_SUITE_P(Formats, NegativeGain, testing::Values(Format::edf_plus, Format::bdf_plus),
                         [](const testing::TestParamInfo<Format>& parameter) {
                             return parameter.param == Format::bdf_plus ? "BDF" : "EDF";
                         });
