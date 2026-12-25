// One complete operation per Google Benchmark repetition. Only the state
// loop is timed. Reference data and output checks stay outside that loop.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <numeric>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#    ifndef NOMINMAX
#        define NOMINMAX
#    endif
#    include <windows.h>
#else
#    include <fcntl.h>
#    include <sys/mman.h>
#    include <unistd.h>
#endif

#include <benchmark/benchmark.h>

#include <fastbdf/fastbdf.hpp>

#include "peers.h"

namespace
{
using namespace std::chrono;

void require(bool ok)
{
    if (!ok) throw std::runtime_error("invalid fixture or benchmark output");
}

template<class T>
std::vector<T> load(const std::string& path, size_t count)
{
    std::vector<T> values(count);
    std::ifstream stream(path, std::ios::binary);
    if (!stream.read(reinterpret_cast<char*>(values.data()), count * sizeof(T)) || stream.peek() != EOF)
        throw std::runtime_error("unexpected input size for " + path);
    return values;
}

// Match NumPy's copy-on-write mapping. Every writer reads the same file-backed
// pages, including peers that require a non-const pointer for their inputs.
auto map_samples(const char* path, size_t count)
{
    const auto bytes = count * sizeof(double);
    require(std::filesystem::file_size(path) == bytes);
#ifdef _WIN32
    const auto file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    require(file != INVALID_HANDLE_VALUE);
    const auto mapping = CreateFileMappingW(file, nullptr, PAGE_WRITECOPY, 0, 0, nullptr);
    CloseHandle(file);
    require(mapping != nullptr);
    auto ptr = MapViewOfFile(mapping, FILE_MAP_COPY, 0, 0, bytes);
    CloseHandle(mapping);
    require(ptr != nullptr);
    auto unmap = [](double* data) { UnmapViewOfFile(data); };
#else
    const auto fd = ::open(path, O_RDONLY | O_CLOEXEC);
    require(fd >= 0);
    auto ptr = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
    ::close(fd);
    require(ptr != MAP_FAILED);
    auto unmap = [bytes](double* data) { ::munmap(data, bytes); };
#endif
    std::unique_ptr<double[], decltype(unmap)> samples(static_cast<double*>(ptr), unmap);
    // Fault in the input pages before the warm-up.
    require(std::all_of(samples.get(), samples.get() + count, [](double x) { return std::isfinite(x); }));
    return samples;
}

struct Request
{
    int channel, start;
};

struct Fixture
{
    int channels, rate, records;
    std::vector<Request> requests;
    std::span<double> data;
    std::vector<std::span<const double>> rows;
    std::vector<std::span<const double>> blocks;
};

void write_fast(const char* path, bool bdf, const Fixture& input, bool by_record, bool clamp)
{
    fastbdf::RecordingInfo info{.format = bdf ? fastbdf::Format::bdf : fastbdf::Format::edf,
                                .record_duration = std::chrono::seconds{1}};
    for (int ch = 0; ch < input.channels; ++ch) {
        char label[16];
        std::snprintf(label, sizeof(label), "EEG %02d", ch);
        info.add_signal({.label = label,
                         .unit = "uV",
                         .physical_range = {-100, 100},
                         .sample_rate_hz = static_cast<double>(input.rate)});
    }
    auto policy = clamp ? fastbdf::NonFinitePolicy::clamp : fastbdf::NonFinitePolicy::reject;
    auto writer = fastbdf::Writer::create(path, info, {.non_finite = policy});
    if (by_record) {
        for (auto block : input.blocks)
            writer.write_physical_record(block);
    }
    else
        writer.write_physical(input.rows);
    writer.close();
}

void annotations(fastbdf::Reader& file, std::span<event> out)
{
    const auto& events = file.annotations();
    require(events.size() == out.size());
    auto dest = out.data();
    for (const auto& event : events) {
        require(event.text.size() < sizeof(dest->label));
        dest->onset = std::chrono::duration<double>(event.onset).count();
        dest->duration = event.duration ? std::chrono::duration<double>(*event.duration).count() : -1;
        std::memcpy(dest->label, event.text.c_str(), event.text.size() + 1);
        ++dest;
    }
}

struct Reference
{
    std::string format;
    std::vector<double> samples;
    std::vector<int32_t> codes;
};

struct Buffers
{
    std::vector<double> matrix;
    std::vector<float> narrow;
    std::vector<size_t> ids;
    std::vector<event> items;
    std::vector<std::array<int32_t, 64>> batch;
    std::vector<int64_t> ns;
};

void measure(benchmark::State& state, const Fixture& input, const Reference& ref, const std::string& engine,
             const std::string& work, int repetition, Buffers& buffers)
{
    const auto channels = input.channels, rate = input.rate, records = input.records;
    const auto& requests = input.requests;
    const auto data = input.data;
    const bool fast = engine == "fastbdf C++";
    const bool bio = engine == "BioSig";
    const bool bdf = ref.format == "bdf";
    const bool metadata = work == "annotations";
    const bool random = work == "digital_session";
    const bool writing = work.starts_with("write");
    const bool by_record = work.starts_with("write_record");
    const bool f32 = work == "full_float32";
    const auto access = work == "full_mapped" ? fastbdf::FileAccess::mapped : fastbdf::FileAccess::positional;
    const int duration = work == "first10s" ? 10 : work.starts_with("full") ? records : 0;
    const int width = rate * duration;
    const auto count = static_cast<size_t>(width) * channels;
    const auto path = (metadata ? "annotated." : "waves.") + ref.format;
    const auto dest = engine + "-" + std::to_string(repetition) + "." + ref.format;
    auto& [matrix, narrow, ids, items, batch, ns] = buffers;
    // Only the warmup prepares the caller's buffers. Reuse them for all timed values.
    if (repetition == 0) {
        if (f32)
            narrow.assign(count, -777.f);
        else
            matrix.assign(count, -777.);
        ids.resize(duration ? channels : 0);
        std::iota(ids.begin(), ids.end(), 0);
        if (metadata) items.resize(records);
        if (random) {
            batch.resize(requests.size());
            ns.resize(requests.size());
        }
    }

    auto digital = [&](auto read) {
        for (size_t i = 0; i < requests.size(); ++i) {
            const auto [channel, start] = requests[i];
            const auto begin = steady_clock::now();
            read(channel, start, batch[i].data());
            ns[i] = duration_cast<nanoseconds>(steady_clock::now() - begin).count();
        }
    };

    for (auto _ : state) {
        if (writing) {
            if (fast) write_fast(dest.c_str(), bdf, input, by_record, work.ends_with("_clamp"));
#ifdef WITH_BIOSIG
            else if (bio)
                require(!bio_write(dest.c_str(), bdf, channels, rate, records, data.data()));
#endif
            else
                require(!edf_write(dest.c_str(), bdf, channels, rate, records, data.data()));
        }
        else if (fast) {
            fastbdf::Reader file(path, {.access = access});
            if (duration) {
                auto read = [&]<class T>(std::vector<T>& out) {
                    auto view = fastbdf::MatrixView<T>::row_major(out, channels, width);
                    if (work == "first10s")
                        file.read_physical(ids, {{}, seconds{duration}}, view);
                    else
                        file.read_physical(ids, view);
                };
                if (f32)
                    read(narrow);
                else
                    read(matrix);
            }
            else if (random) {
                digital([&](int ch, int start, int32_t* out) {
                    require(file.read_digital_at(ch, start, std::span<int32_t>(out, 64)) == 64);
                });
            }
            else if (metadata) {
                annotations(file, items);
            }
        }
        else {
            std::unique_ptr<reader, decltype(&peer_close)> file(
                peer_open(path.c_str(), bio, metadata ? 0 : channels, rate), peer_close);
            require(file != nullptr);
            if (duration) {
                require(!peer_physical(file.get(), duration, matrix.data()));
            }
            else if (random) {
                digital([&](int ch, int start, int32_t* out) { require(!peer_digital64(file.get(), ch, start, out)); });
            }
            else if (metadata) {
                require(peer_events(file.get(), items.data(), records) == records);
            }
        }
    }

    if (writing) {
        // The driver reopens every output with the same independent reader,
        // then removes it before we start the next repetition.
        std::cout << "validate " << dest << std::endl;
        std::string reply;
        require(std::getline(std::cin, reply) && reply == "ok");
    }
    for (int ch = 0; ch < channels && duration; ++ch)
        for (int i = 0; i < width; ++i) {
            const auto actual = f32 ? narrow[ch * width + i] : matrix[ch * width + i];
            require(std::abs(actual - ref.samples[ch * records * rate + i]) <= (f32 ? 1e-5 : 1e-10));
        }
    if (random) {
        for (size_t i = 0; i < requests.size(); ++i) {
            require(std::equal(batch[i].begin(), batch[i].end(), ref.codes.data() + i * 64));
            state.counters["request_" + std::to_string(i)] = static_cast<double>(ns[i]);
        }
    }
    if (metadata) {
        for (int i = 0; i < records; ++i) {
            char label[64];
            std::snprintf(label, sizeof(label), "trial %03d", i % 120);
            require(items[i].onset == i + 0.25 && items[i].duration == 0.125 && !std::strcmp(items[i].label, label));
        }
    }
}
}  // namespace

