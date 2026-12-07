# fastbdf

[中文](README.md) · English

[![Interoperability tests](https://github.com/miyanyan/fastbdf/actions/workflows/interop.yml/badge.svg?branch=main)](https://github.com/miyanyan/fastbdf/actions/workflows/interop.yml)

fastbdf is a header-only C++20 library for reading and writing EDF/BDF signals and EDF+/BDF+ events. Read by sample index or request a time window across channels with different sampling rates. Each channel keeps its original samples and physical unit. Both the C++ and Python APIs support reading and writing. The Python API works with NumPy arrays. [Apache-2.0 license](LICENSE)

## Install for C++

Use a C++20 compiler and standard library with chrono time-zone and formatting support. The library has no third-party runtime dependencies. You can add `include/` to your header search path directly. With CMake 3.25 or later, choose the setup that matches your project.

**Vendored source** · Place the checkout at `external/fastbdf` and link your target.

```cmake
add_subdirectory(external/fastbdf)
target_link_libraries(my_application PRIVATE fastbdf::fastbdf)
```

**Installed package** · From the fastbdf source directory, install the headers and package configuration.

```sh
cmake -S . -B build/package -DCMAKE_INSTALL_PREFIX=build/install
cmake --install build/package
```

Set your application's `CMAKE_PREFIX_PATH` to the absolute path of `build/install`. Then link the same target.

```cmake
find_package(fastbdf CONFIG REQUIRED)
target_link_libraries(my_application PRIVATE fastbdf::fastbdf)
```

## Example: one record, two sampling rates

This program creates or overwrites `example.bdf` in the current directory. The record spans one second. It contains four digital codes for Fp1 followed by one for Temp. Reading the same time window returns two rows of physical values with lengths four and one.

```cpp
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>

#include <fastbdf/fastbdf.hpp>

int main()
{
    using namespace std::chrono_literals;
    fastbdf::RecordingInfo info{.format = fastbdf::Format::bdf_plus};
    info.record_duration = 1s;
    info.add_signal({.label = "Fp1", .unit = "uV", .samples_per_record = 4});
    info.add_signal({.label = "Temp", .unit = "C", .samples_per_record = 1});

    auto writer = fastbdf::Writer::create("example.bdf", info);
    writer.write_record(std::array<std::int32_t, 5>{-200, 0, 200, 400, 20});
    writer.add_annotation({250ms, std::nullopt, "stimulus"});
    writer.finish();

    fastbdf::Reader reader("example.bdf");
    auto ids = reader.select_unique({"Fp1", "Temp"});
    auto rows = reader.read_physical(ids, {0s, 1s});
    return rows[0].size() == 4 && rows[1].size() == 1 ? 0 : 1;
}
```

## Python / NumPy

Run `python -m pip install .` from the source directory with Python 3.10+ and a C++20 compiler. This example writes two complete channel arrays at different sampling rates and reads back samples and an event. Physical values use the units in the file header, and annotation times are in nanoseconds.

```python
import fastbdf
import numpy as np

signals = [fastbdf.Signal("Fp1", 4, unit="uV"), fastbdf.Signal("Temp", 1, unit="C")]
info = fastbdf.RecordingInfo(signals, format=fastbdf.Format.bdf_plus)
fp1_codes = np.array([-200, 0, 200, 400, 300, 100, 0, -100], dtype=np.int32)
temp_codes = np.array([20, 21], dtype=np.int16)
with fastbdf.Writer("python-example.bdf", info) as writer:
    writer.write_signals([fp1_codes, temp_codes])
    writer.add_annotation(250_000_000, "stimulus")

with fastbdf.Reader("python-example.bdf") as reader:
    fp1, temp = reader.read_physical_window(["Fp1", "Temp"], start_s=0, stop_s=1)
    codes = reader.read_digital("Fp1", count=4)
    np.testing.assert_array_equal(codes, [-200, 0, 200, 400])
    assert (len(fp1), len(temp)) == (4, 1)
    assert reader.annotations == [(250_000_000, None, b"stimulus")]
```

`write_signals([fp1_codes, temp_codes])` takes one aligned, C-contiguous 1-D NumPy array per channel in file order. Each record here takes four Fp1 samples and one Temp sample, so arrays of length eight and two supply two records. Each channel can use `int16` or `int32` digital codes, or `float32` or `float64` physical values. It checks every channel before writing. A partial record or unequal record counts raise an error before any record in the batch is written. Call it again at a record boundary to append more data.

**Writing physical values.** For a device with a ±100 µV range, supply floating-point samples in µV and set `physical_range` explicitly. The default range is `(-1, 1)`. Values outside the range saturate at its endpoints. This example checks the round trip to within one EDF digital step.

```python
import fastbdf
import numpy as np

samples_uv = np.array([-50.0, -12.5, 0.0, 37.5], dtype=np.float64)
signal = fastbdf.Signal("EEG", 4, unit="uV", physical_range=(-100, 100))
info = fastbdf.RecordingInfo([signal], format=fastbdf.Format.edf_plus)
with fastbdf.Writer("physical.edf", info) as writer:
    writer.write_record(samples_uv)

with fastbdf.Reader("physical.edf") as reader:
    result_uv = reader.read_physical("EEG")
    np.testing.assert_allclose(result_uv, samples_uv, rtol=0, atol=200 / 65535)
```

`reader.read_physical("Fp1")` returns the whole channel as `float64` in file units. `reader.read_digital("Fp1", start=1, count=2)` returns two `int32` digital codes starting at sample index one. Both methods also accept a channel index. Omit `count` to read to the end. A request extending past the end returns the remaining samples. Starting at the end returns an empty array, and starting beyond it raises an error. The returned arrays remain usable after closing the reader.

For a digital time window, use `reader.read_digital_window(["Fp1", "Temp"], start_s=0, stop_s=1)` to keep each channel on its native grid. Its `read_digital_window_into` counterpart fills a preallocated `int32` matrix. Both accept the same channel selectors and time bounds as physical windows. `reader.record_start_ns(i)` gives the elapsed nanoseconds from the first record, including acquisition gaps. Each signal exposes its transducer and prefilter descriptions as `signal.transducer` and `signal.prefilter`.

Both `read_physical_window` and `read_physical_window_into` accept channel indices (`channels=[0]`) or unique names (`labels=["EEG"]`). With either selection, use `start_s` and `stop_s` for seconds rounded to the nearest nanosecond, or `start_ns` and `stop_ns` for integer nanoseconds. The start is inclusive and the stop is exclusive. Positional time bounds with channel indices still use nanoseconds.

`header = reader.header` takes a read-only snapshot that remains available after closing the reader. `header.start` is a naive local `datetime` truncated to microseconds. `header.subsecond_ns` preserves the full fractional second in nanoseconds. Inspect `format`, `record_duration_ns`, `record_count` and `discontinuous` for the recording layout. `patient` and `recording` contain the original identification text. Plus files also expose structured fields such as `patient_name` and `technician`.

`Writer` creates or overwrites the given path. A successful `with` block calls `finish()` to write the record count and events. If the block raises an exception, the file is closed and may be incomplete. Pass `write_record` a flat array in channel order or, when every channel has the same sample count per record, a `(channels, samples_per_channel)` matrix. Inputs must be aligned and C-contiguous. Use `int16` or `int32` for digital codes and `float32` or `float64` for physical values in the file’s units. To write channel by channel, call `write_samples(samples)` in file order with one channel’s full record of samples each time.

`read_physical("EEG", dtype=np.float32)` and `read_physical_window(..., dtype=np.float32)` calibrate in double precision and write single-precision samples directly. Both EDF and BDF support this option. The default is `float64`.

`read_digital_into` fills a writable, aligned, contiguous `int32` array. For physical samples, `read_physical_into` and `read_physical_window_into` take the precision from the output array (`float32` or `float64`). For equal-length channels, `read_physical_window_into` fills a channels × samples matrix. A mixed-rate window returns one array per channel, in request order. Select by index if a label occurs more than once.

Use `enumerate(reader.signals)` to see waveform channel IDs and properties in file order. When reading a few channels across several records, requesting physically adjacent channels in ascending ID order can reduce I/O calls. Output rows always follow the requested order.

### Specify rates in Hz and events in seconds

Use the keyword `sample_rate_hz` when you know the sampling frequency. Each half-second record here contains 128 EEG samples and one temperature sample.

```python
import fastbdf
import numpy as np

signals = [
    fastbdf.Signal("EEG", sample_rate_hz=256, unit="uV"),
    fastbdf.Signal("Temp", sample_rate_hz=2, unit="C"),
]
info = fastbdf.RecordingInfo(signals, format=fastbdf.Format.edf_plus, record_duration_ns=500_000_000)
with fastbdf.Writer("events.edf", info) as writer:
    writer.write_samples(np.zeros(128, dtype=np.int32))
    writer.write_samples(np.array([20], dtype=np.int16))
    writer.add_event(0.125, "刺激开始", duration_s=0.25)

with fastbdf.Reader("events.edf") as reader:
    event, = reader.events
    assert (event.onset_s, event.duration_s, event.text) == (0.125, 0.25, "刺激开始")
```

`RecordingInfo` resolves Hz against its record duration. Each channel must yield a positive whole sample count. For example, 2.5 Hz works with two-second records of five samples. `add_event()` takes seconds relative to the recording start and rounds to the nearest nanosecond. Omit `duration_s` for an unknown duration or pass zero for an explicit zero duration. `reader.events` decodes UTF-8 strictly and raises `UnicodeDecodeError` on invalid bytes. Use the existing `reader.annotations` and `writer.add_annotation()` for raw bytes or exact integer nanoseconds.

EDF+ and BDF+ reserve 120 bytes per annotation channel in each record by default, including event text, timing and separators. For longer annotations, increase the capacity when creating the file, for example with `fastbdf.Writer(path, info, annotation_bytes_per_signal=240)`. If events do not fit, `finish()` or normal exit from `with` raises an error.

## Formats and limits

| Case | Behavior |
|---|---|
| Formats | Read and write classic EDF (16-bit), BDF (24-bit), and continuous EDF+/BDF+. Read discontinuous waveforms with positive record duration. Windows skip gaps. The writer produces continuous records. Zero-duration records are supported only in annotation-only files. |
| Reading | Windows include the start and exclude the stop. Read digital codes or calibrated physical values. C++ `sample_time` preserves fractional nanoseconds. Position-based `read_at` supports concurrent reads, and each cursor has its own position. |
| Annotations | C++ loads events lazily by default. Python loads them on open by default. Negative gain, subsecond starts and multiple annotation channels are supported. A missing duration is distinct from zero. Supply printable ASCII header fields and UTF-8 bytes for event text. |
| Writing | Use each Writer on one thread. Supply one channel's samples for a record, or a complete record in file channel order. Integers are digital codes and floats are physical values. `write_packed_records` accepts batches of complete little-endian waveform records and inserts the annotation channels. |
| Finalization and errors | Call `finish()` explicitly to validate records and finalize events and the record count. `flush()` flushes completed records through the output stream. Neither call guarantees power-loss durability. C++ reports errors through `fastbdf::Error`. |

[Detailed C++ usage and format notes (Chinese)](docs/cpp-usage.md) · [Buildable installed-package example](tests/consumer/roundtrip.cpp)

## Benchmarks

On a Ryzen 7 9700X running Windows 11 with a warm file cache, opening a BioSemi BDF and reading all 65 channels as physical values from Python took a median of 35.61 ms with fastbdf, 172.52 ms with edfio and 964.89 ms with pyEDFlib. For random 64-sample digital reads from an already open synthetic BDF+, P95 was 9.6 µs, 7.2 µs and 14.7 µs respectively. The benchmark report includes inputs, units, timing boundaries and raw observations. [Read benchmark report](docs/benchmark-2026-12-02.md)

## Project resources

| Topic | Guide |
|---|---|
| C++ API | [Mixed-rate windows, cursors, annotations and writing (Chinese)](docs/cpp-usage.md) |
| Interoperability | [Library comparison (Chinese)](docs/library-comparison.md) · [EDFlib 1.27 coverage (Chinese)](docs/edflib-1.27.md) |
| Performance | [Reader workloads (Chinese)](docs/reader-performance.md) · [Writer batching (Chinese)](docs/writer-performance.md) · [Python and MNE (Chinese)](docs/python-benchmark.md) |
| Contributing | [Build, test and check a change](CONTRIBUTING.md) |
