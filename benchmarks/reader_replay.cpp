#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <iostream>
#include <latch>
#include <new>
#include <numeric>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <fastbdf/fastbdf.hpp>
#include <fastbdf_dev/temp_directory.hpp>

namespace
{
// This executable measures ordinary C++ allocations on the calling thread only.
thread_local std::size_t allocations = 0;
}  // namespace

void* operator new(std::size_t size)
{
    ++allocations;
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc{};
}

void* operator new[](std::size_t size)
{
    return ::operator new(size);
}

void operator delete(void* p) noexcept
{
    std::free(p);
}

void operator delete[](void* p) noexcept
{
    std::free(p);
}

void operator delete(void* p, std::size_t) noexcept
{
    std::free(p);
}

void operator delete[](void* p, std::size_t) noexcept
{
    std::free(p);
}

namespace
{
using namespace std::chrono;
using namespace fastbdf;
constexpr std::size_t channels = 32;
constexpr std::size_t rate = 512;
constexpr int records = 120;
constexpr int width = 10;
constexpr int iterations = 500;

void generate(const std::filesystem::path& path)
{
    RecordingInfo info{.format = Format::bdf};
    for (std::size_t c = 0; c < channels; ++c)
        info.add_signal({.label = "ch" + std::to_string(c), .sample_rate_hz = rate});
    auto writer = Writer::create(path, info);
    std::vector<std::int32_t> values(channels * rate);
    for (int i = 0; i < records; ++i) {
        std::iota(values.begin(), values.end(), i * static_cast<int>(values.size()));
        writer.write_record(values);
    }
    writer.close();
}

struct Result
{
    std::size_t first{}, warm{};
    std::array<double, iterations> us{};
};

Result replay(const Reader& reader, std::span<const std::size_t> ids, bool random)
{
    constexpr auto samples = width * rate;
    std::vector<std::int32_t> data(ids.size() * samples);
    auto out = MatrixView<std::int32_t>::row_major(data, ids.size(), samples);
    Result result;
    for (int i = -1; i < iterations; ++i) {
        const auto step = random ? 2654435761u : 1u;
        const int start = i < 0 ? 0 : static_cast<int>((i * step) % (records - width + 1));
        const TimeRange range{seconds{start}, seconds{start + width}};
        const auto before = allocations;
        const auto begin = steady_clock::now();
        reader.read_digital(ids, range, out);
        const auto end = steady_clock::now();
        if (i < 0)
            result.first = allocations - before;
        else {
            result.warm += allocations - before;
            result.us[i] = duration<double, std::micro>(end - begin).count();
        }
        // Verify every row at both ends of each record outside the timed region.
        for (std::size_t row = 0; row < ids.size(); ++row) {
            for (int r = 0; r < width; ++r) {
                const auto expected = static_cast<std::int32_t>(((start + r) * channels + ids[row]) * rate);
                const auto offset = row * samples + r * rate;
                if (data[offset] != expected || data[offset + rate - 1] != expected + static_cast<int>(rate) - 1)
                    throw std::runtime_error("Incorrect replay samples");
            }
        }
    }
    return result;
}

void measure(const Reader& reader, const char* name, std::span<const std::size_t> ids, bool random, bool concurrent)
{
    // Fresh threads separate first-use costs from the previous workload.
    std::packaged_task<Result()> measure_thread([&] {
        if (!concurrent) return replay(reader, ids, random);
        std::latch start{2};
        auto background = std::async(std::launch::async, [&] {
            start.arrive_and_wait();
            return replay(reader, ids, false);
        });
        start.arrive_and_wait();
        auto foreground = replay(reader, ids, random);
        background.get();
        return foreground;
    });
    auto future = measure_thread.get_future();
    std::jthread worker(std::move(measure_thread));
    auto result = future.get();
    std::ranges::sort(result.us);
    std::cout << name << ' ' << result.first << ' ' << double(result.warm) / iterations << ' '
              << result.us[iterations / 2] << ' ' << result.us[iterations * 95 / 100 - 1] << '\n';
}
} // namespace

int main()
{
    fastbdf_dev::TempDirectory temp;
    const auto path = temp.path() / "replay.bdf";
    generate(path);
    std::array<std::size_t, channels> all;
    std::iota(all.begin(), all.end(), 0);
    const std::array<std::size_t, 4> sparse{7, 2, 1, 2};
    std::cout << "case first_allocs warm_allocs_per_read p50_us p95_us\n";
    for (auto access : {FileAccess::positional, FileAccess::mapped}) {
        Reader reader(path, AnnotationMode::none, access);
        std::cout << (access == FileAccess::mapped ? "mapped" : "positional") << '\n';
        measure(reader, "scroll", all, false, false);
        measure(reader, "jump", all, true, false);
        measure(reader, "sparse", sparse, true, false);
        measure(reader, "two_threads", all, true, true);
    }
}
