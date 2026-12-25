#include <algorithm>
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

#include <fastbdf/python/recording_info.hpp>
#include <fastbdf/writer.hpp>

namespace nb = nanobind;
using namespace nb::literals;
using namespace fastbdf;

namespace
{
std::chrono::sys_time<std::chrono::nanoseconds> recording_start(nb::handle start)
{
    using namespace std::chrono;
    if (start.is_none()) return system_clock::now();
    if (nb::isinstance<nb::int_>(start)) {
        const auto time = sys_time<nanoseconds>{nanoseconds{nb::cast<std::int64_t>(start)}};
        const auto y = int(year_month_day{floor<days>(time)}.year());
        if (y < 1985 || y > 2084) throw nb::value_error("EDF start year must be 1985 through 2084");
        return time;
    }
    if (!nb::isinstance(start, nb::module_::import_("datetime").attr("datetime")))
        throw nb::type_error("start must be a datetime.datetime or integer Unix nanoseconds");
    const auto field = [&](const char* name) { return nb::cast<int>(start.attr(name)); };
    // Preserve the caller's calendar fields as displayed.
    const auto y = field("year");
    if (y < 1985 || y > 2084) throw nb::value_error("EDF start year must be 1985 through 2084");
    return sys_days{year{y} / field("month") / field("day")} + hours{field("hour")} + minutes{field("minute")} +
           seconds{field("second")} + microseconds{field("microsecond")};
}

PythonRecordingInfo recording_info(std::vector<SignalSpec> signals, Format format, std::int64_t duration_ns,
                                   nb::object start)
{
    return {{.format = format,
             .start = recording_start(start),
             .record_duration = std::chrono::nanoseconds{duration_ns},
             .signals = std::move(signals)}};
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
        if (!writer) throw Error("Writer is closed", Errc::invalid_state);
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

template<class F>
auto with_sample_type(nb::dlpack::dtype dtype, F fn)
{
    if (dtype == nb::dtype<std::int16_t>()) return fn.template operator()<std::int16_t>();
    if (dtype == nb::dtype<std::int32_t>()) return fn.template operator()<std::int32_t>();
    if (dtype == nb::dtype<float>()) return fn.template operator()<float>();
    if (dtype == nb::dtype<double>()) return fn.template operator()<double>();
    throw nb::type_error("Signal dtype must be int16, int32, float32 or float64");
}

template<class T>
std::vector<std::span<const T>> channel_views(const auto& input)
{
    const auto values = aligned_samples<T>(input);
    const auto rows = input.ndim() == 1 ? 1 : input.shape(0);
    const auto cols = input.shape(input.ndim() - 1);
    std::vector<std::span<const T>> channels;
    channels.reserve(rows);
    for (std::size_t i = 0; i < rows; ++i)
        channels.push_back(values.subspan(i * cols, cols));
    return channels;
}

enum class BatchKind
{
    digital,
    physical,
    mixed
};

template<BatchKind Kind>
void write_rows(PythonWriter& self, const std::vector<SignalArray>& signals)
{
    auto& writer = self.get();
    if (signals.empty()) return writer.write_mixed({});
    if constexpr (Kind != BatchKind::mixed) {
        for (const auto& signal : signals) {
            const auto dtype = signal.dtype();
            if constexpr (Kind == BatchKind::digital) {
                if (dtype != nb::dtype<std::int16_t>() && dtype != nb::dtype<std::int32_t>())
                    throw nb::type_error("Expected int16 or int32 digital codes");
            }
            else if (dtype != nb::dtype<float>() && dtype != nb::dtype<double>())
                throw nb::type_error("Expected float32 or float64 physical values");
        }
    }
    const auto dtype = signals.front().dtype();
    if (std::ranges::all_of(signals, [dtype](const auto& signal) { return signal.dtype() == dtype; })) {
        return with_sample_type(dtype, [&]<class T>() {
            std::vector<std::span<const T>> channels;
            channels.reserve(signals.size());
            for (const auto& signal : signals)
                channels.push_back(aligned_samples<T>(signal));
            if constexpr (DigitalSample<T>)
                writer.write_digital(channels);
            else
                writer.write_physical(channels);
        });
    }

    std::vector<Writer::SignalSamples> channels;
    channels.reserve(signals.size());
    for (const auto& signal : signals) {
        channels.push_back(with_sample_type(
            signal.dtype(), [&]<class T>() -> Writer::SignalSamples { return aligned_samples<T>(signal); }));
    }
    writer.write_mixed(channels);
}

template<class T>
void bind_sample_writes(nb::class_<PythonWriter>& cls)
{
    constexpr bool digital = DigitalSample<T>;
    const char* name = digital ? "write_digital" : "write_physical";
    cls.def(
           name,
           [](PythonWriter& self, Input<T> input, std::optional<std::size_t> channel) {
               auto& writer = self.get();
               if (input.ndim() == 2) {
                   if (channel || input.shape(0) != writer.info().signals.size())
                       throw nb::value_error("A matrix must contain every waveform channel in file order");
                   if constexpr (digital)
                       writer.write_digital(channel_views<T>(input));
                   else
                       writer.write_physical(channel_views<T>(input));
                   return;
               }
               if (input.ndim() != 1) throw nb::value_error("Expected a channel or a channel-by-sample matrix");
               const auto values = samples(input);
               if constexpr (digital) {
                   if (channel)
                       writer.write_digital(*channel, values);
                   else
                       writer.write_digital(values);
               }
               else {
                   if (channel)
                       writer.write_physical(*channel, values);
                   else
                       writer.write_physical(values);
               }
           },
           "samples"_a.noconvert(), nb::kw_only(), "channel"_a = nb::none(),
           "Write one channel of the current record or append whole records from a channel-by-sample matrix.")
        .def(
            digital ? "write_digital_record" : "write_physical_record",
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

                if constexpr (digital)
                    writer.write_digital_record(samples(input));
                else
                    writer.write_physical_record(samples(input));
            },
            "samples"_a.noconvert(),
            "Write one channel-major record from a contiguous 1-D array or an equal-rate 2-D matrix.");
}

using Packed = Input<std::uint8_t, nb::ndim<1>>;

std::int64_t annotation_time_ns(double seconds)
{
    const auto ns = std::round(static_cast<long double>(seconds) * 1'000'000'000);
    if (!(ns >= -0x1p63L && ns < 0x1p63L))
        throw nb::value_error("Annotation time must be finite and fit in signed 64-bit nanoseconds");
    return static_cast<std::int64_t>(ns);
}

Annotation make_annotation_ns(std::int64_t onset_ns, std::variant<std::string, nb::bytes> text,
                              std::optional<std::int64_t> duration_ns)
{
    Annotation annotation{.onset = std::chrono::nanoseconds{onset_ns}};
    if (duration_ns) {
        if (*duration_ns < 0) throw nb::value_error("duration_ns must be nonnegative");
        annotation.duration = std::chrono::nanoseconds{*duration_ns};
    }
    if (const auto* raw = std::get_if<nb::bytes>(&text))
        annotation.text.assign(raw->c_str(), raw->size());
    else
        annotation.text = std::get<std::string>(std::move(text));
    if (!std::ranges::all_of(annotation.text, detail::valid_annotation_byte))
        throw nb::value_error("Annotation text contains a forbidden control character");
    return annotation;
}

Annotation make_annotation(double onset_s, std::string text, std::optional<double> duration_s = {})
{
    std::optional<std::int64_t> duration_ns;
    if (duration_s) {
        if (*duration_s < 0) throw nb::value_error("duration_s must be nonnegative");
        duration_ns = annotation_time_ns(*duration_s);
    }
    return make_annotation_ns(annotation_time_ns(onset_s), std::move(text), duration_ns);
}

void bind_annotation(nb::module_& m)
{
    nb::class_<Annotation>(m, "Annotation",
                           "A Plus annotation relative to recording start. Use seconds or integer nanoseconds.")
        .def(nb::new_(&make_annotation), nb::kw_only(), "onset_s"_a, "text"_a, "duration_s"_a = nb::none())
        .def(nb::new_(&make_annotation_ns), nb::kw_only(), "onset_ns"_a, "text"_a, "duration_ns"_a = nb::none())
        .def_prop_ro("onset_ns", [](const Annotation& a) { return a.onset.count(); })
        .def_prop_ro("onset_s", [](const Annotation& a) { return std::chrono::duration<double>(a.onset).count(); })
        .def_prop_ro("duration_ns",
                     [](const Annotation& a) -> std::optional<std::int64_t> {
                         if (a.duration) return a.duration->count();
                         return std::nullopt;
                     })
        .def_prop_ro("duration_s",
                     [](const Annotation& a) -> std::optional<double> {
                         if (a.duration) return std::chrono::duration<double>(*a.duration).count();
                         return std::nullopt;
                     })
        .def_ro("text", &Annotation::text, "Text decoded strictly as UTF-8. Use text_bytes for the original bytes.")
        .def_prop_ro("text_bytes", [](const Annotation& a) { return nb::bytes(a.text.data(), a.text.size()); })
        .def(
            "__eq__",
            [](const Annotation& a, const Annotation& b) {
                return a.onset == b.onset && a.duration == b.duration && a.text == b.text;
            },
            nb::is_operator(), nb::sig("def __eq__(self, other: object, /) -> bool"))
        .def("__repr__", [](const Annotation& a) {
            return nb::str("Annotation(onset_ns={}, text={!r}, duration_ns={})")
                .format(a.onset.count(), nb::bytes(a.text.data(), a.text.size()),
                        a.duration ? nb::cast(a.duration->count()) : nb::none());
        });
}

using AnnotationInput =
    std::variant<Annotation, std::pair<double, std::string>, std::tuple<double, std::optional<double>, std::string>>;
using RecordingArray = nb::ndarray<nb::numpy, nb::ro, nb::c_contig, nb::device::cpu>;

void write_recording(const std::filesystem::path& path, const RecordingArray& data, double sample_rate_hz,
                     std::optional<std::vector<std::string>> labels, std::string unit,
                     std::vector<AnnotationInput> annotations, std::optional<Format> format, nb::object start)
{
    if (data.ndim() != 1 && data.ndim() != 2)
        throw nb::value_error("Expected a single channel or a (channels, samples) matrix");
    if (!data.size()) throw nb::value_error("Expected at least one channel and one sample");
    // Python distinguishes an explicit empty list from labels=None.
    if (labels && labels->empty()) throw nb::value_error("Expected one label per channel");
    WriteMetadata metadata{.unit = std::move(unit), .format = format, .start = recording_start(start)};
    if (labels) metadata.labels = std::move(*labels);
    metadata.annotations.reserve(annotations.size());
    for (auto& input : annotations) {
        if (auto annotation = std::get_if<Annotation>(&input))
            metadata.annotations.push_back(std::move(*annotation));
        else if (auto pair = std::get_if<1>(&input))
            metadata.annotations.push_back(make_annotation(pair->first, std::move(pair->second)));
        else {
            auto& [onset, duration, text] = std::get<2>(input);
            metadata.annotations.push_back(make_annotation(onset, std::move(text), duration));
        }
    }
    with_sample_type(data.dtype(), [&]<class T>() {
        fastbdf::write(path, channel_views<T>(data), sample_rate_hz, std::move(metadata));
    });
}
} // namespace

void bind_writer(nb::module_& m)
{
    bind_annotation(m);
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
        .def_prop_ro(
            "signals", [](const PythonRecordingInfo& info) { return signal_snapshot(info.signals); },
            "A tuple of waveform signals in file order. Use add_signal to append to this configuration.")
        .def(
            "add_signal", [](PythonRecordingInfo& info, SignalSpec signal) { info.add_signal(std::move(signal)); },
            "signal"_a, "Append a waveform signal. Opening a writer recalculates samples per record.")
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
                if (self.closed()) throw Error("Writer is closed", Errc::invalid_state);
                return self;
            },
            nb::rv_policy::reference)
        .def(
            "__exit__", [](PythonWriter& self, nb::handle type, nb::handle, nb::handle) { self.exit(type); },
            "exc_type"_a.none(), "exc_value"_a.none(), "traceback"_a.none())
        .def("close", &PythonWriter::close,
             "Check for pending annotations and finalize the record count, then close. Safe to repeat. "
             "A waveform recording with no samples or annotations closes with zero records.")
        .def(
            "flush", [](PythonWriter& self) { self.get().flush(); },
            "Flush complete records and annotations. The header count stays unknown until close(). "
            "If annotations still need space, raise RuntimeError and keep them for subsequent records.")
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
        .def_prop_ro("signals", [](PythonWriter& self) { return signal_snapshot(self.get().info().signals); })
        .def_prop_ro("records_written", [](PythonWriter& self) { return self.get().records_written(); })
        .def_prop_ro("closed", &PythonWriter::closed, "True when the output file is closed.")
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
            [](PythonWriter& self, const Annotation& annotation) { self.get().add_annotation(annotation); },
            "annotation"_a, "Append an annotation, preserving its integer times and original text bytes.")
        .def(
            "add_annotation",
            [](PythonWriter& self, double onset_s, std::string text, std::optional<double> duration_s) {
                self.get().add_annotation(make_annotation(onset_s, std::move(text), duration_s));
            },
            nb::kw_only(), "onset_s"_a, "text"_a, "duration_s"_a = nb::none(),
            "Add a UTF-8 annotation in seconds relative to recording start, rounded to the nearest nanosecond.")
        .def(
            "add_annotation",
            [](PythonWriter& self, std::int64_t onset_ns, std::variant<std::string, nb::bytes> text,
               std::optional<std::int64_t> duration_ns) {
                self.get().add_annotation(make_annotation_ns(onset_ns, std::move(text), duration_ns));
            },
            nb::kw_only(), "onset_ns"_a, "text"_a, "duration_ns"_a = nb::none(),
            "Add an annotation in integer nanoseconds. Pass raw bytes or a string to encode as UTF-8.");

    bind_sample_writes<std::int16_t>(cls);
    bind_sample_writes<std::int32_t>(cls);
    bind_sample_writes<float>(cls);
    bind_sample_writes<double>(cls);
    cls.def("write_digital", &write_rows<BatchKind::digital>, "samples"_a.noconvert(),
            nb::sig("def write_digital(self, samples: collections.abc.Sequence[numpy.typing.NDArray[numpy.int16] | "
                    "numpy.typing.NDArray[numpy.int32]]) -> None"),
            "Append complete records of digital codes, one array per waveform channel.")
        .def("write_physical", &write_rows<BatchKind::physical>, "samples"_a.noconvert(),
             nb::sig("def write_physical(self, samples: collections.abc.Sequence[numpy.typing.NDArray[numpy.float32] | "
                     "numpy.typing.NDArray[numpy.float64]]) -> None"),
             "Append complete records of physical values, one array per waveform channel.")
        .def("write_mixed", &write_rows<BatchKind::mixed>, "signals"_a.noconvert(),
             nb::sig("def write_mixed(self, signals: collections.abc.Sequence[numpy.typing.NDArray[numpy.int16] | "
                     "numpy.typing.NDArray[numpy.int32] | numpy.typing.NDArray[numpy.float32] | "
                     "numpy.typing.NDArray[numpy.float64]]) -> None"),
             "Append channels with different sample kinds. Integer rows contain codes and floating rows contain "
             "physical values.");

    m.def("write", &write_recording, "path"_a, "data"_a, nb::kw_only(), "sample_rate_hz"_a, "labels"_a = nb::none(),
          "unit"_a = "", "annotations"_a = nb::tuple(), "format"_a = nb::none(), "start"_a = nb::none(),
          nb::sig("def write(path: _Path, data: numpy.typing.NDArray[numpy.int16 | numpy.int32 | numpy.float32 | "
                  "numpy.float64], *, sample_rate_hz: float, labels: collections.abc.Sequence[str] | None = None, "
                  "unit: str = '', annotations: collections.abc.Sequence[fastbdf.Annotation | tuple[float, str] | "
                  "tuple[float, float | None, str]] = (), "
                  "format: fastbdf.Format | None = None, start: datetime.datetime | int | None = None) -> None"),
          "Create or overwrite a recording from one channel or a (channels, samples) NumPy matrix. "
          "Use digital integers or physical floats. The .edf and .bdf extensions select EDF+ and BDF+. "
          "Supply whole records using Writer's default duration and annotation capacity. "
          "Pass Annotation objects or tuples of (onset_s, text) or (onset_s, duration_s, text).");
}
