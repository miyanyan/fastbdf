#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <tuple>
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
using namespace std::chrono_literals;

static RecordingInfo info(bool bdf)
{
    RecordingInfo h;
    h.format = bdf ? Format::bdf_plus : Format::edf_plus;
    h.record_duration = 500ms;
    h.subsecond = 123'450us;
    h.patient_code = "P123";
    h.patient_name = "Test Person";
    h.sex = "F";
    h.equipment = "fastbdf";
    for (unsigned n : {7u, 3u}) {
        SignalSpec s;
        s.label = "channel" + std::to_string(h.signals.size());
        s.unit = "uV";
        s.samples_per_record = n;
        s.physical_range = {-100, 100};
        s.digital_range = DigitalRange{bdf ? -8388608 : -32768, bdf ? 8388607 : 32767};
        h.signals.push_back(s);
    }
    return h;
}

static std::vector<std::int32_t> values(const SignalSpec& s, unsigned r)
{
    std::vector<std::int32_t> v(s.samples_per_record);
    for (unsigned i = 0; i < v.size(); ++i)
        v[i] = i % 3 == 0 ? s.digital_range->min : i % 3 == 1 ? s.digital_range->max : int(r * 31 + i) - 100;
    return v;
}

static void create_fast(const std::filesystem::path& p, const RecordingInfo& h,
                        const std::vector<Annotation>& annotations = {{250ms, 125ms, "event \xCE\xB1"},
                                                                      {900ms, std::nullopt, "end"}})
{
    auto w = Writer::create(p, h);
    for (const auto& a : annotations)
        w.add_annotation(a);
    for (unsigned r = 0; r < 4; ++r) {
        std::vector<std::int32_t> all;
        for (auto& s : h.signals) {
            auto v = values(s, r);
            all.insert(all.end(), v.begin(), v.end());
        }
        w.write_record(all);
    }
    w.finish();
}

static void create_upstream(const std::filesystem::path& p, const RecordingInfo& h, bool bdf,
                            const std::vector<Annotation>& annotations = {{250ms, 125ms, "event \xCE\xB1"},
                                                                          {900ms, std::nullopt, "end"}})
{
    int f = edfopen_file_writeonly(p.string().c_str(), bdf ? EDFLIB_FILETYPE_BDFPLUS : EDFLIB_FILETYPE_EDFPLUS, 2);
    ASSERT_GE(f, 0) << "upstream create";
    UpstreamFile f_file(f);
    {
        ASSERT_EQ(edf_set_startdatetime(f, 2000, 1, 1, 0, 0, 0), 0);
        ASSERT_EQ(edf_set_datarecord_duration(f, 50000), 0);
        ASSERT_EQ(edf_set_subsecond_starttime(f, 1234500), 0);
        ASSERT_EQ(edf_set_patientcode(f, "P123"), 0);
        ASSERT_EQ(edf_set_patientname(f, "Test Person"), 0);
        ASSERT_EQ(edf_set_sex(f, 0), 0);
        ASSERT_EQ(edf_set_equipment(f, "fastbdf"), 0);
        ASSERT_EQ(edf_set_patient_additional(f, h.patient_additional.c_str()), 0);
        ASSERT_EQ(edf_set_recording_additional(f, h.recording_additional.c_str()), 0);
        for (int i = 0; i < 2; ++i) {
            auto& s = h.signals[i];
            ASSERT_EQ(edf_set_samplefrequency(f, i, s.samples_per_record), 0);
            ASSERT_EQ(edf_set_label(f, i, s.label.c_str()), 0);
            ASSERT_EQ(edf_set_physical_dimension(f, i, s.unit.c_str()), 0);
            ASSERT_EQ(edf_set_physical_minimum(f, i, s.physical_range.min), 0);
            ASSERT_EQ(edf_set_physical_maximum(f, i, s.physical_range.max), 0);
            ASSERT_EQ(edf_set_digital_minimum(f, i, s.digital_range->min), 0);
            ASSERT_EQ(edf_set_digital_maximum(f, i, s.digital_range->max), 0);
        }
        for (const auto& a : annotations)
            ASSERT_EQ(edfwrite_annotation_utf8_hr(f, a.onset.count() / 1000,
                                                  a.duration ? a.duration->count() / 1000 : -1, a.text.c_str()),
                      0);
        for (unsigned r = 0; r < 4; ++r)
            for (auto& s : h.signals) {
                auto v = values(s, r);
                ASSERT_EQ(edfwrite_digital_samples(f, v.data()), 0);
            }
        ASSERT_EQ(f_file.close(), 0);
    }
}

