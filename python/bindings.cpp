#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <memory>
#include <numeric>
#include <optional>
#include <span>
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

#include <fastbdf/anonymize.hpp>
#include <fastbdf/python/recording_info.hpp>
#include <fastbdf/reader.hpp>

namespace nb = nanobind;
using namespace nb::literals;
using namespace fastbdf;

void bind_writer(nb::module_& m);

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
    return reader.select(std::get<std::string>(channel));
}

template<class Framework = nb::numpy, class T>
auto owned_array(std::unique_ptr<T[]> data, std::size_t size)
{
    nb::capsule owner(data.get(), [](void* p) noexcept { delete[] static_cast<T*>(p); });
    return nb::ndarray<Framework, T, nb::ndim<1>, nb::c_contig, nb::device::cpu>(data.release(), {size}, owner);
}

template<Sample T>
std::size_t read_samples_at(const Reader& reader, std::size_t id, std::uint64_t start, std::span<T> out)
{
    if constexpr (PhysicalSample<T>)
        return reader.read_physical_at(id, start, out);
    else
        return reader.read_digital_at(id, start, out);
}

using Selection = std::optional<std::variant<std::size_t, std::string, std::vector<Channel>>>;
using PythonRange = std::optional<std::variant<TimeRange, SampleRange>>;

std::uint64_t range_size(const Reader& reader, std::size_t id, const PythonRange& range)
{
    if (!range) return reader.sample_count(id);
    return std::visit([&](auto window) { return reader.sample_count(id, window); }, *range);
}

template<Sample T, class Output>
void fill_window(const Reader& reader, const std::vector<std::size_t>& ids, const PythonRange& range, Output& out)
{
    auto fill = [&](auto window) {
        if constexpr (PhysicalSample<T>)
            reader.read_physical(ids, window, out);
        else
            reader.read_digital(ids, window, out);
    };
    if (range)
        std::visit(fill, *range);
    else
        fill(SampleRange{});
}

template<class T, class Buffer>
Buffer checked_output(nb::handle out)
{
    Buffer target;
    if (!nb::isinstance(out, nb::module_::import_("numpy").attr("ndarray")) || !nb::try_cast(out, target, false))
        throw nb::type_error("Expected a writable C-contiguous NumPy output with the requested dtype and rank");
    if (reinterpret_cast<std::uintptr_t>(target.data()) % alignof(T))
        throw nb::value_error("Output array must be aligned");
    return target;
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
    if (start_ns < 0) throw nb::value_error("start_ns must be nonnegative");
    if (stop_ns < start_ns) throw nb::value_error("stop_ns must be at or after start_ns");
    return {std::chrono::nanoseconds{start_ns}, std::chrono::nanoseconds{stop_ns}};
}

double checked_rate(double hz)
{
    if (!(std::isfinite)(hz) || hz <= 0) throw nb::value_error("sample_rate_hz must be finite and positive");
    return hz;
}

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
        if constexpr (std::same_as<T, float>) dtype = nb::str("f4");
        if constexpr (DigitalSample<T>) dtype = nb::str(std::same_as<T, std::int16_t> ? "i2" : "i4");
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
    std::shared_ptr<Reader> reader_;
    mutable nb::object numpy_empty_;
    mutable nb::object int16_dtype_;
    mutable nb::object int32_dtype_;

