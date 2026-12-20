#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/filesystem.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/pair.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/tuple.h>
#include <nanobind/stl/variant.h>
#include <nanobind/stl/vector.h>

#include <fastbdf/detail/recording_plan.hpp>
#include <fastbdf/python/recording_info.hpp>
#include <fastbdf/writer.hpp>

namespace nb = nanobind;
using namespace nb::literals;
using namespace fastbdf;

namespace
{
PythonRecordingInfo recording_info(std::vector<SignalSpec> signals, Format format, std::int64_t duration_ns,
                                   nb::object start)
{
    using namespace std::chrono;
    PythonRecordingInfo info{
        {.format = format, .record_duration = nanoseconds{duration_ns}, .signals = std::move(signals)}};

    if (nb::isinstance<nb::int_>(start)) {
        info.start = sys_time<nanoseconds>{nanoseconds{nb::cast<std::int64_t>(start)}};
        const auto y = int(year_month_day{floor<days>(info.start)}.year());
        if (y < 1985 || y > 2084) throw nb::value_error("EDF start year must be 1985 through 2084");
    }
    else if (!start.is_none()) {
        if (!nb::isinstance(start, nb::module_::import_("datetime").attr("datetime")))
            throw nb::type_error("start must be a datetime.datetime or integer Unix nanoseconds");
        const auto field = [&](const char* name) { return nb::cast<int>(start.attr(name)); };
        // Preserve the caller's calendar fields as displayed.
        const auto y = field("year");
        if (y < 1985 || y > 2084) throw nb::value_error("EDF start year must be 1985 through 2084");
        info.start = sys_days{year{y} / field("month") / field("day")} + hours{field("hour")} +
                     minutes{field("minute")} + seconds{field("second")} + microseconds{field("microsecond")};
    }
    return info;
}

nb::object start_datetime(const PythonRecordingInfo& info)
{
    using namespace std::chrono;
    const auto day = floor<days>(info.start);
    const year_month_day date{day};
    const hh_mm_ss time{floor<microseconds>(info.start) - day};
    return nb::module_::import_("datetime")
        .attr("datetime")(int(date.year()), unsigned(date.month()), unsigned(date.day()), time.hours().count(),
                          time.minutes().count(), time.seconds().count(), time.subseconds().count());
}

template<class T, class... Shape>
using Input = nb::ndarray<nb::numpy, const T, nb::c_contig, nb::device::cpu, Shape...>;

template<class T>
std::span<const T> aligned_samples(const auto& input)
{
    if (reinterpret_cast<std::uintptr_t>(input.data()) % alignof(T)) throw nb::value_error("Samples must be aligned");
    return {static_cast<const T*>(input.data()), input.size()};
}

template<class T, class... Shape>
std::span<const T> samples(const Input<T, Shape...>& input)
{
    return aligned_samples<T>(input);
}

struct PythonWriter
{
    std::optional<Writer> writer;

    PythonWriter(const std::filesystem::path& path, const RecordingInfo& info, std::size_t annotation_signals,
                 std::size_t annotation_bytes_per_signal, AnnotationPosition annotation_position,
                 NonFinitePolicy non_finite)
        : writer(Writer::create(path, info,
                                {annotation_signals, annotation_bytes_per_signal, annotation_position, non_finite}))
    {
    }

    Writer& get()
    {
        if (!writer) throw nb::value_error("Writer is closed");
        return *writer;
    }

    bool closed() const noexcept { return !writer || !writer->is_open(); }

    void close()
    {
        if (writer) writer->close();
    }

