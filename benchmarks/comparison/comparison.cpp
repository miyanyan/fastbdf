// One complete operation per Google Benchmark repetition. Only the state
// loop is timed. Reference data and output checks stay outside that loop.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <numeric>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef __linux__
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

void write_fast(const char* path, bool bdf, int channels, int rate, int records, const double* data, bool by_record,
                bool clamp)
{
    fastbdf::RecordingInfo info{.format = bdf ? fastbdf::Format::bdf : fastbdf::Format::edf};
    std::vector<fastbdf::Writer::SignalSamples> rows;
    const auto count = static_cast<std::size_t>(records) * rate;
    for (int ch = 0; ch < channels; ++ch) {
        char label[16];
        std::snprintf(label, sizeof(label), "EEG %02d", ch);
        info.add_signal({.label = label,
                         .unit = "uV",
                         .physical_range = {-100, 100},
                         .samples_per_record = static_cast<unsigned>(rate)});
        if (!by_record) rows.emplace_back(std::span<const double>(data + ch * count, count));
    }
    auto policy = clamp ? fastbdf::NonFinitePolicy::clamp : fastbdf::NonFinitePolicy::reject;
    auto writer = fastbdf::Writer::create(path, info, {.non_finite = policy});
    if (by_record) {
        const size_t width = channels * rate;
        for (int i = 0; i < records; ++i)
            writer.write_record(std::span<const double>(data + i * width, width));
    }
    else
        writer.write_signals(rows);
    writer.finish();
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

struct Request
{
    int channel, start;
};

struct Fixture
{
    int channels, rate, records;
    std::vector<Request> requests;
    std::vector<double> data;
};

struct Reference
{
    std::string format;
    std::vector<double> samples;
    std::vector<int32_t> codes;
};

// NumPy requests transparent huge pages on large Linux allocations. Apply
// the same hint to every native reader and keep an unhinted control.
template<class T = double>
std::unique_ptr<T[]> allocate_matrix(size_t count, bool hint)
{
    auto matrix = std::make_unique_for_overwrite<T[]>(count);
#ifdef MADV_HUGEPAGE
    if (hint && count * sizeof(T) >= 2 * 1024 * 1024) {
        const auto page = static_cast<size_t>(sysconf(_SC_PAGESIZE));
        const auto start = reinterpret_cast<uintptr_t>(matrix.get());
        const auto aligned = (start + page - 1) / page * page;
        const auto bytes = (start + count * sizeof(T) - aligned) / page * page;
        if (bytes) madvise(reinterpret_cast<void*>(aligned), bytes, MADV_HUGEPAGE);
    }
#endif
    return matrix;
}

void measure(benchmark::State& state, Fixture& input, const Reference& ref, const std::string& engine,
             const std::string& work, int repetition)
{
    auto& [channels, rate, records, requests, data] = input;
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
    std::unique_ptr<double[]> matrix;
    std::unique_ptr<float[]> narrow;
    if (work == "full_reuse") {
        matrix = allocate_matrix(count, true);
        std::fill_n(matrix.get(), count, -777.);
    }
    // Repack before the timer. Both APIs get contiguous records for write_record.
    std::vector<double> packed;
    if (by_record) {
        packed.resize(data.size());
        for (int r = 0; r < records; ++r)
            for (int ch = 0; ch < channels; ++ch)
                std::copy_n(data.data() + (ch * records + r) * rate, rate, packed.data() + (r * channels + ch) * rate);
    }
    std::vector<event> items;
    std::vector<std::unique_ptr<int32_t[]>> batch;
    std::vector<int64_t> ns(requests.size());

    auto digital = [&](auto read) {
        for (size_t i = 0; i < requests.size(); ++i) {
            const auto [channel, start] = requests[i];
            const auto begin = steady_clock::now();
            auto codes = std::make_unique_for_overwrite<int32_t[]>(64);
            read(channel, start, codes.get());
            ns[i] = duration_cast<nanoseconds>(steady_clock::now() - begin).count();
            batch.push_back(std::move(codes));
        }
    };

    for (auto _ : state) {
        if (writing) {
            if (fast)
                write_fast(dest.c_str(), bdf, channels, rate, records, by_record ? packed.data() : data.data(),
                           by_record, work.ends_with("_clamp"));
#ifdef WITH_BIOSIG
            else if (bio)
                require(!bio_write(dest.c_str(), bdf, channels, rate, records, data.data()));
#endif
            else
                require(!edf_write(dest.c_str(), bdf, channels, rate, records, data.data()));
        }
        else if (fast) {
            fastbdf::Reader file(path, fastbdf::AnnotationMode::lazy, access);
            if (duration) {
                std::vector<size_t> ids(channels);
                std::iota(ids.begin(), ids.end(), 0);
                auto read = [&]<class T>(std::unique_ptr<T[]>& out) {
                    if (!out) out = allocate_matrix<T>(count, work != "full_new");
                    auto view = fastbdf::MatrixView<T>::row_major({out.get(), count}, channels, width);
                    file.read_physical_into(ids, {{}, seconds{duration}}, view);
                };
                if (f32)
                    read(narrow);
                else
                    read(matrix);
            }
            else if (random) {
                digital([&](int ch, int start, int32_t* out) {
                    require(file.read_at(ch, start, std::span<int32_t>(out, 64)) == 64);
                });
            }
            else if (metadata) {
                items.resize(records);
                annotations(file, items);
            }
        }
        else {
            std::unique_ptr<reader, decltype(&peer_close)> file(
                peer_open(path.c_str(), bio, metadata ? 0 : channels, rate), peer_close);
            require(file != nullptr);
            if (duration) {
                matrix = allocate_matrix(count, work != "full_new");
                require(!peer_physical(file.get(), duration, matrix.get()));
            }
            else if (random) {
                digital([&](int ch, int start, int32_t* out) { require(!peer_digital64(file.get(), ch, start, out)); });
            }
            else if (metadata) {
                items.resize(records);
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
            require(std::equal(batch[i].get(), batch[i].get() + 64, ref.codes.data() + i * 64));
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
    input.data = load<double>("input.f64", static_cast<size_t>(input.channels) * input.rate * input.records);
    std::vector<Reference> refs;
    for (const std::string format : {"edf", "bdf"}) {
        refs.push_back(
            {format, load<double>(format + ".f64", input.data.size()), load<int32_t>(format + ".i32", windows * 64)});
    }
    std::vector<std::string> workloads{"open", "first10s", "full", "digital_session", "annotations", "write"};
#ifdef MADV_HUGEPAGE
    workloads.emplace_back("full_new");
    benchmark::AddCustomContext("allocation", "MADV_HUGEPAGE");
#endif
    for (const auto& ref : refs) {
        const auto& format = ref.format;
        for (const auto& engine : engines) {
            auto cases = workloads;
            if (engine == "fastbdf C++")
                cases.insert(cases.end(), {"full_mapped", "full_float32", "full_reuse", "write_record", "write_clamp",
                                           "write_record_clamp"});
            for (const auto& work : cases) {
                const auto name = format + "/" + work + "/" + engine;
                auto run = [&, engine, work, index = 0](benchmark::State& state) mutable {
                    measure(state, input, ref, engine, work, index++);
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
