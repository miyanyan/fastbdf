# fastbdf

[中文](README.md) · English

fastbdf is a header-only C++20 library for reading and writing EDF/BDF signals and EDF+/BDF+ events. Read by sample index or request a time window across channels with different sampling rates. Each channel keeps its original samples and physical unit. Both the C++ and Python APIs support reading and writing. The Python API works with NumPy arrays. [Apache-2.0 license](LICENSE)

## Use from C++

Add `include/` to your header search path and enable C++20. The library has no third-party runtime dependencies. With CMake, use `add_subdirectory` or install from the source root:

```sh
cmake -S . -B build/package -DCMAKE_INSTALL_PREFIX=build/install
cmake --install build/package
```

Point your application's `CMAKE_PREFIX_PATH` at the absolute installation prefix and link the target:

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

Run `python -m pip install .` from the source directory with Python 3.10+ and a C++20 compiler. This example writes a mixed-rate record and reads back its samples and event. Physical values use the units in the file header, and annotation times are in nanoseconds.

```python
import fastbdf
import numpy as np

signals = [fastbdf.Signal("Fp1", 4, unit="uV"), fastbdf.Signal("Temp", 1, unit="C")]
info = fastbdf.RecordingInfo(signals, format=fastbdf.Format.bdf_plus)
with fastbdf.Writer("python-example.bdf", info) as writer:
    writer.write_record(np.array([-200, 0, 200, 400, 20], dtype=np.int32))
    writer.add_annotation(250_000_000, "stimulus")

with fastbdf.Reader("python-example.bdf") as reader:
    fp1, temp = reader.read_physical_window(["Fp1", "Temp"], start_s=0, stop_s=1)
    codes = np.empty(4, dtype=np.int32)
    n = reader.read_digital_into(0, 0, codes)
    assert (len(fp1), len(temp), n) == (4, 1, 4)
    assert reader.annotations == [(250_000_000, None, b"stimulus")]
```

`Writer` creates or overwrites the given path. A successful `with` block calls `finish()` to write the record count and events. If the block raises an exception, the file is closed and may be incomplete. Pass `write_record` a flat array in channel order or, when every channel has the same sample count per record, a `(channels, samples_per_channel)` matrix. Inputs must be aligned and C-contiguous. Use `int16` or `int32` for digital codes and `float32` or `float64` for physical values in the file’s units. To write channel by channel, call `write_samples(samples)` in file order with one channel’s full record of samples each time.

`read_digital_into` and `read_physical_into` fill writable, aligned, contiguous `int32` or `float64` arrays. For equal-length channels, `read_physical_window_into` fills a channels × samples matrix. A mixed-rate window returns one array per channel, in request order. Select by index if a label occurs more than once.

Use `enumerate(reader.signals)` to see waveform channel IDs and properties in file order. When reading a few channels across several records, requesting physically adjacent channels in ascending ID order can reduce I/O calls. Output rows always follow the requested order.

## Formats and limits

| Case | Behavior |
|---|---|
| Formats | Read and write classic EDF (16-bit), BDF (24-bit), and continuous EDF+/BDF+. Read discontinuous waveforms with positive record duration. Windows skip gaps. The writer produces continuous records. Zero-duration records are supported only in annotation-only files. |
| Reading | Windows include the start and exclude the stop. Read digital codes or calibrated physical values. C++ `sample_time` preserves fractional nanoseconds. Position-based `read_at` supports concurrent reads, and each cursor has its own position. |
| Annotations | C++ loads events lazily by default. Python loads them on open by default. Negative gain, subsecond starts and multiple annotation channels are supported. A missing duration is distinct from zero. Supply printable ASCII header fields and UTF-8 bytes for event text. |
| Writing | Use each Writer on one thread. Supply one channel's samples for a record, or a complete record in file channel order. Integers are digital codes and floats are physical values. `write_packed_records` accepts batches of complete little-endian waveform records and inserts the annotation channels. |
| Finalization and errors | Call `finish()` explicitly to validate records and finalize events and the record count. `flush()` flushes completed records through the output stream. Neither call guarantees power-loss durability. C++ reports errors through `fastbdf::Error`. |

[Detailed C++ usage and format notes (Chinese)](docs/cpp-usage.md) · [Buildable installed-package example](tests/consumer/roundtrip.cpp)

## Comparison with other libraries

Measured on December 2, 2026, on Windows 11 and a Ryzen 7 9700X with the OS file cache warm. Each row compares median elapsed time for the same API layer and workload.

| Workload | fastbdf | Same-workload comparison |
|---|---:|---|
| Python, real BioSemi BDF, open and read physical values for all 65 channels | 35.61 ms | edfio 172.52 ms, pyEDFlib 964.89 ms |
| Python, synthetic BDF+, open, retrieve all 3 events and read the first 10 s of every channel | 0.42 ms | edfio 6.13 ms, pyEDFlib 3.85 ms |
| Native C++, BDF+ reader already open, read digital codes for all 16 channels | 24.40 ms | EDFlib 691.45 ms |

Including file open changes the comparison. edfio decodes BDF waveforms into memory on open. With the same synthetic BDF+ already open, each Python request allocates an independent int32 array for 64 digital samples at a random offset. P95 across 240 requests was **9.6 µs** for fastbdf, **7.2 µs** for edfio and **14.7 µs** for pyEDFlib. Python first-screen and full-read timings are medians of nine individual calls. The native full window allocates its output and the single-channel scan reuses a buffer. Native timings are medians of seven repetition means. [Methods, recalculation example and raw observations](docs/benchmark-2026-12-02.md)

EDFlib supplies a C ABI. fastbdf offers C++ objects and multichannel windows. fastbdf, edfio and pyEDFlib all support reading and writing from Python. MNE provides Raw objects, channel types and SI units for analysis. BioSig's C API reads multiple formats and can present mixed-rate channels on a common sampling grid. [Feature and interoperability comparisons (Chinese)](docs/library-comparison.md) · [EDFlib 1.27 API coverage (Chinese)](docs/edflib-1.27.md)

Earlier experiments cover [reading and scrolling](docs/reader-performance.md), [writing and packed batch sizes](docs/writer-performance.md), and [Python reads with MNE](docs/python-benchmark.md). The historical MNE comparison selected 64 BioSemi EEG channels and converted voltages to volts. This round's three-library table uses file units and includes the 65th channel, Status. This round tested MNE interoperability only. The earlier reports are in Chinese.

## Development and validation

The native suite uses Pixi and a bootstrapped vcpkg with `VCPKG_ROOT` set. Python tests use the locked `mne` environment. Set `FASTBDF_INTEROP_FILE` to compare an additional local EDF/BDF file sample by sample against EDFlib.

```sh
pixi run --locked test
pixi run --locked -e mne test-binding
pixi run --locked -e mne test-mne
pre-commit run --all-files
```