    void exit(nb::handle exception_type)
    {
        if (!exception_type.is_none()) {
            // Let the noexcept destructor finalize without masking the Python exception.
            writer.reset();
            return;
        }
        try {
            close();
        }
        catch (...) {
            writer.reset();
            throw;
        }
    }
};

using SignalArray = nb::ndarray<nb::numpy, nb::ro, nb::ndim<1>, nb::c_contig, nb::device::cpu>;
using SignalMatrix = nb::ndarray<nb::numpy, nb::ro, nb::ndim<2>, nb::c_contig, nb::device::cpu>;

template<class F>
auto with_sample_type(nb::dlpack::dtype dtype, F fn)
{
    if (dtype == nb::dtype<std::int16_t>()) return fn.template operator()<std::int16_t>();
    if (dtype == nb::dtype<std::int32_t>()) return fn.template operator()<std::int32_t>();
    if (dtype == nb::dtype<float>()) return fn.template operator()<float>();
    if (dtype == nb::dtype<double>()) return fn.template operator()<double>();
    throw nb::type_error("Signal dtype must be int16, int32, float32 or float64");
}

void write_signal_matrix(PythonWriter& self, const SignalMatrix& input)
{
    auto& writer = self.get();
    const auto rows = input.shape(0);
    const auto cols = input.shape(1);
    if (rows != writer.info().signals.size()) throw nb::value_error("Expected one matrix row per waveform channel");

    with_sample_type(input.dtype(), [&]<class T>() {
        const auto values = aligned_samples<T>(input);
        std::vector<std::span<const T>> channels;
        channels.reserve(rows);
        for (std::size_t i = 0; i < rows; ++i)
            channels.push_back(values.subspan(i * cols, cols));
        writer.write_signals(channels);
    });
}

void write_signals(PythonWriter& self, const std::vector<SignalArray>& signals)
{
    auto& writer = self.get();
    if (signals.empty()) return writer.write_signals({});

    const auto dtype = signals.front().dtype();
    if (std::ranges::all_of(signals, [dtype](const auto& signal) { return signal.dtype() == dtype; })) {
        return with_sample_type(dtype, [&]<class T>() {
            std::vector<std::span<const T>> channels;
            channels.reserve(signals.size());
            for (const auto& signal : signals)
                channels.push_back(aligned_samples<T>(signal));
            writer.write_signals(channels);
        });
    }

    std::vector<Writer::SignalSamples> channels;
    channels.reserve(signals.size());
    for (const auto& signal : signals) {
        channels.push_back(with_sample_type(
            signal.dtype(), [&]<class T>() -> Writer::SignalSamples { return aligned_samples<T>(signal); }));
    }
    writer.write_signals(channels);
}

template<class T>
void bind_sample_writes(nb::class_<PythonWriter>& cls)
{
    cls.def(
           "write_samples",
           [](PythonWriter& self, Input<T, nb::ndim<1>> input, std::optional<std::size_t> channel) {
               auto& writer = self.get();
               const auto values = samples(input);
               if (channel)
                   writer.write_samples(*channel, values);
               else
                   writer.write_samples(values);
           },
           "samples"_a.noconvert(), nb::kw_only(), "channel"_a = nb::none(),
           "Write one channel of the current record, in file order. Integer inputs are digital codes; floats are "
           "physical values.")
        .def(
            "write_record",
            [](PythonWriter& self, Input<T> input) {
                auto& writer = self.get();
                if (input.ndim() == 2) {
                    const auto& channels = writer.info().signals;
                    if (input.shape(0) != channels.size() ||
                        !std::ranges::all_of(channels, [&](const SignalSpec& signal) {
                            return input.shape(1) == signal.samples_per_record;
                        }))
                        throw nb::value_error(
                            "Expected a (channels, samples_per_record) matrix matching the recording");
                }
                else if (input.ndim() != 1)
                    throw nb::value_error("Expected a flat record or a channel-by-sample matrix");

                writer.write_record(samples(input));
            },
            "samples"_a.noconvert(),
            "Write one channel-major record from a contiguous 1-D array or an equal-rate 2-D matrix.");
}

using Packed = Input<std::uint8_t, nb::ndim<1>>;

std::chrono::nanoseconds event_time(double seconds)
{
    const auto ns = std::round(static_cast<long double>(seconds) * 1'000'000'000);
    if (!(ns >= -0x1p63L && ns < 0x1p63L))
        throw nb::value_error("Event time must be finite and fit in signed 64-bit nanoseconds");
    return std::chrono::nanoseconds{static_cast<std::int64_t>(ns)};
}

Annotation make_event(double onset_s, std::string text, std::optional<double> duration_s = {})
{
    Annotation event{.onset = event_time(onset_s), .text = std::move(text)};
    if (!std::ranges::all_of(event.text, detail::valid_annotation_byte))
        throw nb::value_error("Event text contains a control character forbidden in EDF+ annotations");
    if (duration_s) {
        if (*duration_s < 0) throw nb::value_error("duration_s must be nonnegative");
        event.duration = event_time(*duration_s);
    }
    return event;
}

Format format_from_path(const std::filesystem::path& path)
{
    auto extension = path.extension().string();
    for (auto& c : extension)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (extension == ".edf") return Format::edf_plus;
    if (extension == ".bdf") return Format::bdf_plus;
    throw nb::value_error("Use an .edf or .bdf filename or specify format explicitly");
}

template<class T>
PhysicalRange sample_range(std::span<const T> channel, Format format)
{
    detail::validate_finite_samples(channel);
    const auto [low, high] = std::ranges::minmax(channel);
    if constexpr (DigitalSample<T>) {
        const auto range = detail::format_spec(format).digital_range;
        if (low < range.min || high > range.max)
            throw nb::value_error("Digital sample outside the selected file format's range");
        return {static_cast<double>(range.min), static_cast<double>(range.max)};
    }
    else {
        if (low == high) {
            if (low == 0) return {0, 1};
            return low > 0 ? PhysicalRange{0, detail::physical_bound(high, true)}
                           : PhysicalRange{detail::physical_bound(low, false), 0};
        }
        return {detail::physical_bound(low, false), detail::physical_bound(high, true)};
    }
}

using EventInput = std::variant<std::pair<double, std::string>, std::tuple<double, std::optional<double>, std::string>>;
using RecordingArray = nb::ndarray<nb::numpy, nb::ro, nb::c_contig, nb::device::cpu>;

void write_recording(const std::filesystem::path& path, const RecordingArray& data, double sample_rate_hz,
                     std::optional<std::vector<std::string>> labels, const std::string& unit,
                     std::vector<EventInput> events, std::optional<Format> format, nb::object start)
{
    if (data.ndim() != 1 && data.ndim() != 2)
        throw nb::value_error("Expected a single channel or a (channels, samples) matrix");
    const auto rows = data.ndim() == 1 ? 1 : data.shape(0);
    const auto cols = data.shape(data.ndim() - 1);
    if (!rows || !cols) throw nb::value_error("Expected at least one channel and one sample");
    if (labels && labels->size() != rows) throw nb::value_error("Expected one label per channel");
    const auto selected = format ? *format : format_from_path(path);
    const bool plus = selected == Format::edf_plus || selected == Format::bdf_plus;
    if (!plus && !events.empty()) throw nb::value_error("Events require EDF+ or BDF+");

    auto info = recording_info({}, selected, 0, start);
    std::vector<Annotation> annotations;
    annotations.reserve(events.size());
    for (auto& input : events) {
        if (auto pair = std::get_if<0>(&input))
            annotations.push_back(make_event(pair->first, std::move(pair->second)));
        else {
            auto& [onset, duration, text] = std::get<1>(input);
            annotations.push_back(make_event(onset, std::move(text), duration));
        }
    }
    const auto grid = detail::record_grid(info, rows, cols, sample_rate_hz, annotations);
    info.record_duration = grid.duration;
    const WriterOptions options{.annotation_bytes_per_signal = grid.annotation_bytes};

    with_sample_type(data.dtype(), [&]<class T>() {
        const auto values = aligned_samples<T>(data);
        std::vector<std::span<const T>> channels;
        channels.reserve(rows);
        info.signals.reserve(rows);
        for (std::size_t i = 0; i < rows; ++i) {
            const auto channel = values.subspan(i * cols, cols);
            channels.push_back(channel);
            info.add_signal({.label = labels ? std::move((*labels)[i]) : "Ch" + std::to_string(i + 1),
                             .unit = unit,
                             .physical_range = sample_range(channel, selected),
                             .sample_rate_hz = sample_rate_hz});
        }
        // Validate the entire input before Writer::create opens the destination for truncation.
        auto writer = Writer::create(path, std::move(info), options);
        for (auto& event : annotations)
            writer.add_annotation(std::move(event));
        writer.write_signals(channels);
        writer.close();
    });
}
} // namespace

void bind_writer(nb::module_& m)
{
    m.attr("AUTO_RECORD_DURATION") = auto_record_duration.count();

    nb::enum_<Format>(m, "Format")
        .value("edf", Format::edf)
        .value("bdf", Format::bdf)
        .value("edf_plus", Format::edf_plus)
        .value("bdf_plus", Format::bdf_plus);

    nb::enum_<AnnotationPosition>(m, "AnnotationPosition")
        .value("start", AnnotationPosition::start)
        .value("middle", AnnotationPosition::middle)
        .value("end", AnnotationPosition::end);

    nb::enum_<NonFinitePolicy>(m, "NonFinitePolicy")
        .value("reject", NonFinitePolicy::reject)
        .value("clamp", NonFinitePolicy::clamp);

    nb::class_<PythonRecordingInfo>(m, "RecordingInfo")
        .def(nb::new_(&recording_info), "signals"_a, nb::kw_only(), "format"_a,
             "record_duration_ns"_a = auto_record_duration.count(), "start"_a = nb::none(),
             "Omit record_duration_ns for the smallest compatible whole number of seconds, "
             "or zero for annotation-only files. "
             "Automatic selection allows a rate approximation error below 1e-12 Hz. "
             "An explicit duration must give a whole number of samples for each signal. "
             "start defaults to the current UTC time. Pass a datetime's displayed calendar fields or integer Unix "
             "nanoseconds.")
        .def_ro("format", &PythonRecordingInfo::format)
        .def_ro("signals", &PythonRecordingInfo::signals)
        .def_prop_ro("start", &start_datetime, nb::sig("def start(self) -> datetime.datetime"),
                     "Date and time truncated to microseconds.")
        .def_prop_ro(
            "start_ns", [](const PythonRecordingInfo& info) { return info.start.time_since_epoch().count(); },
            "Full timestamp in nanoseconds since 1970-01-01, with no time-zone conversion.")
        .def_ro("record_count", &PythonRecordingInfo::record_count)
        .def_ro("declared_record_count", &PythonRecordingInfo::declared_record_count)
        .def_ro("ignored_tail_bytes", &PythonRecordingInfo::ignored_tail_bytes)
        .def_ro("discontinuous", &PythonRecordingInfo::discontinuous)
        .def_rw("patient", &PythonRecordingInfo::patient)
        .def_rw("recording", &PythonRecordingInfo::recording)
        .def_rw("patient_code", &PythonRecordingInfo::patient_code)
        .def_rw("patient_name", &PythonRecordingInfo::patient_name)
        .def_rw("sex", &PythonRecordingInfo::sex)
        .def_rw("birthdate", &PythonRecordingInfo::birthdate)
        .def_rw("patient_additional", &PythonRecordingInfo::patient_additional)
        .def_rw("admin_code", &PythonRecordingInfo::admin_code)
        .def_rw("technician", &PythonRecordingInfo::technician)
        .def_rw("equipment", &PythonRecordingInfo::equipment)
        .def_rw("recording_additional", &PythonRecordingInfo::recording_additional)
        .def_prop_rw(
            "record_duration_ns", [](const PythonRecordingInfo& info) { return info.record_duration.count(); },
            [](PythonRecordingInfo& info, std::int64_t ns) { info.record_duration = std::chrono::nanoseconds{ns}; })
        .def_prop_rw(
            "subsecond_ns", [](const PythonRecordingInfo& info) { return info.subsecond().count(); },
            [](PythonRecordingInfo& info, std::int64_t ns) {
                using namespace std::chrono;
                if (ns < 0 || nanoseconds{ns} >= seconds{1}) throw nb::value_error("subsecond_ns must be in [0, 1e9)");
                info.start = floor<seconds>(info.start) + nanoseconds{ns};
            });

    nb::class_<PythonWriter> cls(m, "Writer");
    cls.def(nb::init<const std::filesystem::path&, const PythonRecordingInfo&, std::size_t, std::size_t,
                     AnnotationPosition, NonFinitePolicy>(),
            "path"_a, "info"_a, nb::kw_only(), "annotation_signals"_a = WriterOptions{}.annotation_signals,
            "annotation_bytes_per_signal"_a = WriterOptions{}.annotation_bytes_per_signal,
            "annotation_position"_a = WriterOptions{}.annotation_position, "non_finite"_a = WriterOptions{}.non_finite,
            "Create or overwrite a recording. Use with or call close() explicitly. "
            "By default NaN and infinity raise an error. With NonFinitePolicy.clamp, NaN and negative infinity "
            "map to the lower physical endpoint and positive infinity to the upper.")
        .def(
            "__enter__",
            [](PythonWriter& self) -> PythonWriter& {
                if (self.closed()) throw nb::value_error("Writer is closed");
                return self;
            },
            nb::rv_policy::reference)
        .def(
            "__exit__", [](PythonWriter& self, nb::handle type, nb::handle, nb::handle) { self.exit(type); },
            "exc_type"_a.none(), "exc_value"_a.none(), "traceback"_a.none())
        .def("close", &PythonWriter::close,
             "Finalize annotations and record count, then close. Safe to repeat. "
             "A waveform recording with no samples or events closes with zero records.")
        .def("flush", [](PythonWriter& self) { self.get().flush(); })
        .def_prop_ro(
            "info",
            [](PythonWriter& self) {
                const auto& writer = self.get();
                const auto count = writer.records_written();
                const auto declared = writer.is_open() ? -1 : static_cast<std::int64_t>(count);
                return PythonRecordingInfo{writer.info(), count, declared};
            },
            "Each access returns an independent RecordingInfo copy. Edits leave the open writer unchanged.")
        .def_prop_ro("record_duration_ns", [](PythonWriter& self) { return self.get().info().record_duration.count(); })
        .def_prop_ro("signals", [](PythonWriter& self) { return self.get().info().signals; })
        .def_prop_ro("records_written", [](PythonWriter& self) { return self.get().records_written(); })
        .def_prop_ro("closed", &PythonWriter::closed, "True when the output file is closed.")
        // A matrix is also a sequence of rows. Try the whole array first.
        .def("write_signals", &write_signal_matrix, "signals"_a.noconvert(),
             nb::sig("def write_signals(self, signals: numpy.typing.NDArray[numpy.int16 | numpy.int32 | "
                     "numpy.float32 | numpy.float64]) -> None"),
             "Append whole records from an aligned, C-contiguous (channels, samples) matrix in file order. "
             "All channels must have the same sample rate.")
        .def("write_signals", &write_signals, "signals"_a.noconvert(),
             nb::sig("def write_signals(self, signals: collections.abc.Sequence[numpy.typing.NDArray[numpy.int16] | "
                     "numpy.typing.NDArray[numpy.int32] | numpy.typing.NDArray[numpy.float32] | "
                     "numpy.typing.NDArray[numpy.float64]]) -> None"),
             "Append one 1-D C-contiguous, aligned array per waveform channel in file order. Each array must "
             "contain the same number of whole records at its native rate. Integers are digital codes and floats "
             "are physical values in the channel's unit.")
        .def(
            "write_packed_record",
            [](PythonWriter& self, Packed data) { self.get().write_packed_record(std::as_bytes(samples(data))); },
            "data"_a.noconvert(), "Write one complete record of packed little-endian waveform bytes.")
        .def(
            "write_packed_records",
            [](PythonWriter& self, Packed data) { self.get().write_packed_records(std::as_bytes(samples(data))); },
            "data"_a.noconvert(), "Write consecutive complete records of packed little-endian waveform bytes.")
        .def(
            "add_annotation",
            [](PythonWriter& self, std::int64_t onset_ns, nb::object text, std::optional<std::int64_t> duration_ns) {
                Annotation event{.onset = std::chrono::nanoseconds{onset_ns}};
                if (duration_ns) event.duration = std::chrono::nanoseconds{*duration_ns};

                if (nb::isinstance<nb::bytes>(text)) {
                    auto raw = nb::borrow<nb::bytes>(text);
                    event.text.assign(raw.c_str(), raw.size());
                }
                else if (nb::isinstance<nb::str>(text))
                    event.text = nb::cast<std::string>(text);
                else
                    throw nb::type_error("Annotation text must be str or bytes");

                self.get().add_annotation(std::move(event));
            },
            "onset_ns"_a, "text"_a, nb::kw_only(), "duration_ns"_a = nb::none(),
            nb::sig("def add_annotation(self, onset_ns: int, text: str | bytes, *, duration_ns: int | None = None) -> "
                    "None"),
            "Add a Plus event. Times are nanoseconds relative to the recording start; str is encoded as UTF-8.")
        .def(
            "add_event",
            [](PythonWriter& self, double onset_s, nb::str text, std::optional<double> duration_s) {
                self.get().add_annotation(make_event(onset_s, nb::cast<std::string>(text), duration_s));
            },
            "onset_s"_a, "text"_a, nb::kw_only(), "duration_s"_a = nb::none(),
            "Add a UTF-8 Plus event in seconds relative to recording start, rounded to the nearest nanosecond.");

    bind_sample_writes<std::int16_t>(cls);
    bind_sample_writes<std::int32_t>(cls);
    bind_sample_writes<float>(cls);
    bind_sample_writes<double>(cls);

    m.def("write", &write_recording, "path"_a, "data"_a, nb::kw_only(), "sample_rate_hz"_a, "labels"_a = nb::none(),
          "unit"_a = "", "events"_a = nb::tuple(), "format"_a = nb::none(), "start"_a = nb::none(),
          nb::sig("def write(path: _Path, data: numpy.typing.NDArray[numpy.int16 | numpy.int32 | numpy.float32 | "
                  "numpy.float64], *, sample_rate_hz: float, labels: collections.abc.Sequence[str] | None = None, "
                  "unit: str = '', events: collections.abc.Sequence[tuple[float, str] | tuple[float, float | None, "
                  "str]] = (), "
                  "format: fastbdf.Format | None = None, start: datetime.datetime | int | None = None) -> None"),
          "Create or overwrite a recording from one channel or a (channels, samples) NumPy matrix. "
          "Use digital integers or physical floats. The .edf and .bdf extensions select EDF+ and BDF+. "
          "Events are (onset_s, text) or (onset_s, duration_s, text).");
}
