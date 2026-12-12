#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/filesystem.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/pair.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/variant.h>
#include <nanobind/stl/vector.h>

#include <fastbdf/reader.hpp>

namespace nb = nanobind;
using namespace nb::literals;
using namespace fastbdf;

void bind_writer(nb::module_& m);
nb::object make_rate_signal(SignalSpec signal, double hz);

namespace
{
template<class T>
using Array = nb::ndarray<nb::numpy, T, nb::ndim<1>, nb::c_contig, nb::device::cpu>;

template<class T>
using Matrix = nb::ndarray<nb::numpy, T, nb::ndim<2>, nb::c_contig, nb::device::cpu>;

using Channel = std::variant<std::size_t, std::string>;

std::size_t channel_id(const Reader& reader, const Channel& channel)
{
    if (auto id = std::get_if<std::size_t>(&channel)) return *id;
    return reader.select_unique(std::get<std::string>(channel));
}

template<class Framework = nb::numpy, class T>
auto owned_array(std::unique_ptr<T[]> data, std::size_t size)
{
    nb::capsule owner(data.get(), [](void* p) noexcept { delete[] static_cast<T*>(p); });
    return nb::ndarray<Framework, T, nb::ndim<1>, nb::c_contig, nb::device::cpu>(data.release(), {size}, owner);
}

template<class T, class Output>
void fill_window(const Reader& reader, const std::vector<std::size_t>& ids, TimeRange range, Output& out)
{
    if constexpr (PhysicalSample<T>)
        reader.read_physical_into(ids, range, out);
    else
        reader.read_digital_into(ids, range, out);
}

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
    std::int64_t declared_record_count;
    std::uint64_t ignored_tail_bytes;
    bool discontinuous;

    nb::object start_datetime() const
    {
        using namespace std::chrono;
        const auto day = floor<days>(start);
        const year_month_day date{day};
        const hh_mm_ss time{floor<microseconds>(start) - day};
        return nb::module_::import_("datetime")
            .attr("datetime")(int(date.year()), unsigned(date.month()), unsigned(date.day()), time.hours().count(),
                              time.minutes().count(), time.seconds().count(), time.subseconds().count());
    }
};

class WindowArrays
{
    mutable nb::object from_buffer;

public:
    template<class T>
    nb::list views(std::vector<std::unique_ptr<T[]>>& storage, const std::vector<std::span<T>>& rows) const
    {
        nb::list result;
        if (rows.empty()) return result;
        if (!from_buffer.is_valid()) from_buffer = nb::module_::import_("numpy").attr("frombuffer");
        nb::object dtype;
        if constexpr (!std::is_same_v<T, double>) dtype = nb::str(std::is_same_v<T, float> ? "f4" : "i4");
        for (size_t i = 0; i < rows.size(); ++i) {
            // The typed memoryview retains the native allocation independently for each row.
            auto view = owned_array<nb::memview>(std::move(storage[i]), rows[i].size()).cast();
            if constexpr (std::is_same_v<T, double>)
                result.append(from_buffer(view));
            else
                result.append(from_buffer(view, dtype));
        }
        return result;
    }
};

class PythonReader
{
    std::shared_ptr<const Reader> reader_;
    mutable nb::object numpy_empty_;
    mutable nb::object int32_dtype_;

public:
    PythonReader(const std::filesystem::path& path, AnnotationMode mode, bool mapped, const std::string& count_policy)
    {
        if (count_policy != "strict" && count_policy != "infer")
            throw nb::value_error("record_count_policy must be 'strict' or 'infer'");
        nb::gil_scoped_release release;
        reader_ =
            std::make_shared<Reader>(path, mode, mapped ? FileAccess::mapped : FileAccess::positional,
                                     count_policy == "infer" ? RecordCountPolicy::infer : RecordCountPolicy::strict);
    }

    std::shared_ptr<const Reader> get() const
    {
        if (!reader_) throw nb::value_error("Reader is closed");
        return reader_;
    }

    void close() { reader_.reset(); }

