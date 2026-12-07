#include <chrono>
#include <fstream>
#include <iostream>
#include <numeric>
#include <vector>

#include <benchmark/benchmark.h>

#include <fastbdf/fastbdf.hpp>

int main(int argc, char** argv)
{
    try {
        if (argc < 5) throw std::runtime_error("usage: fastbdf_mne_bench edf|bdf fixture output records");
        const bool bdf = std::string(argv[1]) == "bdf";
        if (!bdf && std::string(argv[1]) != "edf") throw std::runtime_error("format must be edf or bdf");
        constexpr unsigned channels = 16;
        constexpr unsigned rate = 512;
        const auto record_text = std::string(argv[4]);
        std::size_t consumed = 0;
        const auto parsed_records = std::stoul(record_text, &consumed);
        if (consumed != record_text.size() || parsed_records < 1 || parsed_records > 4096)
            throw std::runtime_error("records must be in [1, 4096]");
        const auto records = static_cast<unsigned>(parsed_records);

        fastbdf::RecordingInfo info;
        info.format = bdf ? fastbdf::Format::bdf_plus : fastbdf::Format::edf_plus;
        info.start = std::chrono::local_days{std::chrono::year{2024} / 1 / 1};
        for (unsigned c = 0; c < channels; ++c) {
            info.add_signal({.label = "EEG " + std::to_string(c),
                             .unit = "uV",
                             .physical_range = {-200, 300},
                             .samples_per_record = rate});
        }
        {
            auto writer = fastbdf::Writer::create(argv[2], info);
            std::vector<std::int32_t> data(channels * rate);
            const std::uint64_t span = bdf ? 16777216 : 65536;
            const std::int32_t low = bdf ? -8388608 : -32768;
            for (unsigned r = 0; r < records; ++r) {
                for (unsigned c = 0; c < channels; ++c)
                    for (unsigned i = 0; i < rate; ++i)
                        data[c * rate + i] =
                            low + static_cast<std::int32_t>(((std::uint64_t(r) * rate + i) * 7919 + c * 104729) % span);
                writer.write_record(data);
            }
            writer.finish();
        }

        std::vector<std::size_t> ids(channels);
        std::iota(ids.begin(), ids.end(), 0);
        auto read_volts = [&] {
            fastbdf::Reader reader(argv[2], fastbdf::AnnotationMode::all);
            auto samples = reader.read_physical(ids, {{}, std::chrono::seconds{records}});
            for (auto& channel : samples)
                for (auto& value : channel)
                    value *= 1e-6;
            return samples;
        };

        auto output = read_volts(); // Warm the cache before the measured reads.
        auto measure = [&](benchmark::State& state) {
            output.clear();
            for (auto _ : state)
                output = read_volts();
            state.counters["channels"] = channels;
            state.counters["samples_per_channel"] = records * rate;
        };
        benchmark::RegisterBenchmark("fastbdf/full_physical_window", measure)
            ->UseRealTime()
            ->Iterations(1)
            ->Repetitions(5)
            ->Unit(benchmark::kMillisecond);

        // Only forward Google Benchmark options after the four fixture arguments.
        std::vector<char*> options{argv[0]};
        options.insert(options.end(), argv + 5, argv + argc);
        auto count = static_cast<int>(options.size());
        options.push_back(nullptr);
        benchmark::Initialize(&count, options.data());
        if (benchmark::ReportUnrecognizedArguments(count, options.data())) return 1;
        benchmark::RunSpecifiedBenchmarks();
        benchmark::Shutdown();

        // Export the final measured output for the independent MNE comparison.
        std::ofstream binary(argv[3], std::ios::binary);
        for (const auto& channel : output) {
            if (channel.size() != rate * records) throw std::runtime_error("unexpected output length");
            binary.write(reinterpret_cast<const char*>(channel.data()),
                         static_cast<std::streamsize>(channel.size() * sizeof(double)));
        }
        binary.close();
        if (!binary) throw std::runtime_error("output write failed");
    }
    catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
