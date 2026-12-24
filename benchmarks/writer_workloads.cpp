#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <iterator>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <fastbdf/fastbdf.hpp>
#include <fastbdf_dev/temp_directory.hpp>

namespace
{
using Clock = std::chrono::steady_clock;
using fastbdf::Format;
enum class Input
{
    digital,
    physical,
    packed,
    packed_batch
};

struct Workload
{
    std::string_view name;
    Format format;
    Input input = Input::digital;
    unsigned slots = 1;
    unsigned events_per_record = 0;
    unsigned event_stride = 1;
    unsigned records = 1024;
    unsigned channels = 16;
    unsigned samples = 256;
    unsigned records_per_call = 1;
};

constexpr Workload workloads[]{
    {.name = "edf-digital", .format = Format::edf},
    {.name = "edf-physical", .format = Format::edf, .input = Input::physical},
    {.name = "bdf-digital", .format = Format::bdf},
    {.name = "bdf-packed", .format = Format::bdf, .input = Input::packed},
    {.name = "bdf-physical", .format = Format::bdf, .input = Input::physical},
    {.name = "bdf-packed-long", .format = Format::bdf, .input = Input::packed, .records = 16384},
    {.name = "bdf-packed-long-five",
     .format = Format::bdf,
     .input = Input::packed_batch,
     .records = 16384,
     .records_per_call = 5},
    {.name = "bdfplus-packed", .format = Format::bdf_plus, .input = Input::packed},
    {.name = "bdfplus-packed-five", .format = Format::bdf_plus, .input = Input::packed_batch, .records_per_call = 5},
    {.name = "plus-empty", .format = Format::bdf_plus},
    {.name = "plus-sparse", .format = Format::bdf_plus, .events_per_record = 1, .event_stride = 64},
    {.name = "plus-dense", .format = Format::bdf_plus, .events_per_record = 4},
    {.name = "edfplus-dense", .format = Format::edf_plus, .events_per_record = 4},
    {.name = "plus-dense4", .format = Format::bdf_plus, .slots = 4, .events_per_record = 16},
    {.name = "plus-small", .format = Format::bdf_plus, .records = 4096, .channels = 2, .samples = 8},
};

double milliseconds(Clock::time_point begin, Clock::time_point end)
{
    return std::chrono::duration<double, std::milli>(end - begin).count();
}

void run(const Workload& w, const std::filesystem::path& directory)
{
    const bool bdf = w.format == Format::bdf || w.format == Format::bdf_plus;
    const unsigned width = bdf ? 3 : 2;
    const auto path = directory / (bdf ? "recording.bdf" : "recording.edf");
    fastbdf::RecordingInfo info{.format = w.format, .record_duration = std::chrono::seconds{1}};
    info.start = std::chrono::sys_days{std::chrono::year{2024} / 1 / 1};
    for (unsigned c = 0; c < w.channels; ++c)
        info.add_signal({.label = "ch" + std::to_string(c),
                         .unit = "uV",
                         .physical_range = {-250, 250},
                         .sample_rate_hz = static_cast<double>(w.samples)});

    const int limit = 1 << (8 * width - 1);
    const unsigned count = w.channels * w.samples;
    std::array<std::vector<std::int32_t>, 2> codes;
    std::array<std::vector<double>, 2> physical;
    std::array<std::vector<std::byte>, 2> packed;
    for (unsigned phase = 0; phase < 2; ++phase) {
        for (unsigned i = 0; i < count; ++i) {
            const auto value = static_cast<int>((i * 7919u + phase * 104729u) % (2 * limit)) - limit;
            codes[phase].push_back(value);
            physical[phase].push_back(-250 + (value + limit) * (500.0 / (2 * limit - 1)));
            for (unsigned byte = 0; byte < width; ++byte)
                packed[phase].push_back(
                    static_cast<std::byte>((static_cast<std::uint32_t>(value) >> (8 * byte)) & 255));
        }
    }

    std::vector<std::byte> packed_input;
    if (w.input == Input::packed || w.input == Input::packed_batch) {
        packed_input.reserve(w.records * packed.front().size());
        for (unsigned i = 0; i < w.records; ++i) {
            const auto& record = packed[i % 2];
            packed_input.insert(packed_input.end(), record.begin(), record.end());
        }
    }

    std::vector<fastbdf::Annotation> events;
    for (unsigned r = 0; r < w.records; r += w.event_stride)
        for (unsigned e = 0; e < w.events_per_record; ++e)
            events.push_back({std::chrono::seconds(r) + std::chrono::milliseconds(50 * e),
                              std::chrono::milliseconds(25), "stimulus-response marker " + std::to_string(e)});

    const auto begin = Clock::now();
    auto writer =
        fastbdf::Writer::create(path, info, {.annotation_signals = w.slots, .annotation_bytes_per_signal = 240});
    const auto created = Clock::now();

    for (unsigned r = 0; r < w.records; r += w.records_per_call) {
        const unsigned phase = r % 2;
        if (!packed_input.empty()) {
            const auto n = (std::min)(w.records - r, w.records_per_call);
            const auto stride = packed.front().size();
            const auto bytes = std::span{packed_input}.subspan(r * stride, n * stride);
            if (w.input == Input::packed_batch)
                writer.write_packed_records(bytes);
            else
                writer.write_packed_record(bytes);
        }
        else if (w.input == Input::physical)
            writer.write_physical_record(physical[phase]);
        else
            writer.write_digital_record(codes[phase]);
    }
    const auto written = Clock::now();

    for (const auto& event : events)
        writer.add_annotation(event);
    const auto added = Clock::now();

    writer.flush();
    const auto flushed = Clock::now();
    writer.close();
    const auto finished = Clock::now();

    fastbdf::Reader reader(path);
    const auto& actual_events = reader.annotations();
    if (reader.record_count() != w.records || reader.signals().size() != w.channels ||
        actual_events.size() != events.size())
        throw std::runtime_error("unexpected recording metadata");
    for (std::size_t i = 0; i < events.size(); ++i) {
        const auto& actual = actual_events[i];
        if (actual.onset != events[i].onset || actual.duration != events[i].duration || actual.text != events[i].text)
            throw std::runtime_error("annotation mismatch");
    }

    std::vector<std::int32_t> samples(w.samples * w.records);
    for (unsigned c = 0; c < w.channels; ++c) {
        if (reader.read_digital_at(c, 0, samples) != samples.size()) throw std::runtime_error("short read");
        for (unsigned r = 0; r < w.records; ++r)
            for (unsigned i = 0; i < w.samples; ++i) {
                const auto delta = samples[r * w.samples + i] - codes[r % 2][c * w.samples + i];
                const auto tolerance = w.input == Input::physical ? 1 : 0;
                if (delta < -tolerance || delta > tolerance) throw std::runtime_error("waveform mismatch");
            }
    }

    std::cout
        << "case,records,events,file_bytes,create_ms,records_ms,add_ms,flush_ms,finish_ms,total_ms,records_per_call\n"
        << w.name << ',' << w.records << ',' << events.size() << ',' << std::filesystem::file_size(path) << ','
        << milliseconds(begin, created) << ',' << milliseconds(created, written) << ',' << milliseconds(written, added)
        << ',' << milliseconds(added, flushed) << ',' << milliseconds(flushed, finished) << ','
        << milliseconds(begin, finished) << ',' << w.records_per_call << '\n';
}
} // namespace

