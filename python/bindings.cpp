#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/filesystem.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/pair.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>

#include <fastbdf/reader.hpp>

namespace nb = nanobind;
using namespace nb::literals;
using namespace fastbdf;

void bind_writer(nb::module_& m);

namespace
{
template<class T>
using Array = nb::ndarray<nb::numpy, T, nb::ndim<1>, nb::c_contig, nb::device::cpu>;

using Matrix = nb::ndarray<nb::numpy, double, nb::ndim<2>, nb::c_contig, nb::device::cpu>;

std::chrono::nanoseconds nanoseconds_from_seconds(double seconds)
{
    const auto rounded = std::round(static_cast<long double>(seconds) * 1'000'000'000);
    if (!(seconds >= 0 && rounded < 0x1p63L))
        throw nb::value_error("Time in seconds must be finite, nonnegative and fit in signed 64-bit nanoseconds");
    return std::chrono::nanoseconds{static_cast<std::int64_t>(rounded)};
}

TimeRange window_range(double start_s, double stop_s)
{
    if (stop_s < start_s) throw nb::value_error("stop_s must be at or after start_s");
    return {nanoseconds_from_seconds(start_s), nanoseconds_from_seconds(stop_s)};
}

TimeRange window_range(std::int64_t start_ns, std::int64_t stop_ns)
{
    if (start_ns < 0 || stop_ns < start_ns) throw Error("Invalid time range");
    return {std::chrono::nanoseconds{start_ns}, std::chrono::nanoseconds{stop_ns}};
}

struct RecordingHeader : RecordingInfo
{
    std::uint64_t record_count;
    bool discontinuous;

    nb::object start_datetime() const
    {
        using namespace std::chrono;
        const auto day = floor<days>(start);
        const year_month_day date{day};
        const hh_mm_ss time{start - day};
        return nb::module_::import_("datetime")
            .attr("datetime")(int(date.year()), unsigned(date.month()), unsigned(date.day()), time.hours().count(),
                              time.minutes().count(), time.seconds().count(),
                              duration_cast<microseconds>(subsecond).count());
    }
};

class PythonReader
{
    std::shared_ptr<const Reader> reader_;

public:
    PythonReader(const std::filesystem::path& path, AnnotationMode mode)
    {
        nb::gil_scoped_release release;
        reader_ = std::make_shared<Reader>(path, mode);
    }

    std::shared_ptr<const Reader> get() const
    {
        if (!reader_) throw nb::value_error("Reader is closed");
        return reader_;
    }

    void close() { reader_.reset(); }

    template<class T>
    size_t read_into(size_t channel, uint64_t start, Array<T> out) const
    {
    // Keep the file alive if another Python thread calls close() during I/O.
        auto reader = get();
        if (reinterpret_cast<uintptr_t>(out.data()) % alignof(T)) throw nb::value_error("Output array must be aligned");
        auto buffer = std::span<T>(out.data(), out.size());
        nb::gil_scoped_release release;
        return reader->read_at(channel, start, buffer);
    }

    void window_into(const std::vector<size_t>& channels, TimeRange range, Matrix out) const
    {
        auto reader = get();
        if (channels.size() != out.shape(0)) throw nb::value_error("Expected one output row per channel");
        if (reinterpret_cast<uintptr_t>(out.data()) % alignof(double))
            throw nb::value_error("Output array must be aligned");
        std::vector<std::span<double>> rows;
        rows.reserve(channels.size());
        for (size_t i = 0; i < channels.size(); ++i)
            rows.emplace_back(out.shape(1) ? out.data() + i * out.shape(1) : out.data(), out.shape(1));
        nb::gil_scoped_release release;
        reader->read_physical_into(channels, range, rows);
    }

    const std::vector<size_t>& channel_ids(const std::vector<size_t>& ids) const { return ids; }

    std::vector<size_t> channel_ids(const std::vector<std::string>& labels) const
    {
        auto reader = get();
        std::vector<size_t> channels;
        channels.reserve(labels.size());
        for (const auto& label : labels)
            channels.push_back(reader->select_unique(label));
        return channels;
    }

    nb::list window(const std::vector<size_t>& channels, TimeRange range) const
    {
        auto reader = get();
        std::vector<std::unique_ptr<double[]>> storage;
        std::vector<std::span<double>> rows;
        rows.reserve(channels.size());
        storage.reserve(channels.size());
        {
            nb::gil_scoped_release release;
            for (auto channel : channels) {
                const auto first = reader->sample_index_at_or_after(channel, range.begin);
                const auto last = reader->sample_index_at_or_after(channel, range.end);
                const auto count = last - first;
                if (count > std::vector<double>{}.max_size()) throw Error("Requested window too large");
                // Give empty arrays a valid address too. Each row has its own lifetime in Python.
                auto data = std::make_unique_for_overwrite<double[]>(count ? count : 1);
                rows.emplace_back(data.get(), static_cast<size_t>(count));
                storage.push_back(std::move(data));
            }
            reader->read_physical_into(channels, range, rows);
        }
        nb::list result;
        for (size_t i = 0; i < rows.size(); ++i) {
            nb::capsule owner(storage[i].get(), [](void* p) noexcept { delete[] static_cast<double*>(p); });
            storage[i].release();
            result.append(Array<double>(rows[i].data(), {rows[i].size()}, owner).cast());
        }
        return result;
    }
};

template<class Channel, class Time, class... KeywordOnly>
void bind_windows(nb::class_<PythonReader>& cls, nb::arg selection, nb::arg start, nb::arg stop, KeywordOnly... kw)
{
    using Channels = std::vector<Channel>;
    cls.def(
           "read_physical_window",
           [](const PythonReader& self, const Channels& channels, Time begin, Time end) {
               return self.window(self.channel_ids(channels), window_range(begin, end));
           },
           selection, kw..., start, stop,
           "Read [start, stop) in file units. Return one array per selected channel in request order. "
           "Second-based bounds are rounded to the nearest nanosecond.")
        .def(
            "read_physical_window_into",
            [](const PythonReader& self, const Channels& channels, Time begin, Time end, Matrix out) {
                self.window_into(self.channel_ids(channels), window_range(begin, end), out);
            },
            selection, kw..., start, stop, "out"_a.noconvert(),
            "Fill a writable C-contiguous float64 matrix in request order. Each selected channel must have "
            "out.shape[1] native samples in [start, stop).");
}
} // namespace

NB_MODULE(fastbdf, m)
{
    nb::enum_<AnnotationMode>(m, "AnnotationMode")
        .value("none", AnnotationMode::none)
        .value("lazy", AnnotationMode::lazy)
        .value("all", AnnotationMode::all)
        .value("until_recording_ends", AnnotationMode::until_recording_ends);
    nb::class_<SignalSpec>(m, "Signal")
        .def(nb::new_([](std::string label, std::uint32_t samples_per_record, std::string unit,
                         std::pair<double, double> physical_range,
                         std::optional<std::pair<std::int32_t, std::int32_t>> digital_range, std::string transducer,
                         std::string prefilter) {
                 SignalSpec signal{.label = std::move(label),
                                   .unit = std::move(unit),
                                   .transducer = std::move(transducer),
                                   .prefilter = std::move(prefilter),
                                   .physical_range = {physical_range.first, physical_range.second},
                                   .samples_per_record = samples_per_record};
                 if (digital_range) signal.digital_range = DigitalRange{digital_range->first, digital_range->second};
                 return signal;
             }),
             "label"_a, "samples_per_record"_a, nb::kw_only(), "unit"_a = "", "physical_range"_a = std::pair{-1., 1.},
             "digital_range"_a = nb::none(), "transducer"_a = "", "prefilter"_a = "")
        .def_ro("label", &SignalSpec::label)
        .def_ro("unit", &SignalSpec::unit)
        .def_ro("samples_per_record", &SignalSpec::samples_per_record)
        .def_prop_ro("physical_min", [](const SignalSpec& s) { return s.physical_range.min; })
        .def_prop_ro("physical_max", [](const SignalSpec& s) { return s.physical_range.max; })
        .def_prop_ro("digital_min",
                     [](const SignalSpec& s) -> std::optional<std::int32_t> {
                         if (s.digital_range) return s.digital_range->min;
                         return std::nullopt;
                     })
        .def_prop_ro("digital_max", [](const SignalSpec& s) -> std::optional<std::int32_t> {
            if (s.digital_range) return s.digital_range->max;
            return std::nullopt;
        });
    bind_writer(m);
    nb::class_<RecordingHeader>(m, "RecordingHeader")
        .def_ro("format", &RecordingHeader::format)
        .def_prop_ro("start", &RecordingHeader::start_datetime, "Local wall-clock datetime, truncated to microseconds.")
        .def_prop_ro(
            "subsecond_ns", [](const RecordingHeader& h) { return h.subsecond.count(); },
            "Full fractional part of the start time, in nanoseconds.")
        .def_prop_ro("record_duration_ns", [](const RecordingHeader& h) { return h.record_duration.count(); })
        .def_ro("record_count", &RecordingHeader::record_count)
        .def_ro("discontinuous", &RecordingHeader::discontinuous)
        .def_ro("patient", &RecordingHeader::patient)
        .def_ro("recording", &RecordingHeader::recording)
        .def_ro("patient_code", &RecordingHeader::patient_code)
        .def_ro("patient_name", &RecordingHeader::patient_name)
        .def_ro("sex", &RecordingHeader::sex)
        .def_ro("birthdate", &RecordingHeader::birthdate)
        .def_ro("patient_additional", &RecordingHeader::patient_additional)
        .def_ro("admin_code", &RecordingHeader::admin_code)
        .def_ro("technician", &RecordingHeader::technician)
        .def_ro("equipment", &RecordingHeader::equipment)
        .def_ro("recording_additional", &RecordingHeader::recording_additional)
        .def_prop_ro("signals", [](const RecordingHeader& h) { return h.signals; });
    nb::class_<PythonReader> cls(m, "Reader");
    cls.def(nb::init<const std::filesystem::path&, AnnotationMode>(), "path"_a,
            "annotation_mode"_a = AnnotationMode::all)
        .def("close", &PythonReader::close)
        .def(
            "__enter__",
            [](PythonReader& self) -> PythonReader& {
                self.get();
                return self;
            },
            nb::rv_policy::reference)
        .def("__exit__", [](PythonReader& self, nb::args) { self.close(); })
        .def_prop_ro(
            "header",
            [](const PythonReader& self) {
                auto reader = self.get();
                return RecordingHeader{reader->header(), reader->record_count(), reader->discontinuous()};
            },
            "Read-only snapshot of the file header, available after the reader closes.")
        .def_prop_ro(
            "signals", [](const PythonReader& self) { return self.get()->signals(); },
            "Waveform channels in file order. Use enumerate(reader.signals) to get (channel_id, signal) pairs. "
            "Annotation channels are excluded.")
        .def_prop_ro(
            "annotations",
            [](const PythonReader& self) {
                auto reader = self.get();
                nb::list events;
                for (const auto& event : reader->annotations()) {
                    auto duration = event.duration ? nb::cast(event.duration->count()) : nb::none();
                    events.append(
                        nb::make_tuple(event.onset.count(), duration, nb::bytes(event.text.data(), event.text.size())));
                }
                return events;
            },
            "List of (onset_ns, duration_ns_or_None, text_bytes).")
        .def(
            "sample_rate", [](const PythonReader& self, size_t channel) { return self.get()->sample_rate(channel); },
            "channel"_a)
        .def(
            "sample_count", [](const PythonReader& self, size_t channel) { return self.get()->sample_count(channel); },
            "channel"_a)
        .def("read_physical_into", &PythonReader::read_into<double>, "channel"_a, "start"_a, "out"_a.noconvert())
        .def("read_digital_into", &PythonReader::read_into<std::int32_t>, "channel"_a, "start"_a, "out"_a.noconvert());
    bind_windows<size_t, std::int64_t>(cls, "channels"_a, "start_ns"_a, "stop_ns"_a);
    bind_windows<std::string, std::int64_t>(cls, "labels"_a, "start_ns"_a, "stop_ns"_a, nb::kw_only());
    bind_windows<size_t, double>(cls, "channels"_a, "start_s"_a, "stop_s"_a, nb::kw_only());
    bind_windows<std::string, double>(cls, "labels"_a, "start_s"_a, "stop_s"_a, nb::kw_only());
}