    template<class T>
    size_t read_into(const Channel& channel, uint64_t start, Array<T> out) const
    {
    // Keep the file alive if another Python thread calls close() during I/O.
        auto reader = get();
        if (reinterpret_cast<uintptr_t>(out.data()) % alignof(T)) throw nb::value_error("Output array must be aligned");
        auto buffer = std::span<T>(out.data(), out.size());

        nb::gil_scoped_release release;
        return reader->read_at(channel_id(*reader, channel), start, buffer);
    }

    template<class T>
    Array<T> read_samples(const Channel& channel, std::uint64_t start, std::optional<std::uint64_t> count) const
    {
        auto reader = get();
        const auto id = channel_id(*reader, channel);
        const auto total = reader->sample_count(id);
        if (start > total) throw Error("Sample offset out of range");
        const auto length = (std::min)(count.value_or(total - start), total - start);
        if (length > std::vector<T>{}.max_size()) throw Error("Requested sample array too large");

        const auto size = static_cast<std::size_t>(length);
        auto fill = [&](std::span<T> output) {
            nb::gil_scoped_release release;
            reader->read_at(id, start, output);
        };
        if constexpr (std::is_same_v<T, std::int32_t>) {
            // NumPy can request transparent huge pages for large arrays on Linux.
            // Cache np.empty and the resolved dtype to keep short reads cheap too.
            if (!int32_dtype_.is_valid()) {
                const auto numpy = nb::module_::import_("numpy");
                numpy_empty_ = numpy.attr("empty");
                int32_dtype_ = numpy.attr("dtype")("int32");
            }
            auto data = nb::cast<Array<T>>(numpy_empty_(size, int32_dtype_), false);
            fill({data.data(), data.size()});
            return data;
        }
        else {
            auto data = std::make_unique_for_overwrite<T[]>(size ? size : 1);
            fill({data.get(), size});
            return owned_array(std::move(data), size);
        }
    }