static void verify(const std::filesystem::path& p, const RecordingInfo& h)
{
    SCOPED_TRACE(p.string());
    Reader reader(p);
    auto hdr = std::make_unique<edflib_hdr_t>();
    ASSERT_EQ(edfopen_file_readonly(p.string().c_str(), hdr.get(), EDFLIB_READ_ALL_ANNOTATIONS), 0);
    UpstreamFile hdr_file(hdr->handle);
    int f = hdr->handle;
    UpstreamFile& f_file = hdr_file;
    {
        {
            ASSERT_EQ(hdr->edfsignals, 2) << "signal count";
            ASSERT_EQ(reader.signals().size(), 2) << "signal count";
        }
        {
            ASSERT_EQ(reader.record_count(), 4) << "record count";
            ASSERT_EQ(hdr->datarecords_in_file, 4) << "record count";
        }
        ASSERT_EQ(reader.header().subsecond.count(), hdr->starttime_subsecond * 100) << "subsecond";
        ASSERT_EQ(reader.header().record_duration.count(), hdr->datarecord_duration * 100) << "record duration";
        {
            ASSERT_EQ(reader.header().patient_code, h.patient_code) << "structured patient metadata";
            ASSERT_EQ(reader.header().patient_name, h.patient_name) << "structured patient metadata";
            ASSERT_EQ(reader.header().equipment, h.equipment) << "structured patient metadata";
        }
        {
            ASSERT_EQ(std::string(hdr->patientcode), h.patient_code) << "upstream structured metadata";
            ASSERT_EQ(std::string(hdr->patient_name), h.patient_name) << "upstream structured metadata";
            ASSERT_EQ(std::string(hdr->equipment), h.equipment) << "upstream structured metadata";
        }
        for (unsigned id = 0; id < 2; ++id) {
            SCOPED_TRACE(testing::Message() << "signal=" << id);
            auto& spec = reader.signals()[id];
            auto& ref = hdr->signalparam[id];
            {
                ASSERT_EQ(spec.label, h.signals[id].label) << "signal metadata";
                ASSERT_EQ(spec.unit, h.signals[id].unit) << "signal metadata";
            }
            {
                ASSERT_EQ(spec.samples_per_record, ref.smp_in_datarecord) << "signal scaling differential";
                ASSERT_EQ(spec.digital_range->min, ref.dig_min) << "signal scaling differential";
                ASSERT_EQ(spec.digital_range->max, ref.dig_max) << "signal scaling differential";
                ASSERT_EQ(spec.physical_range.min, ref.phys_min) << "signal scaling differential";
                ASSERT_EQ(spec.physical_range.max, ref.phys_max) << "signal scaling differential";
            }
            auto& s = h.signals[id];
            std::vector<std::int32_t> expected;
            for (unsigned r = 0; r < 4; ++r) {
                auto v = values(s, r);
                expected.insert(expected.end(), v.begin(), v.end());
            }
            std::vector<std::int32_t> a(expected.size());
            std::vector<int> b(expected.size());
            ASSERT_EQ(reader.read_at(id, 0, a), a.size()) << "fast read count";
            ASSERT_EQ(edfread_digital_samples(f, id, int(b.size()), b.data()), int(b.size())) << "upstream read count";
            {
                ASSERT_EQ(a, expected) << "digital differential";
                ASSERT_TRUE(std::equal(a.begin(), a.end(), b.begin())) << "digital differential";
            }
            std::vector<double> pa(a.size());
            std::vector<double> pb(a.size());
            reader.read_at(id, 0, pa);
            ASSERT_EQ(edfseek(f, id, 0, EDFSEEK_SET), 0) << "seek";
            ASSERT_EQ(edfread_physical_samples(f, id, int(pb.size()), pb.data()), int(pb.size())) << "physical count";
            for (unsigned k = 0; k < pa.size(); ++k) {
                ASSERT_NEAR(pa[k], pb[k], 1e-10) << "sample=" << k;
            }
            std::array<std::int32_t, 5> slice{};
            reader.read_at(id, s.samples_per_record - 1, slice);
            ASSERT_TRUE(std::equal(slice.begin(), slice.end(), expected.begin() + s.samples_per_record - 1))
                << "cross-record partial read";
        }
        std::array<std::size_t, 2> ids{1, 0};
        auto window = reader.read_digital(ids, {125ms, 875ms});
        for (unsigned i = 0; i < ids.size(); ++i) {
            auto& s = h.signals[ids[i]];
            std::vector<std::int32_t> expected;
            for (unsigned r = 0; r < 4; ++r) {
                auto v = values(s, r);
                expected.insert(expected.end(), v.begin(), v.end());
            }
            auto lo = static_cast<std::size_t>(std::ceil(0.25 * s.samples_per_record));
            auto hi = static_cast<std::size_t>(std::ceil(1.75 * s.samples_per_record));
            ASSERT_EQ(window[i], std::vector<std::int32_t>(expected.begin() + lo, expected.begin() + hi))
                << "mixed-rate half-open time window";
        }
        {
            ASSERT_EQ(reader.annotations().size(), 2) << "annotation count";
            ASSERT_EQ(hdr->annotations_in_file, 2) << "annotation count";
        }
        for (int i = 0; i < 2; ++i) {
            edflib_annotation_t a{};
            ASSERT_EQ(edf_get_annotation(f, i, &a), 0);
            auto& b = reader.annotations()[i];
            ASSERT_EQ(b.text, a.annotation) << "annotation text";
            ASSERT_EQ(b.onset.count(), a.onset * 100) << "annotation onset";
            ASSERT_TRUE((b.duration ? b.duration->count() == a.duration_l * 100 : a.duration_l < 0))
                << "annotation duration";
        }
        ASSERT_EQ(f_file.close(), 0);
    }
}

