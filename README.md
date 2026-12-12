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
add_subdirectory(external/fastbdf EXCLUDE_FROM_ALL)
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

Build and run [the C++ example](examples/quickstart.cpp) from the repository root with CMake and a C++20 toolchain. The example prints `4 EEG samples, 1 temperature sample, stimulus`. CTest writes the recording to `build/examples/`.

```sh
cmake -S examples -B build/examples
cmake --build build/examples --config Release
ctest --test-dir build/examples -C Release -V
```

```cpp
#include <array>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <optional>
#include <vector>

#include <fastbdf/fastbdf.hpp>

int main()
{
    using namespace std::chrono_literals;
    fastbdf::RecordingInfo info{.format = fastbdf::Format::bdf_plus};
    info.record_duration = 1s;
    info.add_signal({.label = "EEG", .unit = "uV", .samples_per_record = 4});
    info.add_signal({.label = "Temp", .unit = "C", .samples_per_record = 1});

    auto writer = fastbdf::Writer::create("example.bdf", info);
    writer.write_record(std::array<std::int32_t, 5>{-200, 0, 200, 400, 20});
    writer.add_annotation({250ms, std::nullopt, "stimulus"});
    writer.finish();

    fastbdf::Reader reader("example.bdf");
    auto ids = reader.select_unique({"EEG", "Temp"});
    std::vector<std::vector<double>> rows;
    reader.read_physical_into(ids, {0s, 1s}, rows);
    const auto& event = reader.annotations().at(0);
    std::cout << rows.at(0).size() << " EEG samples, " << rows.at(1).size() << " temperature sample, " << event.text
              << '\n';
    return rows[0].size() == 4 && rows[1].size() == 1 && event.text == "stimulus" ? 0 : 1;
}
```

C++ window reads require an output buffer. Use `read_physical_into` with `float` or `double` rows and `read_digital_into` with `std::int32_t` rows. The reader sizes an empty vector to one row per requested channel. Reuse it for successive windows of the same shape to avoid allocating or zeroing the samples again. For existing storage, pass a `std::span` of writable spans, each sized to its channel's sample count in the window.

When every selected channel has the same number of samples, pass `fastbdf::MatrixView<double>::row_major(buffer, channels, samples)` directly to `read_physical_into`. Use `column_major` for sample-interleaved storage or `strided(buffer, channels, samples, channel_stride, sample_stride)` for a padded matrix or subview. Both strides are in elements. For unequal sample counts, keep one output row per channel.

In C++, the third constructor argument defaults to `fastbdf::FileAccess::positional`. To map a finished recording, use `fastbdf::Reader reader(path, fastbdf::AnnotationMode::lazy, fastbdf::FileAccess::mapped);`. Call `finish()` on a writer to finalize the record count and events.

## Benchmarks

Writing 491,520 float64 samples took **0.80 ms for EDF** and **1.01 ms for BDF** with fastbdf, compared with 1.00 ms and 2.58 ms with edfio. All six libraries wrote the same 16-channel, 256 Hz, 120-second recording. Timing includes channel setup, encoding and closing the file. These results use the source build at `f38c255` on a Ryzen 7 9700X running Ubuntu 24.04 under WSL2.

![Median write times for six libraries and the effect of quantization optimization on fastbdf, in milliseconds.](docs/assets/benchmark-en.png)

In a separate comparison, the two fastbdf builds alternated on each repetition. Both already batched records within `write_signals`. Quantization sped up **EDF / BDF writes by 2.31× / 1.90× on Linux** and **1.47× / 1.50× on Windows** (30 timings per build and format). For C++ callers writing one record per call, the Linux native benchmark measured EDF at 9.85 → 7.46 ms and BDF at 10.61 → 8.79 ms for 1,024 records. [Paired Python timings](docs/results/2026-12-09/quantization/write-pairs.json) · [Native C++ timings](docs/results/2026-12-09/quantization/native-write.json)

<details>
<summary>Opening and reading recordings · six workloads</summary>

![EDF and BDF read times by library for opening, first 10 seconds, full recording, random requests, random sessions and annotations.](docs/assets/benchmark-reads-en.png)

Each random session opens the file, reads 64 windows of 64 digital samples, then closes it. BioSig decodes the recording on the first digital request. edfio loads BDF samples on open. MNE exposes calibrated samples, so its two digital-code cells are empty. The Plus workload reads the text, onset and duration of 120 annotations.

</details>

<details>
<summary>All six libraries · detailed timings</summary>

The table shows warm-cache medians over 30 repetitions in **milliseconds**. Random-request P95 is in **microseconds**, pooled across 1,920 requests per library and format. All supported waveform results are checked sample by sample.

| Format | Workload | fastbdf | edfio | pyEDFlib | MNE | EDFlib | BioSig |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| EDF | Open + close | 0.023 | 0.134 | 0.021 | 0.770 | 0.040 | 0.138 |
| EDF | First 10 s | 0.161 | 0.490 | 1.080 | 1.370 | 1.142 | 0.356 |
| EDF | Full recording | 0.566 | 1.706 | 12.238 | 3.815 | 9.630 | 1.166 |
| EDF | Random 64 samples, P95 (µs) | 2.11 | 9.92 | 5.42 | — | 5.62 | 3.55 |
| EDF | Random session | 0.143 | 0.646 | 0.351 | — | 0.328 | 1.222 |
| EDF | Plus annotations | 0.127 | 0.526 | 0.352 | 2.639 | 0.202 | 0.279 |
| EDF | Write + finalize | 0.796 | 1.000 | 5.397 | 5.612 | 1.402 | 1.184 |
| BDF | Open + close | 0.039 | 7.462 | 0.067 | 1.196 | 0.061 | 0.189 |
| BDF | First 10 s | 0.111 | 7.913 | 1.282 | 1.620 | 1.200 | 0.281 |
| BDF | Full recording | 0.902 | 9.801 | 14.229 | 3.448 | 13.647 | 1.388 |
| BDF | Random 64 samples, P95 (µs) | 3.28 | 6.13 | 6.90 | — | 6.30 | 4.37 |
| BDF | Random session | 0.175 | 7.254 | 0.447 | — | 0.414 | 2.683 |
| BDF | Plus annotations | 0.150 | 7.372 | 0.458 | 4.208 | 0.271 | 0.324 |
| BDF | Write + finalize | 1.007 | 2.580 | 6.018 | 7.796 | 1.954 | 1.347 |

</details>

[Benchmark method and reproduction steps](benchmarks/comparison/README.md) · [Raw observations and library versions](docs/results/2026-12-09/quantization/comparison.json) · [Mixed-rate, public-recording and native C++ benchmarks](docs/benchmark-2026-12-08.md)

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

- [Python API and examples](docs/python-usage.md) · [C++ API reference](CONTRIBUTING.md#c-api-reference) · [C++ guide (中文)](docs/cpp-usage.md)
- [Cross-library interoperability (中文)](docs/library-comparison.md) · [EDFlib API coverage (中文)](docs/edflib-1.27.md)
- [Reader workloads (中文)](docs/reader-performance.md) · [Writer batching (中文)](docs/writer-performance.md)
- [Contributing and running tests](CONTRIBUTING.md) · [License](LICENSE)
