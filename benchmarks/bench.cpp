#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <memory>
#include <numeric>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#    ifndef NOMINMAX
#        define NOMINMAX
#    endif
#    include <windows.h>

#    include <psapi.h>
#endif

#include <benchmark/benchmark.h>
#include <edflib.h>

#include <fastbdf/detail/sample_codec.hpp>
#include <fastbdf/fastbdf.hpp>
#include <fastbdf_test/temp_directory.hpp>

namespace
{
using Clock = std::chrono::steady_clock;
constexpr unsigned channels = 16;
constexpr unsigned spr = 1024;
constexpr unsigned windows = 512;

void check(bool value)
{
    if (!value) throw std::runtime_error("benchmark I/O or sample verification failed");
}

struct EdfReader
{
    std::unique_ptr<edflib_hdr_t> header = std::make_unique<edflib_hdr_t>();

    explicit EdfReader(const std::filesystem::path& path)
    {
        check(edfopen_file_readonly(path.string().c_str(), header.get(), EDFLIB_DO_NOT_READ_ANNOTATIONS) == 0);
    }

    ~EdfReader() { edfclose_file(header->handle); }

    void read(unsigned channel, std::size_t offset, std::span<std::int32_t> out)
    {
        check(edfseek(header->handle, channel, offset, EDFSEEK_SET) == static_cast<long long>(offset));
        check(edfread_digital_samples(header->handle, channel, static_cast<int>(out.size()), out.data()) ==
              static_cast<int>(out.size()));
    }
};

struct Dataset
{
    std::filesystem::path path = std::filesystem::temp_directory_path() /
                                 ("fastbdf-bench-" + std::to_string(Clock::now().time_since_epoch().count()) + ".bdf");
    fastbdf::RecordingInfo info;
    std::vector<std::int32_t> record = std::vector<std::int32_t>(channels * spr);
    unsigned records;

    explicit Dataset(unsigned count)
        : records(count)
    {
        info.format = fastbdf::Format::bdf_plus;
        info.start = std::chrono::local_days{std::chrono::year{2024} / 1 / 1};
        for (unsigned c = 0; c < channels; ++c) {
            fastbdf::SignalSpec signal;
            signal.label = "ch" + std::to_string(c);
            signal.samples_per_record = spr;
            signal.digital_range = fastbdf::DigitalRange{-8388608, 8388607};
            info.signals.push_back(signal);
        }

        for (unsigned i = 0; i < record.size(); ++i)
            record[i] = int(i) - 8192;
    }

    ~Dataset()
    {
        // All readers are destroyed before this object, including on Windows.
        std::error_code error;
        std::filesystem::remove(path, error);
    }

    void write(bool fast)
    {
        if (fast) {
            auto writer = fastbdf::Writer::create(path, info);
            for (unsigned r = 0; r < records; ++r)
                writer.write_record(record);
            writer.finish();
        }
        else {
            const auto handle = edfopen_file_writeonly(path.string().c_str(), EDFLIB_FILETYPE_BDFPLUS, channels);
            check(handle >= 0);
            try {
                for (unsigned c = 0; c < channels; ++c) {
                    const auto& signal = info.signals[c];
                    check(edf_set_samplefrequency(handle, c, spr) == 0);
                    check(edf_set_digital_minimum(handle, c, signal.digital_range->min) == 0);
                    check(edf_set_digital_maximum(handle, c, signal.digital_range->max) == 0);
                    check(edf_set_physical_minimum(handle, c, signal.physical_range.min) == 0);
                    check(edf_set_physical_maximum(handle, c, signal.physical_range.max) == 0);
                    check(edf_set_label(handle, c, signal.label.c_str()) == 0);
                }
                for (unsigned r = 0; r < records; ++r)
                    check(edf_blockwrite_digital_samples(handle, record.data()) == 0);
            }
            catch (...) {
                edfclose_file(handle);
                throw;
            }
            check(edfclose_file(handle) == 0);
        }
    }