int main(int argc, char** argv)
{
    try {
        if (argc < 2 || argc > 4) {
            std::cerr << "usage: fastbdf_writer_bench CASE [--batch-records=N] [NEW_OUTPUT_DIRECTORY]\n";
            for (const auto& w : workloads)
                std::cerr << w.name << '\n';
            return 2;
        }

        const auto* w = std::find_if(std::begin(workloads), std::end(workloads),
                                     [&](const auto& entry) { return entry.name == argv[1]; });
        if (w == std::end(workloads)) throw std::invalid_argument("unknown writer workload");
        auto workload = *w;
        std::filesystem::path output;
        constexpr std::string_view flag = "--batch-records=";
        bool batch_set = false;
        for (int i = 2; i < argc; ++i) {
            const std::string_view arg{argv[i]};
            if (arg.starts_with(flag)) {
                if (batch_set || (workload.input != Input::packed && workload.input != Input::packed_batch))
                    throw std::invalid_argument("expected one batch size for a packed workload");
                const auto digits = arg.substr(flag.size());
                const auto end = digits.data() + digits.size();
                const auto [pos, error] = std::from_chars(digits.data(), end, workload.records_per_call);
                if (error != std::errc{} || pos != end || !workload.records_per_call ||
                    workload.records_per_call > workload.records)
                    throw std::invalid_argument("batch size must be between one and the workload record count");
                workload.input = Input::packed_batch;
                batch_set = true;
            }
            else if (!arg.empty() && !arg.starts_with("--") && output.empty())
                output = argv[i];
            else
                throw std::invalid_argument("unexpected writer benchmark argument");
        }

        if (!output.empty()) {
            if (!std::filesystem::create_directory(output))
                throw std::invalid_argument("output directory already exists");
            run(workload, output);
        }
        else {
            fastbdf_dev::TempDirectory temporary;
            run(workload, temporary.path());
        }
    }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