static void conversion_tests(const std::filesystem::path& dir, bool bdf)
{
    auto h = info(bdf);
    h.subsecond = 0ns;
    h.record_duration = 1s;
    for (auto& s : h.signals) {
        s.digital_range = DigitalRange{-100, 200};
    }
    auto f = dir / (bdf ? "physical-fast.bdf" : "physical-fast.edf");
    auto u = dir / (bdf ? "physical-upstream.bdf" : "physical-upstream.edf");
    std::vector<double> samples{-200, -100, -99.99, -1, 0, 1, 99.99, 100, 200, 0.0001};
    {
        auto w = Writer::create(f, h);
        w.write_record(samples);
        w.finish();
    }
    int handle = edfopen_file_writeonly(u.string().c_str(), bdf ? EDFLIB_FILETYPE_BDFPLUS : EDFLIB_FILETYPE_EDFPLUS, 2);
    ASSERT_GE(handle, 0) << "physical upstream create";
    UpstreamFile handle_file(handle);
    for (unsigned c = 0; c < 2; ++c) {
        auto& s = h.signals[c];
        ASSERT_EQ(edf_set_samplefrequency(handle, c, s.samples_per_record), 0);
        ASSERT_EQ(edf_set_physical_minimum(handle, c, s.physical_range.min), 0);
        ASSERT_EQ(edf_set_physical_maximum(handle, c, s.physical_range.max), 0);
        ASSERT_EQ(edf_set_digital_minimum(handle, c, s.digital_range->min), 0);
        ASSERT_EQ(edf_set_digital_maximum(handle, c, s.digital_range->max), 0);
    }
    ASSERT_EQ(edfwrite_physical_samples(handle, samples.data()), 0);
    ASSERT_EQ(edfwrite_physical_samples(handle, samples.data() + 7), 0);
    ASSERT_EQ(handle_file.close(), 0);
    Reader a(f);
    Reader b(u);
    for (unsigned c = 0; c < 2; ++c) {
        std::vector<std::int32_t> x(h.signals[c].samples_per_record);
        std::vector<std::int32_t> y(x.size());
        a.read_at(c, 0, x);
        b.read_at(c, 0, y);
        ASSERT_EQ(x, y) << "physical write clipping/truncation differential";
    }
  // Packed words preserve signed endpoints in their little-endian 16/24-bit
  // representation.
    h = info(bdf);
    auto packed = dir / (bdf ? "packed.bdf" : "packed.edf");
    std::vector<std::byte> bytes;
    unsigned width = bdf ? 3 : 2;
    for (auto& s : h.signals)
        for (auto x : values(s, 0))
            for (unsigned k = 0; k < width; ++k)
                bytes.push_back(static_cast<std::byte>((static_cast<std::uint32_t>(x) >> (8 * k)) & 255));
    {
        auto w = Writer::create(packed, h);
        for (unsigned r = 0; r < 4; ++r)
            w.write_packed_record(bytes);
        w.finish();
    }
    auto hdr = std::make_unique<edflib_hdr_t>();
    ASSERT_EQ(edfopen_file_readonly(packed.string().c_str(), hdr.get(), EDFLIB_READ_ALL_ANNOTATIONS), 0);
    UpstreamFile hdr_file(hdr->handle);
    for (unsigned c = 0; c < 2; ++c) {
        auto expected = values(h.signals[c], 0);
        std::vector<int> got(expected.size());
        ASSERT_EQ(edfread_digital_samples(hdr->handle, c, int(got.size()), got.data()), int(got.size()))
            << "packed upstream count";
        ASSERT_TRUE(std::equal(got.begin(), got.end(), expected.begin())) << "packed signed endpoints";
    }
    ASSERT_EQ(hdr_file.close(), 0);
}