    template<class T>
    void window_into(const std::vector<size_t>& channels, TimeRange range, Matrix<T> out) const
    {
        auto reader = get();
        if (channels.size() != out.shape(0)) throw nb::value_error("Expected one output row per channel");
        if (reinterpret_cast<uintptr_t>(out.data()) % alignof(T)) throw nb::value_error("Output array must be aligned");

        auto matrix = MatrixView<T>::row_major({out.data(), out.size()}, out.shape(0), out.shape(1));
        nb::gil_scoped_release release;
        fill_window<T>(*reader, channels, range, matrix);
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

    template<class T>
    nb::object window(const std::vector<size_t>& channels, TimeRange range, const WindowArrays& arrays, bool as_list,
                      nb::object out) const
    {
        if (as_list) {
            if (!out.is_none()) throw nb::value_error("out cannot be used with as_list=True");
            return window_rows<T>(channels, range, arrays);
        }

        auto reader = get();
        std::uint64_t columns = 0;
        if (!channels.empty()) {
            const auto& signals = reader->signals();
            bool mixed_rates = false;
            for (auto id : channels) {
                if (id >= signals.size()) throw Error("Signal index out of range");
                mixed_rates |= signals[id].samples_per_record != signals[channels.front()].samples_per_record;
            }
            if (mixed_rates)
                throw nb::value_error("Selected channels have different sampling rates; pass as_list=True");
            columns = reader->sample_index_at_or_after(channels.front(), range.end) -
                      reader->sample_index_at_or_after(channels.front(), range.begin);
        }
        if (out.is_none()) {
            if (columns && channels.size() > std::vector<T>{}.max_size() / columns)
                throw Error("Requested window matrix too large");
            const auto samples = static_cast<size_t>(columns);
            const auto size = channels.size() * samples;
            std::unique_ptr<T[]> data;
            {
                nb::gil_scoped_release release;
                data = std::make_unique_for_overwrite<T[]>(size ? size : 1);
                auto matrix = MatrixView<T>::row_major({data.get(), size}, channels.size(), samples);
                fill_window<T>(*reader, channels, range, matrix);
            }
            nb::capsule owner(data.get(), [](void* p) noexcept { delete[] static_cast<T*>(p); });
            return Matrix<T>(data.release(), {channels.size(), samples}, owner).cast();
        }
        if (!nb::isinstance(out, nb::module_::import_("numpy").attr("ndarray")))
            throw nb::type_error("out must be a NumPy ndarray");
        Matrix<T> target;
        if (!nb::try_cast(out, target, false))
            throw nb::type_error("out must be a writable C-contiguous matrix with the requested dtype");
        if (target.shape(1) != columns) throw nb::value_error("out has the wrong number of columns");
        window_into(channels, range, target);
        return out;
    }

    template<class T>
    nb::list window_rows(const std::vector<size_t>& channels, TimeRange range, const WindowArrays& arrays) const
    {
        auto reader = get();
        std::vector<std::unique_ptr<T[]>> storage;
        std::vector<std::span<T>> rows;
        rows.reserve(channels.size());
        storage.reserve(channels.size());

        {
            nb::gil_scoped_release release;
            for (auto channel : channels) {
                const auto first = reader->sample_index_at_or_after(channel, range.begin);
                const auto last = reader->sample_index_at_or_after(channel, range.end);
                const auto count = last - first;
                if (count > std::vector<T>{}.max_size()) throw Error("Requested window too large");

                // Give empty arrays a valid address too. Each row has its own lifetime in Python.
                auto data = std::make_unique_for_overwrite<T[]>(count ? count : 1);
                rows.emplace_back(data.get(), static_cast<size_t>(count));
                storage.push_back(std::move(data));
            }
            fill_window<T>(*reader, channels, range, rows);
        }

        return arrays.views(storage, rows);
    }
};

bool use_float32(nb::handle dtype)
{
    if (dtype.is_none()) return false;
    const nb::object numpy_dtype = nb::module_::import_("numpy").attr("dtype");
    const auto requested = numpy_dtype(dtype);
    if (requested.equal(numpy_dtype("float32"))) return true;
    if (requested.equal(numpy_dtype("float64"))) return false;
    throw nb::type_error("Physical output dtype must be native float32 or float64");
}

template<class Sample, class Selector, class Time, class... KeywordOnly>
void bind_windows(nb::class_<PythonReader>& cls, nb::arg selection, nb::arg start, nb::arg stop, KeywordOnly... kw)
{
    using Channels = std::vector<Selector>;
    constexpr bool physical = std::is_same_v<Sample, double>;
    const char* doc =
        "Read [start, stop) as a channels-by-samples matrix on a shared sampling grid. "
        "Pass as_list=True for one native-rate array per channel, or out= to reuse a matrix.";
    auto def_window = [&](const char* name, auto fn, auto... options) {
        if constexpr (sizeof...(kw) == 0)
            cls.def(name, fn, selection, start, stop, options..., nb::kw_only(), "as_list"_a = false,
                    "out"_a = nb::none(), doc);
        else
            cls.def(name, fn, selection, kw..., start, stop, options..., "as_list"_a = false, "out"_a = nb::none(),
                    doc);
    };
    if constexpr (physical) {
        def_window(
            "read_physical_window",
            [arrays = WindowArrays{}](const PythonReader& self, const Channels& channels, Time begin, Time end,
                                      nb::object dtype, bool as_list, nb::object out) {
                const auto& ids = self.channel_ids(channels);
                const auto range = window_range(begin, end);
                if (dtype.is_none() && !out.is_none()) dtype = nb::getattr(out, "dtype", nb::none());
                if (use_float32(dtype)) return self.window<float>(ids, range, arrays, as_list, out);
                return self.window<double>(ids, range, arrays, as_list, out);
            },
            "dtype"_a = nb::none());
    }
    else {
        def_window(
            "read_digital_window", [arrays = WindowArrays{}](const PythonReader& self, const Channels& channels,
                                                             Time begin, Time end, bool as_list, nb::object out) {
                return self.window<Sample>(self.channel_ids(channels), window_range(begin, end), arrays, as_list, out);
            });
    }
    auto bind_into = [&]<class T>() {
        cls.def(
            physical ? "read_physical_window_into" : "read_digital_window_into",
            [](const PythonReader& self, const Channels& channels, Time begin, Time end, Matrix<T> out) {
                self.window_into(self.channel_ids(channels), window_range(begin, end), out);
            },
            selection, kw..., start, stop, "out"_a.noconvert(),
            "Fill a writable C-contiguous matrix in request order. Each selected channel must have "
            "out.shape[1] native samples in [start, stop).");
    };
    bind_into.template operator()<Sample>();
    if constexpr (physical) bind_into.template operator()<float>();
}

template<class Sample>
void bind_sample_reads(nb::class_<PythonReader>& cls, const char* name)
{
    const char* doc =
        "Read a channel by index or unique label. start and count are native samples. "
        "Omit count to read through EOF. The returned array remains usable after close().";
    if constexpr (std::is_same_v<Sample, double>) {
        cls.def(
            name,
            [](const PythonReader& self, const Channel& channel, std::uint64_t start,
               std::optional<std::uint64_t> count, nb::object dtype) -> nb::object {
                if (use_float32(dtype)) return self.read_samples<float>(channel, start, count).cast();
                return self.read_samples<double>(channel, start, count).cast();
            },
            "channel"_a, "start"_a = 0, "count"_a = nb::none(), nb::kw_only(), "dtype"_a = nb::none(), doc);
    }
    else {
        cls.def(name, &PythonReader::read_samples<Sample>, "channel"_a, "start"_a = 0, "count"_a = nb::none(), doc);
    }

    bind_windows<Sample, size_t, std::int64_t>(cls, "channels"_a, "start_ns"_a, "stop_ns"_a);
    bind_windows<Sample, std::string, std::int64_t>(cls, "labels"_a, "start_ns"_a, "stop_ns"_a, nb::kw_only());
    bind_windows<Sample, size_t, double>(cls, "channels"_a, "start_s"_a, "stop_s"_a, nb::kw_only());
    bind_windows<Sample, std::string, double>(cls, "labels"_a, "start_s"_a, "stop_s"_a, nb::kw_only());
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
        .def(nb::new_([](std::string label, std::optional<std::uint32_t> samples_per_record,
                         std::optional<double> sample_rate_hz, std::string unit,
                         std::pair<double, double> physical_range,
                         std::optional<std::pair<std::int32_t, std::int32_t>> digital_range, std::string transducer,
                         std::string prefilter) {
                 if (samples_per_record.has_value() == sample_rate_hz.has_value())
                     throw nb::value_error("Specify exactly one of samples_per_record and sample_rate_hz");

                 const auto& [physical_min, physical_max] = physical_range;
                 SignalSpec signal{.label = std::move(label),
                                   .unit = std::move(unit),
                                   .transducer = std::move(transducer),
                                   .prefilter = std::move(prefilter),
                                   .physical_range = {physical_min, physical_max},
                                   .samples_per_record = samples_per_record.value_or(0)};
                 if (digital_range) {
                     const auto& [digital_min, digital_max] = *digital_range;
                     signal.digital_range = DigitalRange{digital_min, digital_max};
                 }
                 if (sample_rate_hz) return make_rate_signal(std::move(signal), *sample_rate_hz);
                 return nb::cast(std::move(signal));
             }),
             "label"_a, "samples_per_record"_a = nb::none(), nb::kw_only(), "sample_rate_hz"_a = nb::none(),
             "unit"_a = "", "physical_range"_a = std::pair{-1., 1.}, "digital_range"_a = nb::none(),
             "transducer"_a = "", "prefilter"_a = "")
        .def_static("bdf_status", &SignalSpec::bdf_status, "samples_per_record"_a,
                    "Create a BDF/BDF+ Status channel for signed 24-bit digital samples.")
        .def_static(
            "bdf_status", [](double hz) { return make_rate_signal(SignalSpec::bdf_status(0), hz); }, nb::kw_only(),
            "sample_rate_hz"_a, nb::sig("def bdf_status(*, sample_rate_hz: float) -> fastbdf._RateSignal"))
        .def_ro("label", &SignalSpec::label)
        .def_ro("unit", &SignalSpec::unit)
        .def_ro("transducer", &SignalSpec::transducer)
        .def_ro("prefilter", &SignalSpec::prefilter)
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

    auto event_type = nb::module_::import_("collections")
                          .attr("namedtuple")("Event", "onset_s duration_s text", "module"_a = "fastbdf");
    m.attr("Event") = event_type;

    nb::class_<RecordingHeader>(m, "RecordingHeader")
        .def_ro("format", &RecordingHeader::format)
        .def_prop_ro("start", &RecordingHeader::start_datetime, nb::sig("def start(self) -> datetime.datetime"),
                     "Date and time as stored in the file, truncated to microseconds.")
        .def_prop_ro(
            "start_ns", [](const RecordingHeader& h) { return h.start.time_since_epoch().count(); },
            "Full header timestamp in nanoseconds since 1970-01-01, with no time-zone conversion.")
        .def_prop_ro(
            "subsecond_ns", [](const RecordingHeader& h) { return h.subsecond().count(); },
            "Full fractional part of the start time, in nanoseconds.")
        .def_prop_ro("record_duration_ns", [](const RecordingHeader& h) { return h.record_duration.count(); })
        .def_ro("record_count", &RecordingHeader::record_count)
        .def_ro("declared_record_count", &RecordingHeader::declared_record_count)
        .def_ro("ignored_tail_bytes", &RecordingHeader::ignored_tail_bytes)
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
    cls.def(nb::init<const std::filesystem::path&, AnnotationMode, bool, const std::string&>(), "path"_a,
            "annotation_mode"_a = AnnotationMode::all, nb::kw_only(), "mapped"_a = false,
            "record_count_policy"_a = "strict",
            "mapped=False (default) reads by file offset. Set mapped=True to create a read-only memory mapping "
            "at open. Keep the file unchanged until close(). Set record_count_policy='infer' to read all "
            "complete records by file length. The header snapshot reports declared_record_count, record_count "
            "and ignored_tail_bytes.")
        .def("close", &PythonReader::close)
        .def(
            "__enter__",
            [](PythonReader& self) -> PythonReader& {
                self.get();
                return self;
            },
            nb::rv_policy::reference)
        .def(
            "__exit__", [](PythonReader& self, nb::args) { self.close(); },
            nb::sig("def __exit__(self, *args: object) -> None"))
        .def_prop_ro(
            "header",
            [](const PythonReader& self) {
                auto reader = self.get();
                return RecordingHeader{reader->header(), reader->record_count(), reader->declared_record_count(),
                                       reader->ignored_tail_bytes(), reader->discontinuous()};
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
            nb::sig("def annotations(self) -> list[tuple[int, int | None, bytes]]"),
            "List of (onset_ns, duration_ns_or_None, text_bytes).")
        .def_prop_ro(
            "events",
            [event_type](const PythonReader& self) {
                auto reader = self.get();
                nb::list events;
                for (const auto& event : reader->annotations()) {
                    const auto onset = std::chrono::duration<double>(event.onset).count();
                    auto duration =
                        event.duration ? nb::cast(std::chrono::duration<double>(*event.duration).count()) : nb::none();
                    auto text = nb::bytes(event.text.data(), event.text.size()).attr("decode")("utf-8");
                    events.append(event_type(onset, duration, text));
                }
                return events;
            },
            nb::sig("def events(self) -> list[fastbdf.Event]"),
            "List of Event(onset_s, duration_s, text) with UTF-8 decoded strictly. Use annotations for raw bytes.")
        .def(
            "sample_rate",
            [](const PythonReader& self, const Channel& channel) {
                auto r = self.get();
                return r->sample_rate(channel_id(*r, channel));
            },
            "channel"_a)
        .def(
            "sample_count",
            [](const PythonReader& self, const Channel& channel) {
                auto r = self.get();
                return r->sample_count(channel_id(*r, channel));
            },
            "channel"_a)
        .def(
            "record_start_ns",
            [](const PythonReader& self, std::uint64_t record) { return self.get()->record_start(record).count(); },
            "record"_a, "Elapsed nanoseconds from the first record, including recording gaps.")
        .def("read_physical_into", &PythonReader::read_into<double>, "channel"_a, "start"_a, "out"_a.noconvert())
        .def("read_physical_into", &PythonReader::read_into<float>, "channel"_a, "start"_a, "out"_a.noconvert())
        .def("read_digital_into", &PythonReader::read_into<std::int32_t>, "channel"_a, "start"_a, "out"_a.noconvert());

    bind_sample_reads<double>(cls, "read_physical");
    bind_sample_reads<std::int32_t>(cls, "read_digital");
}
