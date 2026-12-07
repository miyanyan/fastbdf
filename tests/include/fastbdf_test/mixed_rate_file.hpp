#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <vector>

#include <fastbdf/fastbdf.hpp>

namespace fastbdf_test
{
inline void write_mixed_rate_file(const std::filesystem::path& path, fastbdf::Format format)
{
    using namespace std::chrono_literals;
    fastbdf::RecordingInfo info;
    info.format = format;
    info.start = std::chrono::local_days{std::chrono::year{2000} / 1 / 1};
    info.record_duration = 500ms;
    info.add_signal({.label = "channel0", .unit = "uV", .physical_range = {-100, 100}, .samples_per_record = 16});
    info.add_signal({.label = "channel1", .unit = "V", .physical_range = {-0.1, 0.1}, .samples_per_record = 7});

    auto writer = fastbdf::Writer::create(path, info);
    if (format == fastbdf::Format::edf_plus || format == fastbdf::Format::bdf_plus) {
        writer.add_annotation({250ms, 125ms, "event \xce\xb1"});
        writer.add_annotation({1'250ms, {}, "end"});
    }

    for (int record = 0; record < 4; ++record) {
        std::vector<std::int32_t> values;
        for (const auto& signal : writer.info().signals) {
            for (unsigned i = 0; i < signal.samples_per_record; ++i) {
                if (i % 5 == 0)
                    values.push_back(signal.digital_range->min);
                else if (i % 5 == 1)
                    values.push_back(signal.digital_range->max);
                else
                    values.push_back(record * 31 + static_cast<int>(i) - 40);
            }
        }
        writer.write_record(values);
    }
    writer.finish();
}
} // namespace fastbdf_test
