#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/filesystem.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/variant.h>
#include <nanobind/stl/vector.h>

#include <fastbdf/writer.hpp>

namespace nb = nanobind;
using namespace nb::literals;
using namespace fastbdf;

namespace
{
RecordingInfo recording_info(std::vector<SignalSpec> signals, Format format, std::int64_t duration_ns, nb::object start)
{
    using namespace std::chrono;
    RecordingInfo info{
        .format = format, .start = {}, .record_duration = nanoseconds{duration_ns}, .signals = std::move(signals)};
    if (start.is_none()) {
        info.start = detail::local_now();
    }
    else {
        if (!nb::isinstance(start, nb::module_::import_("datetime").attr("datetime")))
            throw nb::type_error("start must be a datetime.datetime");
        const auto field = [&](const char* name) { return nb::cast<int>(start.attr(name)); };
        // EDF stores the displayed wall time at the recording location.
        info.start = local_days{year{field("year")} / field("month") / field("day")} + hours{field("hour")} +
                     minutes{field("minute")} + seconds{field("second")};
        info.subsecond = microseconds{field("microsecond")};
    }
    return info;
}

template<class T, class... Shape>
using Input = nb::ndarray<nb::numpy, const T, nb::c_contig, nb::device::cpu, Shape...>;

template<class T, class... Shape>
std::span<const T> samples(Input<T, Shape...> input)
{
    if (reinterpret_cast<std::uintptr_t>(input.data()) % alignof(T)) throw nb::value_error("Samples must be aligned");
    return {input.data(), input.size()};
}

struct PythonWriter
{
    std::optional<Writer> writer;

    PythonWriter(const std::filesystem::path& path, const RecordingInfo& info, std::size_t annotation_signals,
                 std::size_t annotation_bytes_per_signal, AnnotationPosition annotation_position)
        : writer(Writer::create(path, info, {annotation_signals, annotation_bytes_per_signal, annotation_position}))
    {
    }

    Writer& get()
    {
        if (!writer) throw nb::value_error("Writer is closed");
        return *writer;
    }

    void finish()
    {
        if (writer) writer->finish();
    }

    void exit(nb::handle exception_type)
    {
        if (exception_type.is_none()) {
            try {
                finish();
            }
            catch (...) {
                writer.reset();
                throw;
            }
        }
        else {
            writer.reset();
        }
    }
};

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
using SignalArray = std::variant<Input<std::int16_t, nb::ndim<1>>, Input<std::int32_t, nb::ndim<1>>,
                                 Input<float, nb::ndim<1>>, Input<double, nb::ndim<1>>>;
} // namespace

void bind_writer(nb::module_& m)
{
    nb::enum_<Format>(m, "Format")
        .value("edf", Format::edf)
        .value("bdf", Format::bdf)
        .value("edf_plus", Format::edf_plus)
        .value("bdf_plus", Format::bdf_plus);
    nb::enum_<AnnotationPosition>(m, "AnnotationPosition")
        .value("start", AnnotationPosition::start)
        .value("middle", AnnotationPosition::middle)
        .value("end", AnnotationPosition::end);
    nb::class_<RecordingInfo>(m, "RecordingInfo")
        .def(nb::new_(&recording_info), "signals"_a, nb::kw_only(), "format"_a, "record_duration_ns"_a = 1'000'000'000,
             "start"_a = nb::none(),
             "Describe the channels in file order. start is a local wall-clock datetime; its UTC offset is not stored.")
        .def_rw("patient", &RecordingInfo::patient)
        .def_rw("recording", &RecordingInfo::recording)
        .def_rw("patient_code", &RecordingInfo::patient_code)
        .def_rw("patient_name", &RecordingInfo::patient_name)
        .def_rw("sex", &RecordingInfo::sex)
        .def_rw("birthdate", &RecordingInfo::birthdate)
        .def_rw("patient_additional", &RecordingInfo::patient_additional)
        .def_rw("admin_code", &RecordingInfo::admin_code)
        .def_rw("technician", &RecordingInfo::technician)
        .def_rw("equipment", &RecordingInfo::equipment)
        .def_rw("recording_additional", &RecordingInfo::recording_additional)
        .def_prop_rw(
            "subsecond_ns", [](const RecordingInfo& info) { return info.subsecond.count(); },
            [](RecordingInfo& info, std::int64_t ns) { info.subsecond = std::chrono::nanoseconds{ns}; });
    nb::class_<PythonWriter> cls(m, "Writer");
    cls.def(
           nb::init<const std::filesystem::path&, const RecordingInfo&, std::size_t, std::size_t, AnnotationPosition>(),
           "path"_a, "info"_a, nb::kw_only(), "annotation_signals"_a = WriterOptions{}.annotation_signals,
           "annotation_bytes_per_signal"_a = WriterOptions{}.annotation_bytes_per_signal,
           "annotation_position"_a = WriterOptions{}.annotation_position,
           "Create or overwrite a recording. Use with or call finish() explicitly.")
        .def(
            "__enter__",
            [](PythonWriter& self) -> PythonWriter& {
                if (self.get().finished()) throw nb::value_error("Writer is closed");
                return self;
            },
            nb::rv_policy::reference)
        .def(
            "__exit__", [](PythonWriter& self, nb::handle type, nb::handle, nb::handle) { self.exit(type); },
            "exc_type"_a.none(), "exc_value"_a.none(), "traceback"_a.none())
        .def("finish", &PythonWriter::finish, "Finalize annotations and record count, then close. Safe to repeat.")
        .def("close", &PythonWriter::finish)
        .def("flush", [](PythonWriter& self) { self.get().flush(); })
        .def_prop_ro("records_written", [](PythonWriter& self) { return self.get().records_written(); })
        .def_prop_ro("finished", [](PythonWriter& self) { return self.writer && self.writer->finished(); })
        .def(
            "write_signals",
            [](PythonWriter& self, const std::vector<SignalArray>& signals) {
                auto& writer = self.get();
                std::vector<Writer::SignalSamples> channels;
                channels.reserve(signals.size());
                for (const auto& signal : signals)
                    channels.push_back(
                        std::visit([](const auto& array) -> Writer::SignalSamples { return samples(array); }, signal));
                writer.write_signals(channels);
            },
            "signals"_a.noconvert(),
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
            "Add a Plus event. Times are nanoseconds relative to the recording start; str is encoded as UTF-8.");
    bind_sample_writes<std::int16_t>(cls);
    bind_sample_writes<std::int32_t>(cls);
    bind_sample_writes<float>(cls);
    bind_sample_writes<double>(cls);
}