public:
    PythonReader(const std::filesystem::path& path, AnnotationMode mode, bool mapped, RecordCountPolicy count_policy)
    {
        nb::gil_scoped_release release;
        reader_ =
            std::make_shared<Reader>(path, ReaderOptions{.annotations = mode,
                                                         .access = mapped ? FileAccess::mapped : FileAccess::positional,
                                                         .record_count_policy = count_policy});
    }

    std::shared_ptr<Reader> get() const
    {
        if (!reader_) throw Error("Reader is closed", Errc::invalid_state);
        return reader_;
    }

    void close() { reader_.reset(); }

    template<class T>
    nb::object read_channel(const Reader& reader, std::size_t id, const PythonRange& range, nb::object out) const
    {
        const auto length = range_size(reader, id, range);
        if (length > std::vector<T>{}.max_size()) throw Error("Requested sample array too large");

        const auto size = static_cast<std::size_t>(length);
        const auto slice = range ? std::get_if<SampleRange>(&*range) : nullptr;
        const auto first = slice   ? slice->start
                           : range ? reader.sample_index_at_or_after(id, std::get<TimeRange>(*range).begin)
                                   : 0;
        auto fill = [&](std::span<T> output) {
            nb::gil_scoped_release release;
            if (read_samples_at(reader, id, first, output) != output.size())
                throw Error("Incomplete channel read", Errc::io);
        };
        if (!out.is_none()) {
            auto target = checked_output<T, Array<T>>(out);
            if (!slice && target.size() != size)
                throw nb::value_error("out length must match the channel sample count");
            if (slice && slice->stop && target.size() < size)
                throw nb::value_error("out is too small for the requested samples");
            const auto copied = (std::min)(target.size(), size);
            fill({target.data(), copied});
            if (copied == target.size()) return out;
            return out[nb::slice(copied)];
        }
        if constexpr (DigitalSample<T>) {
            // NumPy can request transparent huge pages for large arrays on Linux.
            // Cache np.empty and the resolved dtype to keep short reads cheap too.
            constexpr bool narrow = std::same_as<T, std::int16_t>;
            auto& dtype = narrow ? int16_dtype_ : int32_dtype_;
            if (!dtype.is_valid()) {
                const auto numpy = nb::module_::import_("numpy");
                numpy_empty_ = numpy.attr("empty");
                dtype = numpy.attr("dtype")(narrow ? "int16" : "int32");
            }
            auto data = nb::cast<Array<T>>(numpy_empty_(size, dtype), false);
            fill({data.data(), data.size()});
            return data.cast();
        }
        else {
            auto data = std::make_unique_for_overwrite<T[]>(size ? size : 1);
            fill({data.get(), size});
            return owned_array(std::move(data), size).cast();
        }
    }

    template<class T>
    nb::object read(const Selection& channels, const PythonRange& range, const WindowArrays& arrays, bool as_list,
                    nb::object out) const
    {
        // Keep the reader alive if another Python thread closes it while the GIL is released.
        auto reader = get();
        // Reject narrow BDF reads before allocating arrays, even for an empty selection.
        detail::validate_sample_output<T>(detail::format_spec(reader->header().format).sample_bytes);
        std::vector<std::size_t> ids;
        if (!channels) {
            ids.resize(reader->signals().size());
            std::iota(ids.begin(), ids.end(), std::size_t{0});
        }
        else if (auto many = std::get_if<std::vector<Channel>>(&*channels)) {
            ids.reserve(many->size());
            for (const auto& channel : *many)
                ids.push_back(channel_id(*reader, channel));
        }
        else {
            if (as_list) throw nb::value_error("Pass a channel sequence to request a list");
            auto id = std::get_if<std::size_t>(&*channels);
            return read_channel<T>(*reader, id ? *id : reader->select(std::get<std::string>(*channels)), range, out);
        }

        if (nb::isinstance<nb::list>(out)) {
            if (nb::len(out) != ids.size()) throw nb::value_error("Expected one output row per channel");
            std::vector<Array<T>> buffers;
            std::vector<std::span<T>> rows;
            buffers.reserve(ids.size());
            rows.reserve(ids.size());
            for (std::size_t i = 0; i < ids.size(); ++i) {
                const auto& target = buffers.emplace_back(checked_output<T, Array<T>>(out[i]));
                if (target.size() != range_size(*reader, ids[i], range))
                    throw nb::value_error("out row length must match the channel sample count");
                rows.emplace_back(target.data(), target.size());
            }
            {
                nb::gil_scoped_release release;
                fill_window<T>(*reader, ids, range, rows);
            }
            return out;
        }
        if (as_list) {
            if (!out.is_none()) throw nb::value_error("as_list=True requires a list output");
            return window_rows<T>(ids, range, arrays);
        }
        std::uint64_t columns = 0;
        if (!ids.empty()) {
            const auto& signals = reader->signals();
            bool mixed_rates = false;
            for (auto id : ids) {
                if (id >= signals.size()) throw Error("Signal index out of range");
                mixed_rates |= signals[id].samples_per_record != signals[ids.front()].samples_per_record;
            }
            if (mixed_rates)
                throw nb::value_error("Selected channels have different sampling rates; pass as_list=True");
            columns = range_size(*reader, ids.front(), range);
        }
        if (out.is_none()) {
            if (columns && ids.size() > std::vector<T>{}.max_size() / columns)
                throw Error("Requested window matrix too large");
            const auto samples = static_cast<size_t>(columns);
            const auto size = ids.size() * samples;
            std::unique_ptr<T[]> data;
            {
                nb::gil_scoped_release release;
                data = std::make_unique_for_overwrite<T[]>(size ? size : 1);
                auto matrix = MatrixView<T>::row_major({data.get(), size}, ids.size(), samples);
                fill_window<T>(*reader, ids, range, matrix);
            }
            nb::capsule owner(data.get(), [](void* p) noexcept { delete[] static_cast<T*>(p); });
            return Matrix<T>(data.release(), {ids.size(), samples}, owner).cast();
        }
        auto target = checked_output<T, Matrix<T>>(out);
        if (target.shape(0) != ids.size() || target.shape(1) != columns)
            throw nb::value_error("out shape must match the channel and sample counts");
        auto matrix = MatrixView<T>::row_major({target.data(), target.size()}, ids.size(), target.shape(1));
        {
            nb::gil_scoped_release release;
            fill_window<T>(*reader, ids, range, matrix);
        }
        return out;
    }