    void verify(std::span<const std::int32_t> samples, unsigned channel, std::size_t offset = 0) const
    {
        for (std::size_t i = 0; i < samples.size(); ++i)
            check(samples[i] == record[channel * spr + (offset + i) % spr]);
    }

    void verify_file() const
    {
        EdfReader reader(path);
        check(reader.header->datarecords_in_file == records);
        check(reader.header->edfsignals == channels);
        std::vector<std::int32_t> out(std::size_t(records) * spr);
        for (unsigned c = 0; c < channels; ++c) {
            reader.read(c, 0, out);
            verify(out, c);
        }
    }
};

double p95(std::vector<double> values)
{
    std::sort(values.begin(), values.end());
    return values[static_cast<std::size_t>(std::ceil(values.size() * .95)) - 1];
}

template<bool Fast>
void Write(benchmark::State& state)
{
    try {
        Dataset data(static_cast<unsigned>(state.range(0)));
        for (auto _ : state) {
            data.write(Fast);
            state.PauseTiming();
            data.verify_file();
            state.ResumeTiming();
        }
        state.SetBytesProcessed(state.iterations() * data.records * std::int64_t(channels) * spr * 3);
    }
    catch (const std::exception& error) {
        state.SkipWithError(error.what());
    }
}

enum class Work
{
    Single,
    All,
    Window,
    Random,
    RequestP95,
    FirstScreenP95
};

template<bool Fast, Work Kind>
void Read(benchmark::State& state)
{
    try {
        Dataset data(static_cast<unsigned>(state.range(0)));
        data.write(true);
        const auto total = std::size_t(data.records) * spr;
        const auto screen = std::min(total, std::size_t(spr) * 10);
        std::unique_ptr<fastbdf::Reader> fast;
        std::unique_ptr<EdfReader> edf;
        if constexpr (Kind != Work::FirstScreenP95) {
            if constexpr (Fast)
                fast = std::make_unique<fastbdf::Reader>(data.path, fastbdf::AnnotationMode::none);
            else
                edf = std::make_unique<EdfReader>(data.path);
        }

        std::vector<std::int32_t> out;
        if constexpr (Kind == Work::Single || Kind == Work::All) out.resize(total);
        std::array<std::size_t, channels> ids{};
        std::iota(ids.begin(), ids.end(), 0);
        std::array<std::array<std::int32_t, 64>, windows> random_samples{};
        std::array<double, windows> request_seconds{};
        std::vector<double> latencies;
        std::int64_t checksum = 0;

        auto read = [&](unsigned c, std::size_t offset, std::span<std::int32_t> samples) {
            if constexpr (Fast)
                check(fast->read_at(c, offset, samples) == samples.size());
            else
                edf->read(c, offset, samples);
        };

        for (auto _ : state) {
            checksum = 0;
            if constexpr (Kind == Work::FirstScreenP95) {
                const auto begin = Clock::now();
                std::vector<std::int32_t> samples(channels * screen);
                {
                    if constexpr (Fast) {
                        fastbdf::Reader first(data.path, fastbdf::AnnotationMode::none);
                        for (unsigned c = 0; c < channels; ++c)
                            check(first.read_at(c, 0, std::span(samples).subspan(c * screen, screen)) == screen);
                    }
                    else {
                        EdfReader first(data.path);
                        for (unsigned c = 0; c < channels; ++c)
                            first.read(c, 0, std::span(samples).subspan(c * screen, screen));
                    }
                }
                const auto elapsed = std::chrono::duration<double>(Clock::now() - begin).count();
                state.PauseTiming();
                latencies.push_back(elapsed);
                checksum += std::accumulate(samples.begin(), samples.end(), std::int64_t{});
                for (unsigned c = 0; c < channels; ++c)
                    data.verify(std::span(samples).subspan(c * screen, screen), c);
                state.ResumeTiming();
            }
            else if constexpr (Kind == Work::Random || Kind == Work::RequestP95) {
                for (unsigned i = 0; i < windows; ++i) {
                    const auto offset = std::uint64_t(i * 2654435761u) % (total - 64);
                    auto& samples = random_samples[i];
                    if constexpr (Kind == Work::RequestP95) {
                        const auto begin = Clock::now();
                        read(i % channels, offset, samples);
                        request_seconds[i] = std::chrono::duration<double>(Clock::now() - begin).count();
                    }
                    else {
                        read(i % channels, offset, samples);
                    }
                    checksum += std::accumulate(samples.begin(), samples.end(), std::int64_t{});
                }
                state.PauseTiming();
                for (unsigned i = 0; i < windows; ++i) {
                    const auto offset = std::uint64_t(i * 2654435761u) % (total - 64);
                    data.verify(random_samples[i], i % channels, offset);
                }
                if constexpr (Kind == Work::RequestP95)
                    latencies.insert(latencies.end(), request_seconds.begin(), request_seconds.end());
                state.ResumeTiming();
            }
            else if constexpr (Kind == Work::Window && Fast) {
                std::vector<std::vector<std::int32_t>> samples;
                fast->read_digital_into(ids, {{}, std::chrono::seconds{data.records}}, samples);
                for (const auto& channel : samples)
                    checksum += std::accumulate(channel.begin(), channel.end(), std::int64_t{});
                state.PauseTiming();
                check(samples.size() == channels);
                for (unsigned c = 0; c < channels; ++c) {
                    check(samples[c].size() == total);
                    data.verify(samples[c], c);
                }
                state.ResumeTiming();
            }
            else {
                constexpr unsigned count = Kind == Work::Single ? 1 : channels;
                // The EDFlib window baseline also includes result allocation.
                std::vector<std::vector<std::int32_t>> result;
                if constexpr (Kind == Work::Window) {
                    result.resize(channels);
                    for (auto& channel : result)
                        channel.resize(total);
                }
                for (unsigned c = 0; c < count; ++c) {
                    std::span<std::int32_t> samples = out;
                    if constexpr (Kind == Work::Window) samples = result[c];
                    read(c, 0, samples);
                    checksum += std::accumulate(samples.begin(), samples.end(), std::int64_t{});
                    state.PauseTiming();
                    data.verify(samples, c);
                    state.ResumeTiming();
                }
            }
            benchmark::DoNotOptimize(checksum);
        }

        if constexpr (Kind == Work::RequestP95 || Kind == Work::FirstScreenP95)
            if (!latencies.empty()) state.counters["request_p95_us"] = p95(std::move(latencies)) * 1e6;
        const auto bytes = Kind == Work::Random || Kind == Work::RequestP95 ? windows * 64LL * 3
                           : Kind == Work::FirstScreenP95
                               ? channels * std::int64_t(screen) * 3
                               : (Kind == Work::Single ? 1 : channels) * std::int64_t(total) * 3;
        state.SetBytesProcessed(state.iterations() * bytes);
        state.counters["checksum"] = static_cast<double>(checksum);
    }
    catch (const std::exception& error) {
        state.SkipWithError(error.what());
    }
}

void register_pair(std::string workload, unsigned records, void (*fast)(benchmark::State&),
                   void (*upstream)(benchmark::State&), unsigned iterations = 0)
{
    const auto register_case = [&](const std::string& name, auto run) {
        auto* entry = benchmark::RegisterBenchmark(name.c_str(), run)->Arg(records)->UseRealTime();
        if (iterations) entry->Iterations(iterations);
    };
    register_case("fastbdf/" + workload, fast);
    register_case("EDFlib/" + workload, upstream);
}

template<std::size_t Width, class Sample>
void DecodeSamples(benchmark::State& state)
{
    const auto count = static_cast<std::size_t>(state.range(0));
    std::vector<unsigned char> packed(count * Width);
    std::uint32_t seed = 2026;
    for (auto& byte : packed) {
        seed = seed * 1664525u + 1013904223u;
        byte = static_cast<unsigned char>(seed >> 24);
    }
    const int limit = 1 << (8 * Width - 1);
    fastbdf::SignalSpec signal{.physical_range = {-100, 100},
                               .digital_range = fastbdf::DigitalRange{-limit, limit - 1}};
    std::vector<Sample> output(count);
    // Keep input and calibration opaque, as they are when loaded from an actual file.
    benchmark::DoNotOptimize(packed.data());
    benchmark::DoNotOptimize(&signal);

    for (auto _ : state) {
        fastbdf::detail::decode<Width>(packed.data(), std::span(output), signal);
        benchmark::DoNotOptimize(output.data());
        benchmark::ClobberMemory();
    }
    state.SetItemsProcessed(state.iterations() * count);
}

void ShortReadAcrossRecords(benchmark::State& state)
{
    fastbdf_test::TempDirectory directory;
    const auto path = directory.path() / "boundary.edf";
    const auto samples = static_cast<std::uint32_t>(state.range(0));
    fastbdf::RecordingInfo info{.format = state.range(1) ? fastbdf::Format::edf_plus : fastbdf::Format::edf};
    info.add_signal({.label = "EEG", .samples_per_record = samples});
    auto writer = fastbdf::Writer::create(path, info);
    writer.write_record(std::vector<std::int16_t>(samples, 1));
    writer.write_record(std::vector<std::int16_t>(samples, 2));
    writer.finish();

    fastbdf::Reader reader(path);
    std::array<std::int32_t, 64> out{};
    for (auto _ : state) {
        check(reader.read_at(0, samples - 32, out) == out.size());
        benchmark::DoNotOptimize(out.data());
        benchmark::ClobberMemory();
    }
    for (std::size_t i = 0; i < out.size(); ++i)
        check(out[i] == (i < 32 ? 1 : 2));
}
} // namespace

