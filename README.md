# fastbdf

**English** · [简体中文](README.zh-CN.md)

[![Interoperability tests](https://github.com/miyanyan/fastbdf/actions/workflows/interop.yml/badge.svg?branch=main)](https://github.com/miyanyan/fastbdf/actions/workflows/interop.yml) · [Apache-2.0](LICENSE)

Read and write EDF and BDF physiological recordings from C++20 or Python. A single time-window request can return EEG at 256 Hz and temperature at 1 Hz, each on its own sample grid and in its original unit. The C++ library is header-only. The Python bindings return NumPy arrays.

## Performance

On Windows 11 with a Ryzen 7 9700X and a warm file cache, the default reader beat both edfio and pyEDFlib in **22 of 24** file/workload pairs in the first run and **21 of 24** in the repeat. With `mapped=True`, it led in **all 24** in both runs. The table shows the first run. Open/close, first-window and full reads use nine-run medians. Random reads use P95 over 240 requests on an open reader. Lower is better.

| Python workload | fastbdf (default) | fastbdf (`mapped=True`) | edfio | pyEDFlib |
| --- | ---: | ---: | ---: | ---: |
| Synthetic BDF+C · open and close (ms) | 0.271 | **0.169** | 5.245 | 0.745 |
| Synthetic BDF · random 64 samples, P95 (µs) | 12.31 | **2.51** | 6.70 | 17.10 |
| Synthetic BDF+C · random 64 samples, P95 (µs) | 12.30 | **1.90** | 6.90 | 16.60 |
| Sleep-EDF · random 64 samples, P95 (µs) | 17.50 | **5.00** | 19.41 | 31.91 |
| Sleep-EDF · all 7 channels, full (ms) | **33.74** | 43.24 | 63.28 | 863.88 |
| BioSemi · all 65 channels, first 10 s (ms) | **1.43** | 1.84 | 134.14 | 31.76 |
| BioSemi · all 65 channels, full (ms) | **25.01** | 37.24 | 175.21 | 1,017.72 |

| Other workloads | Compared with | fastbdf default (ms) | Peer (ms) |
| --- | --- | ---: | ---: |
| C++ · 16-channel BDF+ digital window | EDFlib 1.27 | **16.36** | 732.94 |
| C++ · write and finalize BDF+ waveforms | EDFlib 1.27 | **27.49** | 80.38 |
| C++ · 16-channel BDF+ physical window, in volts | MNE-Python 1.13.2 | **9.09** | 26.35 |
| Python · all 64 BioSemi EEG channels, in volts | MNE-Python 1.13.2 | **30.17** | 91.11 |

Run the comparison suite with `pixi run --locked -e mne benchmark`. [Benchmark setup and datasets](CONTRIBUTING.md#benchmarks) · [Full results and raw measurements](docs/benchmark-2026-12-08.md)

## Installation

**Python 3.10+** · Build from the checkout with a C++20 compiler.

```sh
python -m pip install .
```

**C++20** · Add `include/` to your include path, or put fastbdf under `external/fastbdf` and link its CMake target. The standard library must support chrono time zones and formatting. CMake integration requires version 3.25 or later.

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
