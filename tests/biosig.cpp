#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <type_traits>
#include <vector>

#include <biosig.h>
#include <gtest/gtest.h>

#include <fastbdf/fastbdf.hpp>
#include <fastbdf_dev/temp_directory.hpp>
#include <fastbdf_test/mixed_rate_file.hpp>

namespace
{
void close_biosig(HDRTYPE* header)
{
    sclose(header);
    destructHDR(header);
}

template<class Sample>
void compare_samples(HDRTYPE* peer, const fastbdf::Reader& reader)
{
    constexpr bool digital = std::is_same_v<Sample, std::int32_t>;
    SCOPED_TRACE(digital ? "digital codes" : "physical values");
    if constexpr (digital)
        biosig_set_flag(peer, BIOSIG_FLAG_UCAL);
    else
        biosig_reset_flag(peer, BIOSIG_FLAG_UCAL);

    const auto records = reader.record_count();
    ASSERT_EQ(sread(nullptr, 0, records, peer), records);
    ASSERT_EQ(biosig_check_error(peer), 0);
    ASSERT_NE(peer->data.block, nullptr);
    const auto rows = peer->data.size[0];
    ASSERT_EQ(rows, biosig_get_number_of_samples(peer));
    ASSERT_EQ(peer->data.size[1], reader.signals().size());

    for (std::size_t channel = 0; channel < reader.signals().size(); ++channel) {
        SCOPED_TRACE(channel);
        const auto count = reader.sample_count(channel);
        ASSERT_GT(count, 0u);
        ASSERT_GE(rows, count);
        ASSERT_EQ(rows % count, 0u);
        const auto stride = rows / count;
        ASSERT_DOUBLE_EQ(biosig_get_samplerate(peer) / stride, reader.sample_rate(channel));

        std::vector<Sample> expected(count);
        if constexpr (digital) {
            ASSERT_EQ(reader.read_digital_at(channel, 0, expected), count);
        }
        else {
            ASSERT_EQ(reader.read_physical_at(channel, 0, expected), count);
        }
        for (std::size_t i = 0; i < count; ++i) {
            const double value = peer->data.block[channel * rows + i * stride];
            if constexpr (digital)
                ASSERT_EQ(value, expected[i]) << "sample " << i;
            else
                ASSERT_NEAR(value, expected[i], 1e-13 + 2e-12 * std::abs(expected[i])) << "sample " << i;
        }
    }
}

class BioSigRead : public testing::TestWithParam<fastbdf::Format>
{
};

TEST_P(BioSigRead, MixedRateWaveformsAndEvents)
{
    using fastbdf::Format;
    const auto format = GetParam();
    fastbdf_dev::TempDirectory temporary;
    const auto path =
        temporary.path() / (format == Format::bdf || format == Format::bdf_plus ? "test.bdf" : "test.edf");
    fastbdf_test::write_mixed_rate_file(path, format);

    fastbdf::Reader reader(path);
    std::unique_ptr<HDRTYPE, decltype(&close_biosig)> peer(sopen(path.string().c_str(), "r", nullptr), close_biosig);
    ASSERT_NE(peer, nullptr);
    ASSERT_EQ(biosig_check_error(peer.get()), 0);
    ASSERT_EQ(biosig_get_number_of_records(peer.get()), reader.record_count());
    ASSERT_EQ(biosig_get_number_of_channels(peer.get()), reader.signals().size());
    for (std::size_t i = 0; i < reader.signals().size(); ++i) {
        auto* channel = biosig_get_channel(peer.get(), i);
        ASSERT_NE(channel, nullptr);
        EXPECT_STREQ(biosig_channel_get_label(channel), reader.signals()[i].label.c_str());
        EXPECT_DOUBLE_EQ(biosig_get_channel_samplerate(peer.get(), i), reader.sample_rate(i));
    }

    // Keep endpoint codes and request one column per channel on the BioSig time grid.
    biosig_reset_flag(peer.get(), BIOSIG_FLAG_OVERFLOWDETECTION | BIOSIG_FLAG_ROW_BASED_CHANNELS);
    compare_samples<std::int32_t>(peer.get(), reader);
    compare_samples<double>(peer.get(), reader);

    const auto& events = reader.annotations();
    ASSERT_EQ(biosig_get_number_of_events(peer.get()), events.size());
    for (std::size_t i = 0; i < events.size(); ++i) {
        std::uint32_t onset = 0, duration = 0;
        const char* description = nullptr;
        ASSERT_EQ(biosig_get_nth_event(peer.get(), i, nullptr, &onset, nullptr, &duration, nullptr, &description), 0);
        EXPECT_STREQ(description, events[i].text.c_str());
        const auto rate = biosig_get_eventtable_samplerate(peer.get());
        ASSERT_GT(rate, 0.0);
        EXPECT_DOUBLE_EQ(onset / rate, std::chrono::duration<double>(events[i].onset).count());
        const auto seconds = std::chrono::duration<double>(events[i].duration.value_or(std::chrono::nanoseconds{}));
        EXPECT_DOUBLE_EQ(duration / rate, seconds.count());
    }
}

INSTANTIATE_TEST_SUITE_P(ContinuousFormats, BioSigRead,
                         testing::Values(fastbdf::Format::edf, fastbdf::Format::bdf, fastbdf::Format::edf_plus,
                                         fastbdf::Format::bdf_plus));
} // namespace
