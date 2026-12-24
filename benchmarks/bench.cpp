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
#include <utility>
#include <vector>

#if defined(_WIN32)
#    ifndef NOMINMAX
#        define NOMINMAX
#    endif
#    include <windows.h>

#    include <psapi.h>
#endif

#include <benchmark/benchmark.h>
#ifdef WITH_BIOSIG
#    include <biosig.h>
#endif
#include <edflib.h>

#include <fastbdf/detail/sample_codec.hpp>
#include <fastbdf/fastbdf.hpp>
#include <fastbdf_dev/temp_directory.hpp>

namespace
{
using Clock = std::chrono::steady_clock;
// Google Benchmark reports SkipWithError in the output but does not set the process exit code.
bool failed = false;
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

#ifdef WITH_BIOSIG
struct BioReader
{
    static void close(HDRTYPE* h)
    {
        sclose(h);
        destructHDR(h);
    }

    std::unique_ptr<HDRTYPE, decltype(&close)> header;

    BioReader(const std::filesystem::path& path, std::size_t count)
        : header(sopen(path.string().c_str(), "r", nullptr), close)
    {
        auto* h = header.get();
        check(h && !biosig_check_error(h) && h->NS == count);
        biosig_reset_flag(h, BIOSIG_FLAG_OVERFLOWDETECTION | BIOSIG_FLAG_ROW_BASED_CHANNELS | BIOSIG_FLAG_UCAL);
        for (std::size_t ch = 0; ch < count; ++ch) {
            // BioSig disables the BioSemi Status channel by default.
            h->CHANNEL[ch].OnOff = 1;
            check(h->CHANNEL[ch].SPR && h->SPR % h->CHANNEL[ch].SPR == 0);
        }
    }

    void physical(std::span<double> buffer, std::span<std::span<double>> rows)
    {
        auto* h = header.get();
        const auto spr = h->CHANNEL[0].SPR;
        const auto records = (rows.front().size() + spr - 1) / spr;
        const auto samples = records * h->SPR;
        check(samples && samples == buffer.size() / rows.size());
        check(sread(buffer.data(), 0, records, h) == records);
        check(h->data.size[0] == samples && h->data.size[1] == rows.size());
        for (std::size_t ch = 0; ch < rows.size(); ++ch) {
            auto row = rows[ch];
            const auto stride = h->SPR / h->CHANNEL[ch].SPR;
            check(row.size() <= records * h->CHANNEL[ch].SPR);
            // Keep each channel's native samples from BioSig's common time grid.
            if (stride > 1) {
                for (std::size_t i = 0; i < row.size(); ++i)
                    row[i] = buffer[ch * samples + i * stride];
            }
        }
    }

    void cache_codes()
    {
        auto* h = header.get();
        biosig_set_flag(h, BIOSIG_FLAG_UCAL);
        const auto records = static_cast<std::size_t>(h->NRec);
        check(sread(nullptr, 0, records, h) == records);
        check(h->data.size[0] == records * h->SPR && h->data.size[1] == h->NS);
    }

