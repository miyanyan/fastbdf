<img src="docs/assets/fastbdf.svg" width="72" height="72" alt="fastbdf">

# fastbdf

**EDF and BDF recording I/O for C++20 and NumPy.** Read a time window from a multirate recording, stream new records to disk, and keep the original sample codes, calibration and event timing.

[![PyPI](https://img.shields.io/pypi/v/fastbdf?label=PyPI)](https://pypi.org/project/fastbdf/)
[![Python versions](https://img.shields.io/badge/Python-3.10%2B-315a70)](https://pypi.org/project/fastbdf/#files)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-315a70)](docs/cpp-usage.md)
[![Interop CI](https://github.com/miyanyan/fastbdf/actions/workflows/interop.yml/badge.svg?branch=main)](https://github.com/miyanyan/fastbdf/actions/workflows/interop.yml)
[![Wheels](https://github.com/miyanyan/fastbdf/actions/workflows/wheels.yml/badge.svg?event=push)](https://github.com/miyanyan/fastbdf/actions/workflows/wheels.yml)
[![License](https://img.shields.io/badge/license-Apache--2.0-315a70)](LICENSE)

**English** · [简体中文](README.zh-CN.md) · [Python guide](docs/python-usage.md) · [C++ guide (中文)](docs/cpp-usage.md) · [Benchmarks](#benchmarks) · [Release notes](CHANGELOG.md)

- **Read on each channel’s sample grid.** A one-second window can return 256 EEG samples and one temperature sample in their original units. Select channels by label or index.
- **Choose where samples go.** Read into NumPy arrays or reusable C++ buffers. Use positional I/O for individual windows or memory-map a finished file for repeated reads.
- **Keep events with the recording.** Store UTF-8 labels and optional durations in EDF+/BDF+ annotations, or use a BioSemi Status channel for sample-aligned trigger codes.

## Installation

**Python 3.10+** · PyPI provides wheels for Windows x64, Linux x86-64 and AArch64, and macOS 13+ on Intel and Apple Silicon.

```sh
python -m pip install fastbdf
```

**C++20** · Add `include/` to your include path, or put fastbdf under `external/fastbdf` and link its CMake target. The standard library must support C++20 chrono formatting. CMake integration requires version 3.25 or later.

```cmake
add_subdirectory(external/fastbdf)
target_link_libraries(my_application PRIVATE fastbdf::fastbdf)
```

<details>
<summary>Install and use the CMake package</summary>

From the fastbdf source directory, install the headers and package configuration.

```sh
cmake -S . -B build/package -DCMAKE_INSTALL_PREFIX=build/install
cmake --install build/package
```

Set your application's `CMAKE_PREFIX_PATH` to the absolute path of `build/install`. Then link the same target.

```cmake
find_package(fastbdf CONFIG REQUIRED)
target_link_libraries(my_application PRIVATE fastbdf::fastbdf)
```

</details>

## Quick start

Create a one-second BDF+ recording with two sampling rates and a text event. Both examples create or overwrite `example.bdf` in the current directory.

### Python

```python
import fastbdf
import numpy as np

signals = [
    fastbdf.Signal("EEG", sample_rate_hz=4, unit="uV"),
    fastbdf.Signal("Temp", sample_rate_hz=1, unit="C"),
]
info = fastbdf.RecordingInfo(signals, format=fastbdf.Format.bdf_plus)
with fastbdf.Writer("example.bdf", info) as writer:
    writer.write_signals([np.array([-200, 0, 200, 400], np.int32), np.array([20], np.int16)])
    writer.add_event(0.25, "stimulus")

with fastbdf.Reader("example.bdf") as reader:
    eeg, temp = reader.read_physical_window(["EEG", "Temp"], start_s=0, stop_s=1)
    assert (eeg.size, temp.size) == (4, 1)
    assert reader.events[0].text == "stimulus"
```

Use `read_digital` for integer sample codes and `read_physical` for calibrated values. The keyword-only `mapped` option selects file access for the lifetime of the reader.

| Python call | File access |
| --- | --- |
| `Reader(path)` or `Reader(path, mapped=False)` | Reads by file offset on every request, including repeated short reads. |
| `Reader(path, mapped=True)` | Creates a read-only memory mapping at open. Useful for repeated short reads on a finished recording. Keep the file unchanged until the reader closes. |

[Python and NumPy guide](docs/python-usage.md)

### C++

```cpp
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <vector>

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
    std::vector<std::vector<double>> rows;
    reader.read_physical_into(ids, {0s, 1s}, rows);
    return rows[0].size() == 4 && rows[1].size() == 1 ? 0 : 1;
}
```

C++ window reads require an output buffer. Use `read_physical_into` with `float` or `double` rows and `read_digital_into` with `std::int32_t` rows. The reader sizes an empty vector to one row per requested channel. Reuse it for successive windows of the same shape to avoid allocating or zeroing the samples again. For existing storage, pass a `std::span` of writable spans, each sized to its channel's sample count in the window.

When every selected channel has the same number of samples, pass `fastbdf::MatrixView<double>::row_major(buffer, channels, samples)` directly to `read_physical_into`. Use `column_major` for sample-interleaved storage or `strided(buffer, channels, samples, channel_stride, sample_stride)` for a padded matrix or subview. Both strides are in elements. For unequal sample counts, keep one output row per channel.

In C++, the third constructor argument defaults to `fastbdf::FileAccess::positional`. To map a finished recording, use `fastbdf::Reader reader(path, fastbdf::AnnotationMode::lazy, fastbdf::FileAccess::mapped);`. Call `finish()` on a writer to finalize the record count and events.

## Benchmarks

On the same 16-channel, 256 Hz recording, how much time does each library spend opening the file, returning samples, or writing a new file? These measurements use fastbdf 0.0.1 on a Ryzen 7 9700X running Ubuntu 24.04 under WSL2, with a warm file cache. Each file contains 120 seconds of data. Times are **milliseconds** except the single-request P95 in **microseconds**. Other rows show medians over seven runs.

![Relative elapsed time for six libraries across seven EDF and BDF workloads. Each row uses its fastest result as 1×.](docs/assets/benchmark-en.png)

| Format | Workload | fastbdf | edfio | pyEDFlib | MNE | EDFlib | BioSig |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| EDF | Open + close | 0.016 | 0.148 | 0.023 | 0.818 | 0.040 | 0.141 |
| EDF | First 10 s | 0.145 | 0.588 | 1.207 | 1.724 | 1.260 | 0.464 |
| EDF | Full recording | 0.251 | 1.420 | 11.746 | 3.562 | 9.384 | 1.042 |
| EDF | Random 64 samples, P95 (µs) | 2.31 | 12.42 | 6.34 | — | 5.43 | 4.56 |
| EDF | Random session | 0.127 | 0.764 | 0.390 | — | 0.338 | 1.280 |
| EDF | Plus annotations | 0.143 | 0.690 | 0.352 | 3.055 | 0.275 | 0.344 |
| EDF | Write + finalize | 1.594 | 0.979 | 5.189 | 5.487 | 1.339 | 1.115 |
| BDF | Open + close | 0.029 | 7.493 | 0.062 | 1.176 | 0.060 | 0.156 |
| BDF | First 10 s | 0.065 | 8.167 | 1.224 | 1.448 | 1.187 | 0.285 |
| BDF | Full recording | 0.540 | 9.590 | 13.541 | 3.538 | 13.407 | 1.278 |
| BDF | Random 64 samples, P95 (µs) | 3.66 | 8.10 | 10.90 | — | 7.67 | 9.86 |
| BDF | Random session | 0.182 | 8.725 | 0.534 | — | 0.471 | 3.174 |
| BDF | Plus annotations | 0.140 | 8.384 | 0.510 | 4.348 | 0.291 | 0.345 |
| BDF | Write + finalize | 1.970 | 2.576 | 5.664 | — | 1.831 | 1.385 |

The Plus rows read 120 annotations, including their onsets and durations. The random session includes open, 64 requests and close. BioSig decodes the fixture on the first digital request. edfio loads BDF samples on open. MNE returns calibrated samples, so its digital-code timings are unavailable. The dash for MNE BDF writing marks an omission in this archived run. MNE 1.13.2 supports BDF export and the current benchmark exercises it. The write rows include waveform encoding and file finalization. Every supported waveform result is checked sample by sample.

[Run the benchmark and inspect its methodology](benchmarks/comparison/README.md) · [Raw observations and versions](docs/results/2026-12-09/comparison.json) · [Mixed-rate, public-recording and native C++ benchmarks](docs/benchmark-2026-12-08.md)

## Format support

| Format | Read | Write |
|---|---|---|
| EDF (16-bit) and BDF (24-bit) | Digital codes and calibrated values | Integer codes or physical values |
| Continuous EDF+ and BDF+ | Waveforms, UTF-8 events and optional durations | Waveforms and events |
| Discontinuous EDF+ and BDF+ | Time windows skip acquisition gaps | Continuous output only |

## Interoperability

| Library | File exchange covered by the test suite |
|---|---|
| edfio and pyEDFlib | Both directions for EDF, BDF, EDF+C and BDF+C, including digital codes, calibration and Plus events. |
| EDFlib (C) | Both directions for continuous Plus files. EDFlib also reads classic files written by fastbdf. |
| MNE-Python | Reads fastbdf waveforms and events. fastbdf reads EDF+ exported by MNE through edfio. |
| BioSig | Reads all four continuous formats written by fastbdf, with mixed-rate samples checked on their native grids. |

## Documentation

- [Python API and examples](docs/python-usage.md) · [C++ API guide (中文)](docs/cpp-usage.md)
- [Cross-library interoperability (中文)](docs/library-comparison.md) · [EDFlib API coverage (中文)](docs/edflib-1.27.md)
- [Reader workloads (中文)](docs/reader-performance.md) · [Writer batching (中文)](docs/writer-performance.md)
- [Contributing and running tests](CONTRIBUTING.md) · [License](LICENSE)
