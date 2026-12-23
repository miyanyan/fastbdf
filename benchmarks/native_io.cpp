// Preallocated-buffer experiment. Only the native I/O call is timed.
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <numeric>
#include <span>
#include <string>
#include <vector>

#include <edflib.h>

#include <fastbdf/fastbdf.hpp>

namespace
{
using Clock = std::chrono::steady_clock;
constexpr int channels = 64;
constexpr int rate = 512;
constexpr int requests = 1024;
constexpr int width = 64;

long long elapsed(Clock::time_point begin)
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - begin).count();
}

long long fast(const char* path, int seconds, std::span<double> output)
{
    if (seconds == 0) {
        fastbdf::Reader reader(path);
        auto begin = Clock::now();
        for (int i = 0; i < requests; ++i) {
            if (reader.read_physical_at(i % channels, i * rate, output.subspan(i * width, width)) != width) return -1;
        }
        return elapsed(begin);
    }
    std::array<std::size_t, channels> ids;
    std::iota(ids.begin(), ids.end(), 0);
    auto view = fastbdf::MatrixView<double>::row_major(output, channels, seconds * rate);
    auto begin = Clock::now();
    {
        fastbdf::Reader reader(path);
        reader.read_physical(ids, {{}, std::chrono::seconds{seconds}}, view);
    }
    return elapsed(begin);
}

long long edf(const char* path, int seconds, std::span<double> output)
{
    auto begin = Clock::now();
    auto header = std::make_unique<edflib_hdr_t>();
    if (edfopen_file_readonly(path, header.get(), EDFLIB_DO_NOT_READ_ANNOTATIONS)) return -1;
    const int handle = header->handle;
    bool ok = true;
    if (seconds == 0) {
        begin = Clock::now();
        for (int i = 0; ok && i < requests; ++i) {
            int ch = i % channels;
            ok = edfseek(handle, ch, i * rate, EDFSEEK_SET) == i * rate &&
                 edfread_physical_samples(handle, ch, width, output.data() + i * width) == width;
        }
        auto ns = elapsed(begin);
        return edfclose_file(handle) == 0 && ok ? ns : -1;
    }
    const int n = seconds * rate;
    for (int ch = 0; ok && ch < channels; ++ch)
        ok = edfread_physical_samples(handle, ch, n, output.data() + ch * n) == n;
    return edfclose_file(handle) == 0 && ok ? elapsed(begin) : -1;
}

long long native_write(const char* path, int use_edflib, int bdf, double* input, std::size_t size)
{
    constexpr int count = channels * rate;
    if (!size || size % count) return -1;
    auto begin = Clock::now();
    if (use_edflib) {
        const int h = edfopen_file_writeonly(path, bdf ? EDFLIB_FILETYPE_BDFPLUS : EDFLIB_FILETYPE_EDFPLUS, channels);
        if (h < 0) return -1;
        const int half = bdf ? 8388608 : 32768;
        bool ok = true;
        for (int ch = 0; ok && ch < channels; ++ch) {
            ok = !edf_set_label(h, ch, ("EEG " + std::to_string(ch)).c_str()) &&
                 !edf_set_samplefrequency(h, ch, rate) && !edf_set_physical_dimension(h, ch, "uV") &&
                 !edf_set_digital_minimum(h, ch, -half) && !edf_set_digital_maximum(h, ch, half - 1) &&
                 !edf_set_physical_minimum(h, ch, -100) && !edf_set_physical_maximum(h, ch, 100);
        }
        for (std::size_t i = 0; ok && i < size; i += count)
            ok = edf_blockwrite_physical_samples(h, input + i) == 0;
        return edfclose_file(h) == 0 && ok ? elapsed(begin) : -1;
    }
    try {
        fastbdf::RecordingInfo info{.format = bdf ? fastbdf::Format::bdf_plus : fastbdf::Format::edf_plus,
                                    .record_duration = std::chrono::seconds{1}};
        for (int ch = 0; ch < channels; ++ch)
            info.add_signal({.label = "EEG " + std::to_string(ch),
                             .unit = "uV",
                             .physical_range = {-100, 100},
                             .sample_rate_hz = rate});
        auto writer = fastbdf::Writer::create(path, info);
        for (std::size_t i = 0; i < size; i += count)
            writer.write_physical_record(std::span<const double>{input + i, count});
        writer.close();
        return elapsed(begin);
    }
    catch (const std::exception&) {
        return -1;
    }
}

// Reconstruct the same deterministic waveform as scaling.py outside the timer.
bool matches(std::span<const double> output, int seconds, bool bdf)
{
    const int levels = 1 << (bdf ? 24 : 16);
    const int columns = seconds ? seconds * rate : width;
    for (std::size_t i = 0; i < output.size(); ++i) {
        const auto row = i / columns;
        const auto sample = i % columns + (seconds ? 0 : row * rate);
        const auto code = (sample * 7919ULL + (row % channels) * 104729ULL) % levels;
        const double expected = code * (500.0 / (levels - 1)) - 200;
        if (!(std::abs(output[i] - expected) <= 1e-10)) return false;
    }
    return true;
}
} // namespace

int main(int argc, char** argv)
try {
    if (argc == 2 && std::string(argv[1]) == "--version") {
        std::cout << edflib_version() << '\n';
        return 0;
    }
    if (argc != 5) return 1;
    const bool use_edflib = std::string(argv[1]) == "EDFlib";
    const char* path = argv[2];
    const bool bdf = std::string(path).ends_with(".bdf");
    long long ns;
    if (std::string(argv[3]) == "write") {
        std::vector<double> input(600 * channels * rate);
        std::ifstream stream(argv[4], std::ios::binary);
        if (!stream.read(reinterpret_cast<char*>(input.data()), input.size() * sizeof(double))) return 1;
        ns = native_write(path, use_edflib, bdf, input.data(), input.size());
    }
    else {
        const int seconds = std::stoi(argv[4]);
        if (seconds < 0 || seconds > 3600) return 1;
        std::vector<double> out(seconds ? channels * seconds * rate : requests * width,
                                std::numeric_limits<double>::quiet_NaN());
        ns = (use_edflib ? edf : fast)(path, seconds, out);
        if (!matches(out, seconds, bdf)) return 1;
    }
    if (ns < 0) return 1;
    std::cout << ns << '\n';
    return 0;
}
catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