int main(int argc, char** argv)
{
    benchmark::Initialize(&argc, argv);
    unsigned records = 1000;
    if (argc == 2) {
        const std::string_view text = argv[1];
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), records);
        if (error != std::errc{} || end != text.data() + text.size() || records < 4 ||
            records > std::numeric_limits<int>::max() / spr) {
            std::cerr << "Expected a record count >= 4 that fits the EDFlib sample-count API\n";
            return 1;
        }
    }
    else if (benchmark::ReportUnrecognizedArguments(argc, argv)) {
        return 1;
    }
    register_pair("write", records, Write<true>, Write<false>);
    benchmark::RegisterBenchmark("decode/edf_physical", DecodeSamples<2, double>)->Arg(1024);
    benchmark::RegisterBenchmark("decode/bdf_physical", DecodeSamples<3, double>)->Arg(1024);
    benchmark::RegisterBenchmark("decode/edf_digital", DecodeSamples<2, std::int32_t>)->Arg(1024);
    benchmark::RegisterBenchmark("decode/bdf_digital", DecodeSamples<3, std::int32_t>)->Arg(1024);
    register_pair("scan_single", records, Read<true, Work::Single>, Read<false, Work::Single>);
    register_pair("scan_all", records, Read<true, Work::All>, Read<false, Work::All>);
    register_pair("full_window", records, Read<true, Work::Window>, Read<false, Work::Window>);
    register_pair("random_windows", records, Read<true, Work::Random>, Read<false, Work::Random>);
    register_pair("random_request_p95", records, Read<true, Work::RequestP95>, Read<false, Work::RequestP95>);
    register_pair("first_screen_p95", records, Read<true, Work::FirstScreenP95>, Read<false, Work::FirstScreenP95>, 40);
    benchmark::RegisterBenchmark("fastbdf/short_read_across_records", ShortReadAcrossRecords)
        ->ArgsProduct({{4096, 524288}, {0, 1}})
        ->ArgNames({"samples_per_record", "plus"})
        ->UseRealTime();
    benchmark::RunSpecifiedBenchmarks();
    benchmark::Shutdown();
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS memory{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory)))
        std::cerr << "Peak working set (whole benchmark process): " << memory.PeakWorkingSetSize / 1048576.0
                  << " MiB\n";
#endif
}