private:
    template<class T>
    nb::list window_rows(const std::vector<size_t>& channels, const PythonRange& range,
                         const WindowArrays& arrays) const
    {
        auto reader = get();
        std::vector<std::unique_ptr<T[]>> storage;
        std::vector<std::span<T>> rows;
        rows.reserve(channels.size());
        storage.reserve(channels.size());

        {
            nb::gil_scoped_release release;
            for (auto channel : channels) {
                const auto count = range_size(*reader, channel, range);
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

bool use_narrow_dtype(nb::object dtype, nb::handle out, const char* narrow, const char* wide)
{
    if (dtype.is_none() && !out.is_none()) {
        if (nb::isinstance<nb::list>(out)) {
            if (nb::len(out)) dtype = nb::getattr(out[0], "dtype", nb::none());
        }
        else
            dtype = nb::getattr(out, "dtype", nb::none());
    }
    if (dtype.is_none()) return false;
    const nb::object numpy_dtype = nb::module_::import_("numpy").attr("dtype");
    const auto requested = numpy_dtype(dtype);
    if (requested.equal(numpy_dtype(narrow))) return true;
    if (requested.equal(numpy_dtype(wide))) return false;
    throw nb::type_error((std::string("Output dtype must be native ") + narrow + " or " + wide).c_str());
}

} // namespace

NB_MODULE(fastbdf, m)
{
    nb::enum_<Errc>(m, "Errc")
        .value("invalid_argument", Errc::invalid_argument)
        .value("invalid_file", Errc::invalid_file)
        .value("io", Errc::io)
        .value("invalid_state", Errc::invalid_state);

    auto error_type = nb::steal(PyErr_NewException("fastbdf.Error", PyExc_RuntimeError, nullptr));
    if (!error_type.is_valid()) throw nb::python_error();
    m.attr("Error") = error_type;
    nb::register_exception_translator([](const std::exception_ptr& exception, void*) {
        try {
            std::rethrow_exception(exception);
        }
        catch (const Error& error) {
            nb::object type = nb::module_::import_("fastbdf").attr("Error");
            auto instance = type(error.what());
            instance.attr("code") = nb::cast(error.code());
            PyErr_SetObject(type.ptr(), instance.ptr());
        }
    });

    m.attr("BDF_STATUS_LABEL") = bdf_status::label;

    m.def("anonymize", &fastbdf::anonymize, "source"_a, "destination"_a, nb::call_guard<nb::gil_scoped_release>(),
          nb::sig("def anonymize(source: _Path, destination: _Path) -> None"),
          "Create a new file with patient and recording IDs removed and the start reset to 2000-01-01 midnight. "
          "Signal headers, subsecond timing and annotation text are preserved.");
    m.def(
        "anonymize",
        [](const std::filesystem::path& source, bool inplace) {
            if (!inplace) throw nb::value_error("Provide a destination or pass inplace=True");
            nb::gil_scoped_release release;
            fastbdf::anonymize_in_place(source);
        },
        "source"_a, nb::kw_only(), "inplace"_a.noconvert(),
        nb::sig("def anonymize(source: _Path, *, inplace: Literal[True]) -> None"),
        "Replace the original file's identification fields. Requires exclusive use. The edit is not atomic.");

    nb::class_<TimeRange>(m, "TimeRange", "Half-open elapsed time interval in seconds, including recording gaps.")
        .def(nb::new_([](double start_s, double stop_s) { return window_range(start_s, stop_s); }), "start_s"_a,
             "stop_s"_a)
        .def_static(
            "from_ns", [](std::int64_t start_ns, std::int64_t stop_ns) { return window_range(start_ns, stop_ns); },
            "start_ns"_a, "stop_ns"_a)
        .def_prop_ro("start_s", [](TimeRange value) { return std::chrono::duration<double>(value.begin).count(); })
        .def_prop_ro("stop_s", [](TimeRange value) { return std::chrono::duration<double>(value.end).count(); })
        .def_prop_ro("start_ns", [](TimeRange value) { return value.begin.count(); })
        .def_prop_ro("stop_ns", [](TimeRange value) { return value.end.count(); });

    nb::class_<SampleTime>(m, "SampleTime",
                           "Exact elapsed time in nanoseconds: whole_nanoseconds + numerator / denominator.")
        .def_prop_ro("whole_nanoseconds", [](SampleTime t) { return t.whole_nanoseconds.count(); })
        .def_ro("numerator", &SampleTime::numerator)
        .def_ro("denominator", &SampleTime::denominator)
        .def_prop_ro(
            "seconds",
            [](SampleTime t) {
                return (static_cast<double>(t.whole_nanoseconds.count()) +
                        static_cast<double>(t.numerator) / t.denominator) /
                       1e9;
            },
            "Approximate elapsed seconds from the first record, including gaps.");

    nb::class_<SampleRange>(m, "SampleRange", "Half-open native sample indices. Omit stop to read through EOF.")
        .def(nb::new_([](std::uint64_t start, std::optional<std::uint64_t> stop) {
                 if (stop && *stop < start) throw nb::value_error("stop must be at or after start");
                 return SampleRange{start, stop};
             }),
             "start"_a = 0, "stop"_a = nb::none())
        .def_ro("start", &SampleRange::start)
        .def_ro("stop", &SampleRange::stop);

    nb::enum_<AnnotationMode>(m, "AnnotationMode")
        .value("none", AnnotationMode::none)
        .value("lazy", AnnotationMode::lazy)
        .value("all", AnnotationMode::all)
        .value("until_recording_ends", AnnotationMode::until_recording_ends);

    nb::enum_<RecordCountPolicy>(m, "RecordCountPolicy")
        .value("strict", RecordCountPolicy::strict)
        .value("infer", RecordCountPolicy::infer);

    nb::class_<SignalSpec>(m, "Signal")
        .def(nb::new_([](std::string label, double sample_rate_hz, std::string unit,
                         std::pair<double, double> physical_range,
                         std::optional<std::pair<std::int32_t, std::int32_t>> digital_range, std::string transducer,
                         std::string prefilter) {
                 const auto& [physical_min, physical_max] = physical_range;
                 SignalSpec signal{.label = std::move(label),
                                   .unit = std::move(unit),
                                   .transducer = std::move(transducer),
                                   .prefilter = std::move(prefilter),
                                   .physical_range = {physical_min, physical_max},
                                   .sample_rate_hz = checked_rate(sample_rate_hz)};
                 if (digital_range) {
                     const auto& [digital_min, digital_max] = *digital_range;
                     signal.digital_range = DigitalRange{digital_min, digital_max};
                 }
                 return signal;
             }),
             "label"_a, nb::kw_only(), "sample_rate_hz"_a, "unit"_a = "", "physical_range"_a = std::pair{-1., 1.},
             "digital_range"_a = nb::none(), "transducer"_a = "", "prefilter"_a = "")
        .def_static(
            "bdf_status", [](double hz) { return SignalSpec::bdf_status(checked_rate(hz)); }, nb::kw_only(),
            "sample_rate_hz"_a,
            "Create a BioSemi Status signal for the last waveform channel of a BDF or BDF+ recording. "
            "read_digital(BDF_STATUS_LABEL) returns signed 24-bit words in an int32 array. "
            "BioSemi uses bits 0-15 for trigger inputs (words & 0xFFFF) and bits 16-23 for device status "
            "((words & 0xFF0000) >> 16). BDF+ text annotations are stored separately.")
        .def_ro("label", &SignalSpec::label)
        .def_ro("unit", &SignalSpec::unit)
        .def_ro("transducer", &SignalSpec::transducer)
        .def_ro("prefilter", &SignalSpec::prefilter)
        .def_ro("sample_rate_hz", &SignalSpec::sample_rate_hz)
        .def_ro("samples_per_record", &SignalSpec::samples_per_record,
                "Zero for a new signal. The writer computes the count from the rate and the record duration.")
        .def_prop_ro("physical_range",
                     [](const SignalSpec& s) { return std::pair{s.physical_range.min, s.physical_range.max}; })
        .def_prop_ro("digital_range",
                     [](const SignalSpec& s) -> std::optional<std::pair<std::int32_t, std::int32_t>> {
                         if (!s.digital_range) return std::nullopt;
                         return std::pair{s.digital_range->min, s.digital_range->max};
                     })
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

    nb::class_<PythonReader> cls(m, "Reader");
    cls.def(nb::init<const std::filesystem::path&, AnnotationMode, bool, RecordCountPolicy>(), "path"_a,
            "annotation_mode"_a = ReaderOptions{}.annotations, nb::kw_only(), "mapped"_a = false,
            "record_count_policy"_a = RecordCountPolicy::strict,
            "By default, annotations are parsed and cached on first access. "
            "Use annotation_mode=AnnotationMode.all to parse them at open. "
            "mapped=False (default) reads by file offset. Set mapped=True to create a read-only memory mapping "
            "at open. Keep the file unchanged until close(). Set record_count_policy=RecordCountPolicy.infer "
            "to read all complete records by file length. The header snapshot reports declared_record_count, "
            "record_count and ignored_tail_bytes.")
        .def("close", &PythonReader::close)
        .def(
            "refresh", [](PythonReader& self) { return self.get()->refresh(); },
            "Expose appended complete records and return the number added. Only positional, continuous "
            "recordings are supported. Does not refresh software annotations or the declared header count. "
            "Do not call concurrently with other operations on this reader.")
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
                return PythonRecordingInfo{reader->header(), reader->record_count(), reader->declared_record_count(),
                                           reader->ignored_tail_bytes(), reader->discontinuous()};
            },
            "Each access returns an independent RecordingInfo copy. Edits leave the reader and source file unchanged.")
        .def_prop_ro(
            "signals", [](const PythonReader& self) { return signal_snapshot(self.get()->signals()); },
            "Waveform channels in file order. Use enumerate(reader.signals) to get (channel_id, signal) pairs. "
            "Annotation channels are excluded.")
        .def_prop_ro(
            "annotations",
            [](const PythonReader& self) {
                auto reader = self.get();
                nb::gil_scoped_release release;
                // Copy the cached vector while the shared reader is alive, then move its entries into Python.
                return reader->annotations();
            },
            nb::rv_policy::move, "Annotations relative to recording start. Each entry remains valid after close().")
        .def(
            "sample_rate",
            [](const PythonReader& self, const Channel& channel) {
                auto r = self.get();
                return r->sample_rate(channel_id(*r, channel));
            },
            "channel"_a)
        .def(
            "sample_count",
            [](const PythonReader& self, const Channel& channel, const PythonRange& range) {
                auto r = self.get();
                return range_size(*r, channel_id(*r, channel), range);
            },
            "channel"_a, "range"_a = nb::none())
        .def(
            "sample_time",
            [](const PythonReader& self, const Channel& channel, std::uint64_t index) {
                auto reader = self.get();
                return reader->sample_time(channel_id(*reader, channel), index);
            },
            "channel"_a, "index"_a, "Exact elapsed time of a native sample, including recording gaps.")
        .def(
            "sample_index_at_or_after",
            [](const PythonReader& self, const Channel& channel, std::int64_t time_ns) {
                auto reader = self.get();
                return reader->sample_index_at_or_after(channel_id(*reader, channel),
                                                        std::chrono::nanoseconds{time_ns});
            },
            "channel"_a, "time_ns"_a,
            "First sample at or after the elapsed nanoseconds. Gaps advance to the next sample. "
            "Returns the channel sample count past the last sample.")
        .def_prop_ro(
            "record_onsets_ns",
            [](const PythonReader& self) {
                auto reader = self.get();
                const auto& onsets = reader->record_onsets();
                std::vector<std::int64_t> result;
                result.reserve(onsets.size());
                for (auto onset : onsets)
                    result.push_back(onset.count());
                return result;
            },
            "Raw record onsets including the initial subsecond offset. Empty for continuous recordings.")
        .def(
            "record_start_ns",
            [](const PythonReader& self, std::uint64_t record) { return self.get()->record_start(record).count(); },
            "record"_a, "Elapsed nanoseconds from the first record, including recording gaps.")
        .def(
            "read_physical",
            [arrays = WindowArrays{}](const PythonReader& self, const Selection& channels, const PythonRange& range,
                                      nb::object dtype, bool as_list, nb::object out) {
                if (use_narrow_dtype(dtype, out, "float32", "float64"))
                    return self.read<float>(channels, range, arrays, as_list, out);
                return self.read<double>(channels, range, arrays, as_list, out);
            },
            "channels"_a = nb::none(), "range"_a = nb::none(), nb::kw_only(), "dtype"_a = nb::none(),
            "as_list"_a = false, "out"_a = nb::none(),
            "Read calibrated values in file units. Select a channel for a vector or a sequence for a matrix. "
            "Omit channels to read all waveforms. Pass as_list=True or a list of output arrays for mixed rates.")
        .def(
            "read_digital",
            [arrays = WindowArrays{}](const PythonReader& self, const Selection& channels, const PythonRange& range,
                                      nb::object dtype, bool as_list, nb::object out) {
                if (use_narrow_dtype(dtype, out, "int16", "int32"))
                    return self.read<std::int16_t>(channels, range, arrays, as_list, out);
                return self.read<std::int32_t>(channels, range, arrays, as_list, out);
            },
            "channels"_a = nb::none(), "range"_a = nb::none(), nb::kw_only(), "dtype"_a = nb::none(),
            "as_list"_a = false, "out"_a = nb::none(),
            "Read digital codes as int32 by default. EDF and EDF+ also support int16. "
            "An output array supplies the dtype when omitted. "
            "Pass a TimeRange, a SampleRange or omit the range for a full read.");
}