int main(int argc, char** argv)
try {
    benchmark::Initialize(&argc, argv);
    if (benchmark::ReportUnrecognizedArguments(argc, argv)) return 1;
    std::vector<std::string> engines{"fastbdf C++", "EDFlib"};
    benchmark::AddCustomContext("EDFlib", std::to_string(edf_library_version()));
#ifdef WITH_BIOSIG
    engines.emplace_back("BioSig");
    const auto v = biosig_library_version();
    benchmark::AddCustomContext("BioSig", std::to_string((v >> 16) & 255) + "." + std::to_string((v >> 8) & 255) + "." +
                                              std::to_string(v & 255));
#endif
    Fixture input{};
    int repeats, windows;
    std::ifstream spec("workload.txt");
    spec >> input.channels >> input.rate >> input.records >> repeats >> windows;
    require(spec && repeats > 0 && windows > 0 && input.channels > 0 && input.rate > 0 && input.records >= 10);
    input.requests.resize(windows);
    for (auto& [channel, start] : input.requests) {
        spec >> channel >> start;
        require(spec && channel >= 0 && channel < input.channels && start >= 0 &&
                start <= input.rate * input.records - 64);
    }
    const auto width = static_cast<size_t>(input.channels) * input.rate;
    const auto length = static_cast<size_t>(input.records) * input.rate;
    const auto count = width * input.records;
    const auto signals = map_samples("input.f64", count);
    const auto packed = map_samples("records.f64", count);
    input.data = {signals.get(), count};
    input.rows.reserve(input.channels);
    for (int ch = 0; ch < input.channels; ++ch)
        input.rows.emplace_back(signals.get() + ch * length, length);
    input.blocks.reserve(input.records);
    for (int i = 0; i < input.records; ++i)
        input.blocks.emplace_back(packed.get() + i * width, width);
    std::vector<Reference> refs;
    for (const std::string format : {"edf", "bdf"}) {
        refs.push_back(
            {format, load<double>(format + ".f64", input.data.size()), load<int32_t>(format + ".i32", windows * 64)});
    }
    std::vector<std::string> workloads{"open", "first10s", "full", "digital_session", "annotations", "write"};
    for (const auto& ref : refs) {
        const auto& format = ref.format;
        for (const auto& engine : engines) {
            auto cases = workloads;
            if (engine == "fastbdf C++")
                cases.insert(cases.end(),
                             {"full_mapped", "full_float32", "write_record", "write_clamp", "write_record_clamp"});
            for (const auto& work : cases) {
                const auto name = format + "/" + work + "/" + engine;
                auto run = [&, engine, work, index = 0, buffers = Buffers{}](benchmark::State& state) mutable {
                    measure(state, input, ref, engine, work, index++, buffers);
                    if (index == repeats + 1) buffers = {};
                };
                benchmark::RegisterBenchmark(name.c_str(), run)->Iterations(1)->Repetitions(repeats + 1)->UseRealTime();
            }
        }
    }
    benchmark::RunSpecifiedBenchmarks();
    benchmark::Shutdown();
    return 0;
}
catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