    void read(unsigned ch, std::size_t offset, std::span<std::int32_t> out)
    {
        auto* h = header.get();
        const auto* data = h->data.block + ch * h->data.size[0];
        const auto stride = h->SPR / h->CHANNEL[ch].SPR;
        check(offset + out.size() <= h->data.size[0] / stride);
        for (std::size_t i = 0; i < out.size(); ++i)
            out[i] = static_cast<std::int32_t>(data[(offset + i) * stride]);
    }
};
#endif

// Run the same windows and channel offsets as library_reads.py on the original file.
// All native paths fill preallocated float64 rows at each channel's own rate.
void public_reads(const std::filesystem::path& path)
{
    unsigned repeats, count;
    check(bool(std::cin >> repeats >> count) && repeats && count);
    std::vector<std::pair<unsigned, std::size_t>> requests(count);
    for (auto& [channel, offset] : requests)
        check(bool(std::cin >> channel >> offset));

    fastbdf::Reader source(path);
    std::vector<std::size_t> ids(source.signals().size());
    std::iota(ids.begin(), ids.end(), 0);
    using Block = std::array<std::int32_t, 64>;
    std::vector<Block> codes(count);
    std::vector<std::vector<double>> reference(ids.size());
    {
        EdfReader oracle(path);
        check(oracle.header->edfsignals == static_cast<int>(ids.size()));
        for (auto ch : ids) {
            check(source.sample_count(ch) <= std::numeric_limits<int>::max());
            reference[ch].resize(source.sample_count(ch));
            const auto n = static_cast<int>(reference[ch].size());
            check(edfread_physical_samples(oracle.header->handle, ch, n, reference[ch].data()) == n);
        }
        for (unsigned i = 0; i < count; ++i)
            oracle.read(requests[i].first, requests[i].second, codes[i]);
    }
    benchmark::AddCustomContext("EDFlib", std::to_string(edflib_version()));
    std::vector<std::string> engines{"fastbdf C++", "fastbdf C++ mapped", "EDFlib"};
#ifdef WITH_BIOSIG
    engines.emplace_back("BioSig");
    const auto version = get_biosig_version();
    benchmark::AddCustomContext("BioSig", std::to_string(version >> 16 & 255) + "." +
                                              std::to_string(version >> 8 & 255) + "." + std::to_string(version & 255));
#endif
    for (const auto& engine : engines) {
        const bool edf = engine == "EDFlib";
        const auto access =
            engine == "fastbdf C++ mapped" ? fastbdf::FileAccess::mapped : fastbdf::FileAccess::positional;
        for (const std::string work : {"open", "first10s", "full", "digital64"}) {
            // The registered callback survives all repetitions. Prepare only the
            // selected workload's output on its first invocation, before timing.
            auto run = [&, work, access, edf, engine, storage = std::vector<double>{},
                        rows = std::vector<std::span<double>>{}](benchmark::State& state) mutable {
                if (work == "digital64") {
                    std::vector<Block> result(count);
                    std::vector<double> elapsed(count);
                    auto measure = [&](auto read) {
                        for (auto _ : state) {
                            for (unsigned i = 0; i < count; ++i) {
                                const auto [ch, offset] = requests[i];
                                auto begin = Clock::now();
                                read(ch, offset, result[i]);
                                elapsed[i] = std::chrono::duration<double, std::nano>(Clock::now() - begin).count();
                            }
                        }
                    };
                    // Warm the same first request as the Python readers.
#ifdef WITH_BIOSIG
                    if (engine == "BioSig") {
                        BioReader reader(path, ids.size());
                        // Match the synthetic BioSig adapter. Requests measure cached slices.
                        reader.cache_codes();
                        reader.read(requests.front().first, requests.front().second, result.front());
                        measure([&](unsigned ch, std::size_t offset, Block& out) { reader.read(ch, offset, out); });
                    }
                    else
#endif
                        if (edf) {
                        EdfReader reader(path);
                        reader.read(requests.front().first, requests.front().second, result.front());
                        measure([&](unsigned ch, std::size_t offset, Block& out) { reader.read(ch, offset, out); });
                    }
                    else {
                        fastbdf::Reader reader(path, {.access = access});
                        check(reader.read_digital_at(requests.front().first, requests.front().second, result.front()) ==
                              64);
                        measure([&](unsigned ch, std::size_t offset, Block& out) {
                            check(reader.read_digital_at(ch, offset, out) == out.size());
                        });
                    }
                    check(result == codes);
                    for (unsigned i = 0; i < count; ++i)
                        state.counters["request_" + std::to_string(i)] = elapsed[i];
                    return;
                }
                const bool open_only = work == "open";
                const fastbdf::TimeRange range{{}, std::chrono::seconds{10}};
                if (!open_only && rows.empty()) {
                    std::vector<std::size_t> sizes;
                    for (auto ch : ids)
                        sizes.push_back(work == "full" ? source.sample_count(ch) : source.sample_count(ch, range));
                    // BioSig reads complete records on a shared sampling grid.
                    std::size_t stride = 0;
#ifdef WITH_BIOSIG
                    if (engine == "BioSig") {
                        const auto& signals = source.signals();
                        const auto spr = signals.front().samples_per_record;
                        const auto records = (sizes.front() + spr - 1) / spr;
                        for (const auto& signal : signals)
                            stride = std::max(stride, records * signal.samples_per_record);
                        check(stride <= storage.max_size() / ids.size());
                    }
#endif
                    auto count =
                        stride ? stride * ids.size() : std::accumulate(sizes.begin(), sizes.end(), std::size_t{});
                    storage.assign(count, std::numeric_limits<double>::quiet_NaN());
                    std::size_t offset = 0;
                    for (auto n : sizes) {
                        rows.emplace_back(storage.data() + offset, n);
                        offset += stride ? stride : n;
                    }
                }
                for (auto _ : state) {
#ifdef WITH_BIOSIG
                    if (engine == "BioSig") {
                        BioReader reader(path, ids.size());
                        if (open_only) continue;
                        reader.physical(storage, rows);
                    }
                    else
#endif
                        if (edf) {
                        EdfReader reader(path);
                        if (open_only) continue;
                        for (auto ch : ids) {
                            const auto n = static_cast<int>(rows[ch].size());
                            check(edfread_physical_samples(reader.header->handle, ch, n, rows[ch].data()) == n);
                        }
                    }
                    else {
                        fastbdf::Reader reader(path, {.access = access});
                        if (open_only) continue;
                        if (work == "full")
                            reader.read_physical(ids, rows);
                        else
                            reader.read_physical(ids, range, rows);
                    }
                }
                for (std::size_t ch = 0; ch < rows.size(); ++ch) {
                    const auto& spec = source.signals()[ch];
                    const auto tol = 64 * std::numeric_limits<double>::epsilon() *
                                     std::max(std::abs(spec.physical_range.min), std::abs(spec.physical_range.max));
                    for (std::size_t j = 0; j < rows[ch].size(); ++j) {
                        const auto expected = reference[ch][j];
                        check(std::abs(rows[ch][j] - expected) <= tol + std::abs(expected) * 1e-12);
                    }
                }
            };
            benchmark::RegisterBenchmark((work + "/" + engine).c_str(), run)
                ->Iterations(1)
                ->Repetitions(work == "digital64" ? 1 : repeats + 1)
                ->UseRealTime();
        }
    }
    benchmark::RunSpecifiedBenchmarks();
}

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
        info.start = std::chrono::sys_days{std::chrono::year{2024} / 1 / 1};
        for (unsigned c = 0; c < channels; ++c) {
            fastbdf::SignalSpec signal;
            signal.label = "ch" + std::to_string(c);
            signal.sample_rate_hz = spr;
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
                writer.write_digital_record(record);
            writer.close();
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
        failed = true;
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
        if constexpr (Kind != Work::FirstScreenP95 && Kind != Work::Window) {
            if constexpr (Fast)
                fast = std::make_unique<fastbdf::Reader>(
                    data.path, fastbdf::ReaderOptions{.annotations = fastbdf::AnnotationMode::none});
            else
                edf = std::make_unique<EdfReader>(data.path);
        }

        std::vector<std::int32_t> out;
        if constexpr (Kind == Work::Single || Kind == Work::All) out.resize(total);
        if constexpr (Kind == Work::FirstScreenP95) out.resize(channels * screen);
        if constexpr (Kind == Work::Window) out.resize(channels * total);
        std::array<std::size_t, channels> ids{};
        std::iota(ids.begin(), ids.end(), 0);
        std::array<std::array<std::int32_t, 64>, windows> random_samples{};
        std::array<double, windows> request_seconds{};
        std::vector<double> latencies;
        std::int64_t checksum = 0;

        auto read = [&](unsigned c, std::size_t offset, std::span<std::int32_t> samples) {
            if constexpr (Fast)
                check(fast->read_digital_at(c, offset, samples) == samples.size());
            else
                edf->read(c, offset, samples);
        };

        for (auto _ : state) {
            checksum = 0;
            if constexpr (Kind == Work::FirstScreenP95) {
                const auto begin = Clock::now();
                auto& samples = out;
                {
                    if constexpr (Fast) {
                        fastbdf::Reader first(data.path, {.annotations = fastbdf::AnnotationMode::none});
                        for (unsigned c = 0; c < channels; ++c)
                            check(first.read_digital_at(c, 0, std::span(samples).subspan(c * screen, screen)) ==
                                  screen);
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
                }
                state.PauseTiming();
                for (unsigned i = 0; i < windows; ++i) {
                    const auto& samples = random_samples[i];
                    checksum += std::accumulate(samples.begin(), samples.end(), std::int64_t{});
                    const auto offset = std::uint64_t(i * 2654435761u) % (total - 64);
                    data.verify(samples, i % channels, offset);
                }
                if constexpr (Kind == Work::RequestP95)
                    latencies.insert(latencies.end(), request_seconds.begin(), request_seconds.end());
                state.ResumeTiming();
            }
            else if constexpr (Kind == Work::Window) {
                if constexpr (Fast) {
                    auto matrix = fastbdf::MatrixView<std::int32_t>::row_major(out, channels, total);
                    fastbdf::Reader reader(data.path, {.annotations = fastbdf::AnnotationMode::none});
                    reader.read_digital(ids, {{}, std::chrono::seconds{data.records}}, matrix);
                }
                else {
                    EdfReader reader(data.path);
                    for (unsigned c = 0; c < channels; ++c)
                        reader.read(c, 0, std::span(out).subspan(c * total, total));
                }
                state.PauseTiming();
                checksum = std::accumulate(out.begin(), out.end(), std::int64_t{});
                for (unsigned c = 0; c < channels; ++c)
                    data.verify(std::span(out).subspan(c * total, total), c);
                state.ResumeTiming();
            }
            else {
                constexpr unsigned count = Kind == Work::Single ? 1 : channels;
                for (unsigned c = 0; c < count; ++c) {
                    std::span<std::int32_t> samples = out;
                    read(c, 0, samples);
                    state.PauseTiming();
                    checksum += std::accumulate(samples.begin(), samples.end(), std::int64_t{});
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
        failed = true;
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
    fastbdf_dev::TempDirectory directory;
    const auto path = directory.path() / "boundary.edf";
    const auto samples = static_cast<std::uint32_t>(state.range(0));
    fastbdf::RecordingInfo info{.format = state.range(1) ? fastbdf::Format::edf_plus : fastbdf::Format::edf,
                                .record_duration = std::chrono::seconds{1}};
    info.add_signal({.label = "EEG", .sample_rate_hz = static_cast<double>(samples)});
    auto writer = fastbdf::Writer::create(path, info);
    writer.write_digital_record(std::vector<std::int16_t>(samples, 1));
    writer.write_digital_record(std::vector<std::int16_t>(samples, 2));
    writer.close();

    fastbdf::Reader reader(path);
    std::array<std::int32_t, 64> out{};
    for (auto _ : state) {
        check(reader.read_digital_at(0, samples - 32, out) == out.size());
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
    if (argc == 3 && std::string_view(argv[1]) == "public") {
        public_reads(argv[2]);
        benchmark::Shutdown();
        return 0;
    }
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
    benchmark::RegisterBenchmark("decode/edf_digital_int16", DecodeSamples<2, std::int16_t>)->Arg(1024);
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
    return failed ? 1 : 0;
}
