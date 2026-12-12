#include <array>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <optional>
#include <vector>

#include <fastbdf/fastbdf.hpp>

int main()
{
    using namespace std::chrono_literals;
    fastbdf::RecordingInfo info{.format = fastbdf::Format::bdf_plus};
    info.record_duration = 1s;
    info.add_signal({.label = "EEG", .unit = "uV", .samples_per_record = 4});
    info.add_signal({.label = "Temp", .unit = "C", .samples_per_record = 1});

    auto writer = fastbdf::Writer::create("example.bdf", info);
    writer.write_record(std::array<std::int32_t, 5>{-200, 0, 200, 400, 20});
    writer.add_annotation({250ms, std::nullopt, "stimulus"});
    writer.finish();

    fastbdf::Reader reader("example.bdf");
    auto ids = reader.select_unique({"EEG", "Temp"});
    std::vector<std::vector<double>> rows;
    reader.read_physical_into(ids, {0s, 1s}, rows);
    const auto& event = reader.annotations().at(0);
    std::cout << rows.at(0).size() << " EEG samples, " << rows.at(1).size() << " temperature sample, " << event.text
              << '\n';
    return rows[0].size() == 4 && rows[1].size() == 1 && event.text == "stimulus" ? 0 : 1;
}