static void annotation_modes(const std::filesystem::path& dir, bool bdf, std::size_t tracks, AnnotationMode mode)
{
    auto h = info(bdf);
    h.subsecond = 0ns;
    auto path = dir / (bdf ? "modes.bdf" : "modes.edf");
    {
        auto w = Writer::create(path, h, WriterOptions{.annotation_signals = tracks});
        w.add_annotation({0ns, std::nullopt, "before"});
        w.add_annotation({100ms, 0ns, "Recording ends"});
        w.add_annotation({900ms, 250ms, "after"});
        std::vector<std::int32_t> record(10);
        for (unsigned i = 0; i < 4; ++i)
            w.write_record(record);
        w.finish();
    }
    Reader reader(path, mode);
    int upstream_mode = mode == AnnotationMode::none                   ? EDFLIB_DO_NOT_READ_ANNOTATIONS
                        : mode == AnnotationMode::until_recording_ends ? EDFLIB_READ_ANNOTATIONS
                                                                       : EDFLIB_READ_ALL_ANNOTATIONS;
    auto hdr = std::make_unique<edflib_hdr_t>();
    ASSERT_EQ(edfopen_file_readonly(path.string().c_str(), hdr.get(), upstream_mode), 0);
    UpstreamFile hdr_file(hdr->handle);
    auto& annotations = reader.annotations();
    auto count = mode == AnnotationMode::none ? 0 : mode == AnnotationMode::until_recording_ends && tracks == 1 ? 2 : 3;
    {
        ASSERT_EQ(annotations.size(), static_cast<std::size_t>(count)) << "annotation mode count";
        ASSERT_EQ(hdr->annotations_in_file, count) << "annotation mode count";
    }
    for (int i = 0; i < count; ++i) {
        edflib_annotation_t a{};
        ASSERT_EQ(edf_get_annotation(hdr->handle, i, &a), 0);
        auto& b = annotations[i];
        {
            ASSERT_EQ(b.text, a.annotation) << "annotation mode content";
            ASSERT_EQ(b.onset.count(), a.onset * 100) << "annotation mode content";
        }
        ASSERT_TRUE(b.duration ? b.duration->count() == a.duration_l * 100 : a.duration_l < 0)
            << "annotation mode duration";
    }
    if (count) {
        ASSERT_TRUE(!annotations[0].duration) << "absent duration";
        if (count > 1) {
            ASSERT_TRUE(annotations[1].duration) << "explicit zero duration";
            ASSERT_EQ(annotations[1].duration->count(), 0) << "explicit zero duration";
        }
        if (count > 2) {
            ASSERT_TRUE(annotations[2].duration) << "positive duration";
            ASSERT_EQ(annotations[2].duration->count(), 250000000) << "positive duration";
        }
    }
    ASSERT_EQ(hdr_file.close(), 0);
}

static std::string unpad(std::string s)
{
    while (!s.empty() && s.back() == ' ')
        s.pop_back();
    return s;
}

