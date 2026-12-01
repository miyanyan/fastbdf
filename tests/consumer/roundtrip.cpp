#ifdef _WIN32
#    include <windows.h>
#endif
#include <array>
#include <cstdint>

#include <fastbdf/fastbdf.hpp>

int main()
{
    fastbdf::RecordingInfo info{.format = fastbdf::Format::bdf_plus};
    info.add_signal({.label = "EEG", .unit = "uV", .samples_per_record = 3});
    auto writer = fastbdf::Writer::create("consumer.bdf", info);
    const std::array<std::int32_t, 3> samples{-8388608, 0, 8388607};
    writer.write_record(samples);
    writer.finish();

    fastbdf::Reader reader("consumer.bdf");
    std::array<std::int32_t, 3> result{};
    const auto count = reader.read_at(reader.select_unique("EEG"), 0, result);
    return count == samples.size() && result == samples ? 0 : 1;
}
