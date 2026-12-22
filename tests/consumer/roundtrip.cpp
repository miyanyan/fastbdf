#ifdef _WIN32
#    include <windows.h>
#endif
#include <array>
#include <cstdint>

#include <fastbdf/fastbdf.hpp>

int main()
{
    fastbdf::RecordingInfo info{.format = fastbdf::Format::bdf_plus};
    info.add_signal({.label = "EEG", .unit = "uV", .sample_rate_hz = 3});
    auto writer = fastbdf::Writer::create("consumer.bdf", info);
    const std::array<std::int32_t, 3> samples{-8388608, 0, 8388607};
    writer.write_record(samples);
    writer.close();

    fastbdf::write("complete.bdf", samples, 3, {.labels = {"EEG"}});
    fastbdf::Reader complete("complete.bdf");
    std::array<std::int32_t, 3> codes{};
    if (complete.read_digital_at(complete.select_unique("EEG"), 0, codes) != samples.size() || codes != samples)
        return 1;

    fastbdf::Reader reader("consumer.bdf");
    std::array<std::int32_t, 3> result{};
    const auto count = reader.read_digital_at(reader.select_unique("EEG"), 0, result);
    return count == samples.size() && result == samples ? 0 : 1;
}