static void annotation_edges(const std::filesystem::path& dir, bool bdf)
{
    auto h = info(bdf);
    h.patient_additional = "X  patient_under_score   X";
    h.recording_additional = "X  recording_under_score   X";
    for (const auto& annotations :
         std::vector<std::vector<Annotation>>{{},
                                              {{0ns, std::nullopt, ""}},
                                              {{250ms, 125ms, "first\tline\nnext\rlast"},
                                               {900ms, std::nullopt, std::string(39, 'a') + "\xc3\xa9"},
                                               {1'200ms, 0ns, std::string("hi\0end", 6)}}}) {
        for (bool upstream : {false, true}) {
            auto path = dir / (std::string(upstream ? "edges-up" : "edges-fast") + (bdf ? ".bdf" : ".edf"));
            if (upstream)
                create_upstream(path, h, bdf, annotations);
            else
                create_fast(path, h, annotations);
            auto expected = annotations;
            if (expected.size() == 3) {
                expected[0].text = "first.line.next.last";
                expected[1].text = std::string(39, 'a') + "\xc3";
                expected[2].text = "hi";
            }
            Reader reader(path);
            auto hdr = std::make_unique<edflib_hdr_t>();
            ASSERT_EQ(edfopen_file_readonly(path.string().c_str(), hdr.get(), EDFLIB_READ_ALL_ANNOTATIONS), 0);
            UpstreamFile hdr_file(hdr->handle);
            {
                {
                    ASSERT_EQ(reader.header().patient_additional, h.patient_additional)
                        << "patient free text preserves spaces, underscores and X";
                    ASSERT_EQ(unpad(hdr->patient_additional), h.patient_additional)
                        << "patient free text preserves spaces, underscores and X";
                }
                {
                    ASSERT_EQ(reader.header().recording_additional, h.recording_additional)
                        << "recording free text preserves spaces, underscores and X";
                    ASSERT_EQ(unpad(hdr->recording_additional), h.recording_additional)
                        << "recording free text preserves spaces, underscores and X";
                }
                {
                    ASSERT_EQ(reader.annotations().size(), expected.size()) << "genuine writer annotation edge count";
                    ASSERT_EQ(hdr->annotations_in_file, expected.size()) << "genuine writer annotation edge count";
                }
                for (std::size_t i = 0; i < expected.size(); ++i) {
                    edflib_annotation_t a{};
                    ASSERT_EQ(edf_get_annotation(hdr->handle, int(i), &a), 0);
                    const auto& got = reader.annotations()[i];
                    {
                        ASSERT_EQ(got.text, expected[i].text) << "genuine writer annotation edge content";
                        ASSERT_EQ(got.text, a.annotation) << "genuine writer annotation edge content";
                        ASSERT_EQ(got.onset, expected[i].onset) << "genuine writer annotation edge content";
                        ASSERT_EQ(got.onset.count(), a.onset * 100) << "genuine writer annotation edge content";
                        ASSERT_EQ(got.duration, expected[i].duration) << "genuine writer annotation edge content";
                        ASSERT_TRUE((got.duration ? got.duration->count() == a.duration_l * 100 : a.duration_l < 0))
                            << "genuine writer annotation edge content";
                    }
                }
                if (upstream) {
                    auto chained = dir / (bdf ? "chain.bdf" : "chain.edf");
                    {
                        auto w = Writer::create(chained, reader.header());
                        for (const auto& a : reader.annotations())
                            w.add_annotation(a);
                        for (std::uint64_t r = 0; r < reader.record_count(); ++r) {
                            std::vector<std::int32_t> record;
                            for (std::size_t c = 0; c < reader.signals().size(); ++c) {
                                auto n = reader.signals()[c].samples_per_record;
                                std::vector<std::int32_t> samples(n);
                                ASSERT_EQ(reader.read_at(c, r * n, samples), n) << "chain source samples";
                                record.insert(record.end(), samples.begin(), samples.end());
                            }
                            w.write_record(record);
                        }
                        w.finish();
                    }
                    Reader copy(chained);
                    auto ref = std::make_unique<edflib_hdr_t>();
                    ASSERT_EQ(edfopen_file_readonly(chained.string().c_str(), ref.get(), EDFLIB_READ_ALL_ANNOTATIONS),
                              0);
                    UpstreamFile ref_file(ref->handle);
                    {
                        {
                            ASSERT_EQ(copy.header().patient_additional, reader.header().patient_additional)
                                << "chain preserves extracted header";
                            ASSERT_EQ(unpad(ref->patient_additional), reader.header().patient_additional)
                                << "chain preserves extracted header";
                            ASSERT_EQ(copy.header().recording_additional, reader.header().recording_additional)
                                << "chain preserves extracted header";
                            ASSERT_EQ(unpad(ref->recording_additional), reader.header().recording_additional)
                                << "chain preserves extracted header";
                            ASSERT_EQ(copy.record_count(), reader.record_count()) << "chain preserves extracted header";
                            ASSERT_EQ(copy.header().record_duration, reader.header().record_duration)
                                << "chain preserves extracted header";
                            ASSERT_EQ(copy.header().subsecond, reader.header().subsecond)
                                << "chain preserves extracted header";
                        }
                        for (std::size_t c = 0; c < reader.signals().size(); ++c) {
                            std::vector<std::int32_t> source(reader.sample_count(c));
                            std::vector<int> target(source.size());
                            reader.read_at(c, 0, source);
                            {
                                ASSERT_EQ(
                                    edfread_digital_samples(ref->handle, int(c), int(target.size()), target.data()),
                                    int(target.size()))
                                    << "chain preserves extracted samples";
                                ASSERT_TRUE(std::equal(source.begin(), source.end(), target.begin()))
                                    << "chain preserves extracted samples";
                            }
                        }
                        ASSERT_EQ(ref->annotations_in_file, reader.annotations().size())
                            << "chain preserves extracted annotation count";
                        for (std::size_t i = 0; i < reader.annotations().size(); ++i) {
                            edflib_annotation_t a{};
                            ASSERT_EQ(edf_get_annotation(ref->handle, int(i), &a), 0);
                            const auto& original = reader.annotations()[i];
                            {
                                ASSERT_EQ(original.text, a.annotation) << "chain preserves extracted annotations";
                                ASSERT_EQ(original.onset.count(), a.onset * 100)
                                    << "chain preserves extracted annotations";
                                ASSERT_TRUE((original.duration ? original.duration->count() == a.duration_l * 100
                                                               : a.duration_l < 0))
                                    << "chain preserves extracted annotations";
                            }
                        }
                        ASSERT_EQ(ref_file.close(), 0);
                    }
                }
                ASSERT_EQ(hdr_file.close(), 0);
            }
        }
    }
  // Keep a genuine upstream header/data layout and replace only the first TAL
  // payload. EDFlib truncates fractional times to 100 ns and limits duration
  // text to 15 characters; fastbdf retains nanosecond precision without that
  // limit.
    auto fractional = dir / (bdf ? "fractional.bdf" : "fractional.edf");
    create_upstream(fractional, h, bdf, {});
    {
        std::fstream file(fractional, std::ios::in | std::ios::out | std::ios::binary);
        const auto width = bdf ? 3u : 2u;
        const auto record_bytes = (std::filesystem::file_size(fractional) - 1024) / 4;
        std::string payload(record_bytes - 10 * width, '\0');
        std::string tal = "+0.1234500\x14\x14";
        tal.push_back('\0');
        tal +=
            "+0.3734500999\x15"
            "0.1250000999\x14"
            "fraction\x14";
        tal.push_back('\0');
        tal +=
            "+0.5\x15"
            "123456789.1234567\x14"
            "long duration\x14";
        tal.push_back('\0');
        ASSERT_TRUE(tal.size() <= payload.size()) << "fraction fixture capacity";
        payload.replace(0, tal.size(), tal);
        file.seekp(1024 + 10 * width);
        file.write(payload.data(), payload.size());
        ASSERT_TRUE(bool(file)) << "fraction fixture patch";
    }
    {
        Reader reader(fractional);
        auto hdr = std::make_unique<edflib_hdr_t>();
        ASSERT_EQ(edfopen_file_readonly(fractional.string().c_str(), hdr.get(), EDFLIB_READ_ALL_ANNOTATIONS), 0);
        UpstreamFile hdr_file(hdr->handle);
        edflib_annotation_t a{};
        ASSERT_EQ(edf_get_annotation(hdr->handle, 0, &a), 0);
        edflib_annotation_t long_duration{};
        ASSERT_EQ(edf_get_annotation(hdr->handle, 1, &long_duration), 0);
        ASSERT_EQ(hdr_file.close(), 0);
        {
            ASSERT_EQ(reader.annotations().size(), 2) << "long fractional TAL count";
            ASSERT_EQ(hdr->annotations_in_file, 2) << "long fractional TAL count";
        }
        const auto& got = reader.annotations()[0];
        {
            ASSERT_EQ(got.text, "fraction") << "fractional TAL preserves nanosecond precision";
            ASSERT_EQ(got.text, a.annotation) << "fractional TAL preserves nanosecond precision";
            ASSERT_EQ(got.onset, 250'000'099ns) << "fractional TAL preserves nanosecond precision";
            ASSERT_EQ(got.duration, 125'000'099ns) << "fractional TAL preserves nanosecond precision";
        }
        {
            ASSERT_EQ(a.onset, 2500000) << "upstream fractional TAL truncates to 100 ns";
            ASSERT_EQ(a.duration_l, 1250000) << "upstream fractional TAL truncates to 100 ns";
        }
        ASSERT_EQ(reader.annotations()[1].duration, 123'456'789'123'456'700ns)
            << "long TAL duration preserves all fractional digits";
        ASSERT_EQ(long_duration.duration_l, 1234567891234500LL)
            << "upstream long TAL duration uses 15-character buffer";
    }
}

static void verify_external(const std::filesystem::path& path)
{
    SCOPED_TRACE(path.string());
    Reader reader(path, AnnotationMode::all);
    auto hdr = std::make_unique<edflib_hdr_t>();
    ASSERT_EQ(edfopen_file_readonly(path.string().c_str(), hdr.get(), EDFLIB_READ_ALL_ANNOTATIONS), 0);
    UpstreamFile hdr_file(hdr->handle);
    auto handle = hdr->handle;
    UpstreamFile& handle_file = hdr_file;
    {
        ASSERT_EQ(reader.signals().size(), static_cast<std::size_t>(hdr->edfsignals)) << "external signal count";
        ASSERT_EQ(reader.record_count(), static_cast<std::uint64_t>(hdr->datarecords_in_file))
            << "external record count";
        ASSERT_EQ(reader.header().record_duration.count(), hdr->datarecord_duration * 100) << "external duration";
        ASSERT_EQ(reader.header().subsecond.count(), hdr->starttime_subsecond * 100) << "external subsecond";
        std::uint64_t total = 0;
        std::vector<std::int32_t> fast(65536);
        std::vector<int> up(fast.size());
        std::vector<double> pf(fast.size());
        std::vector<double> pu(fast.size());
        for (std::size_t c = 0; c < reader.signals().size(); ++c) {
            auto n = reader.sample_count(c);
            ASSERT_EQ(n, static_cast<std::uint64_t>(hdr->signalparam[c].smp_in_file)) << "external sample count";
            total += n;
            for (std::uint64_t offset = 0; offset < n;) {
                auto count = static_cast<std::size_t>(std::min<std::uint64_t>(fast.size(), n - offset));
                ASSERT_EQ(reader.read_at(c, offset, std::span(fast).first(count)), count) << "external digital count";
                ASSERT_EQ(edfread_digital_samples(handle, c, int(count), up.data()), int(count))
                    << "external upstream count";
                ASSERT_TRUE(std::equal(fast.begin(), fast.begin() + count, up.begin())) << "external digital mismatch";
                offset += count;
            }
            ASSERT_EQ(edfseek(handle, c, 0, EDFSEEK_SET), 0) << "external seek";
            for (std::uint64_t offset = 0; offset < n;) {
                auto count = static_cast<std::size_t>(std::min<std::uint64_t>(pf.size(), n - offset));
                ASSERT_EQ(reader.read_at(c, offset, std::span(pf).first(count)), count) << "external physical count";
                ASSERT_EQ(edfread_physical_samples(handle, c, int(count), pu.data()), int(count))
                    << "external upstream physical count";
                for (std::size_t k = 0; k < count; ++k)
                    ASSERT_TRUE(std::abs(pf[k] - pu[k]) <= 1e-10 * std::max(1.0, std::abs(pu[k])))
                        << "external physical mismatch";
                offset += count;
            }
            std::cout << "signal " << c << ": " << n << " samples, " << reader.sample_rate(c) << " Hz\n";
        }
        auto& annotations = reader.annotations();
        ASSERT_EQ(annotations.size(), static_cast<std::size_t>(hdr->annotations_in_file))
            << "external annotation count";
        for (std::size_t i = 0; i < annotations.size(); ++i) {
            edflib_annotation_t a{};
            ASSERT_EQ(edf_get_annotation(handle, int(i), &a), 0);
            auto& b = annotations[i];
            {
                ASSERT_EQ(b.text, a.annotation) << "external annotation mismatch";
                ASSERT_EQ(b.onset.count(), a.onset * 100) << "external annotation mismatch";
            }
            ASSERT_TRUE(b.duration ? b.duration->count() == a.duration_l * 100 : a.duration_l < 0)
                << "external annotation duration";
        }
        std::cout << "External differential passed: bytes=" << std::filesystem::file_size(path)
                  << ", records=" << reader.record_count()
                  << ", record_duration_ns=" << reader.header().record_duration.count() << ", total_samples=" << total
                  << ", annotations=" << annotations.size() << "\n";
        ASSERT_EQ(handle_file.close(), 0);
    }
}

static void verify_writer_formats(const std::filesystem::path& dir, bool bdf)
{
    auto h = info(bdf);
    h.format = bdf ? Format::bdf : Format::edf;
    h.subsecond = 0ns;
    auto classic = dir / (bdf ? "classic.bdf" : "classic.edf");
    create_fast(classic, h, {});
    verify_external(classic);

    h = info(bdf);
    h.signals.clear();
    h.record_duration = 0ns;
    auto events = dir / (bdf ? "events.bdf" : "events.edf");
    WriterOptions options;
    options.annotation_bytes_per_signal = 600;
    auto w = Writer::create(events, h, options);
    w.add_annotation({0ns, std::nullopt, ""});
    w.add_annotation({100ns, 0ns, std::string(512, 'a')});
    w.finish();
    verify_external(events);
  // A third-party file can have descriptions larger than either writer emits.
  // The reader must consume the entire TAL but return only its first 512 bytes.
    {
        std::fstream file(events, std::ios::binary | std::ios::in | std::ios::out);
        std::string bytes((std::istreambuf_iterator<char>(file)), {});
        auto offset = bytes.find(std::string(40, 'a'));
        ASSERT_TRUE(offset != bytes.npos) << "find annotation bytes";
        auto tail = std::string(512, 'x') + "extra\x14";
        tail.push_back('\0');
        tail += "+0.5\x14next\x14";
        ASSERT_TRUE(offset + tail.size() < bytes.size()) << "annotation fixture capacity";
        file.seekp(static_cast<std::streamoff>(offset));
        file.write(tail.data(), tail.size());
        ASSERT_TRUE(bool(file)) << "write long annotation fixture";
    }
    verify_external(events);
    Reader long_reader(events);
    const auto& annotations = long_reader.annotations();
    {
        ASSERT_EQ(annotations.size(), 3) << "long description and following TAL";
        ASSERT_EQ(annotations[1].text, std::string(512, 'x')) << "long description and following TAL";
        ASSERT_EQ(annotations[2].text, "next") << "long description and following TAL";
    }
}

class Interop : public testing::TestWithParam<bool>
{
protected:
    fastbdf_test::TempDirectory directory;
};

TEST(InteropVersion, RequiresEdflib127)
{
    ASSERT_EQ(edflib_version(), 127);
}

TEST_P(Interop, WriterFormats)
{
    verify_writer_formats(directory.path(), GetParam());
}

TEST_P(Interop, AnnotationEdges)
{
    annotation_edges(directory.path(), GetParam());
}

TEST_P(Interop, PhysicalAndPackedConversion)
{
    conversion_tests(directory.path(), GetParam());
}

TEST_P(Interop, PreservesScientificCalibration)
{
    auto header = info(GetParam());
    header.signals[0].physical_range = {1.2e-6, 1.4e-6};
    header.signals[1].physical_range = {-1.2e-5, -1.4e-5};
    const auto path = directory.path() / (GetParam() ? "calibration.bdf" : "calibration.edf");
    create_fast(path, header);

    Reader reader(path);
    auto ref = std::make_unique<edflib_hdr_t>();
    ASSERT_EQ(edfopen_file_readonly(path.string().c_str(), ref.get(), EDFLIB_DO_NOT_READ_ANNOTATIONS), 0);
    UpstreamFile file(ref->handle);
    for (std::size_t id = 0; id < header.signals.size(); ++id) {
        const auto range = header.signals[id].physical_range;
        std::array<double, 2> endpoints{};
        ASSERT_EQ(reader.read_at(id, 0, endpoints), endpoints.size());
        EXPECT_EQ(endpoints[0], range.min);
        EXPECT_EQ(endpoints[1], range.max);
        EXPECT_DOUBLE_EQ(ref->signalparam[id].phys_min, range.min);
        EXPECT_DOUBLE_EQ(ref->signalparam[id].phys_max, range.max);
    }
}

TEST_P(Interop, FastbdfWriter)
{
    auto header = info(GetParam());
    auto path = directory.path() / (GetParam() ? "fast.bdf" : "fast.edf");
    ASSERT_NO_FATAL_FAILURE(create_fast(path, header));
    verify(path, header);
}

TEST_P(Interop, EdflibWriter)
{
    auto header = info(GetParam());
    auto path = directory.path() / (GetParam() ? "upstream.bdf" : "upstream.edf");
    ASSERT_NO_FATAL_FAILURE(create_upstream(path, header, GetParam()));
    verify(path, header);
}

INSTANTIATE_TEST_SUITE_P(Formats, Interop, testing::Bool(),
                         [](const testing::TestParamInfo<bool>& parameter) { return parameter.param ? "BDF" : "EDF"; });

class AnnotationModes : public testing::TestWithParam<std::tuple<bool, std::size_t, AnnotationMode>>
{
protected:
    fastbdf_test::TempDirectory directory;
};

TEST_P(AnnotationModes, MatchesEdflib)
{
    const auto bdf = std::get<0>(GetParam());
    const auto tracks = std::get<1>(GetParam());
    const auto mode = std::get<2>(GetParam());
    annotation_modes(directory.path(), bdf, tracks, mode);
}

INSTANTIATE_TEST_SUITE_P(FormatsAndTracks, AnnotationModes,
                         testing::Combine(testing::Bool(), testing::Values(std::size_t{1}, std::size_t{2}),
                                          testing::Values(AnnotationMode::none, AnnotationMode::lazy,
                                                          AnnotationMode::all, AnnotationMode::until_recording_ends)),
                         [](const testing::TestParamInfo<AnnotationModes::ParamType>& parameter) {
                             const auto bdf = std::get<0>(parameter.param);
                             const auto tracks = std::get<1>(parameter.param);
                             const auto mode = std::get<2>(parameter.param);
                             const char* name = mode == AnnotationMode::none   ? "None"
                                                : mode == AnnotationMode::lazy ? "Lazy"
                                                : mode == AnnotationMode::all  ? "All"
                                                                               : "UntilRecordingEnds";
                             return std::string(bdf ? "BDF" : "EDF") + "Tracks" + std::to_string(tracks) + name;
                         });
static std::vector<std::filesystem::path> external_files;

TEST(InteropExternal, MatchesEdflib)
{
    if (external_files.empty()) GTEST_SKIP() << "Pass an EDF/BDF path or set FASTBDF_INTEROP_FILE";
    for (const auto& path : external_files) {
        SCOPED_TRACE(path.string());
        ASSERT_NO_FATAL_FAILURE(verify_external(path));
    }
}

int main(int argc, char** argv)
{
    testing::InitGoogleTest(&argc, argv);
    if (argc > 1) {
        external_files.assign(argv + 1, argv + argc);
        GTEST_FLAG_SET(filter, "InteropExternal.MatchesEdflib");
    }
    else if (const char* path = std::getenv("FASTBDF_INTEROP_FILE"); path && *path) {
        external_files.emplace_back(path);
    }
    return RUN_ALL_TESTS();
}
