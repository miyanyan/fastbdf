# <img src="docs/assets/fastbdf.svg" width="60" height="60" alt=""> <img src="docs/assets/fastbdf-wordmark.svg" width="223" height="60" alt="fastbdf">

**EDF and BDF I/O for C++20 and NumPy.** Read a time window from a long recording, stream samples to disk and preserve each channel’s sampling rate, calibration and events.

[![PyPI](https://img.shields.io/pypi/v/fastbdf?label=PyPI)](https://pypi.org/project/fastbdf/)
[![Python versions](https://img.shields.io/badge/Python-3.10%2B-405fff)](https://pypi.org/project/fastbdf/#files)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-405fff)](docs/cpp-usage.md)
[![Interop CI](https://github.com/miyanyan/fastbdf/actions/workflows/interop.yml/badge.svg?branch=main)](https://github.com/miyanyan/fastbdf/actions/workflows/interop.yml)
[![Wheels](https://github.com/miyanyan/fastbdf/actions/workflows/wheels.yml/badge.svg?event=push)](https://github.com/miyanyan/fastbdf/actions/workflows/wheels.yml)
[![License](https://img.shields.io/badge/license-Apache--2.0-405fff)](LICENSE)

**English** · [简体中文](README.zh-CN.md) · [Python guide](docs/python-usage.md) · [C++ guide (中文)](docs/cpp-usage.md) · [Benchmarks](#benchmarks) · [Release notes](CHANGELOG.md)

<p align="center">
  <a href="https://blog.miyan.site/fastbdf/benchmarks/?lang=en&amp;dataset=sleep-edf&amp;platform=linux">
    <picture>
      <source media="(prefers-color-scheme: dark)" srcset="docs/assets/benchmark-sleep-edf-dark.png">
      <img src="docs/assets/benchmark-sleep-edf-light.png" width="860" alt="fastbdf reads all 22 hours and 5 minutes of a seven-channel Sleep-EDF recording in 12.29 ms with C++ and 12.33 ms with Python. EDFlib takes 88.20 ms. Median of nine warm-cache reads on Linux (WSL2).">
    </picture>
  </a>
  <br>
  <em>Full read of a 48.3 MB Sleep-EDF file at 1 and 100 Hz. On Windows 11, the same read took 26.07 ms in C++ and 25.78 ms in Python.</em>
  <br>
  <a href="https://blog.miyan.site/fastbdf/benchmarks/?lang=en&amp;dataset=sleep-edf&amp;platform=linux"><strong>Compare readers and platforms ↗</strong></a>
</p>

- **Read on each channel’s sample grid.** A one-second window can return 256 EEG samples and one temperature sample in their original units. Select channels by label or index.
- **Choose where samples go.** Read into NumPy arrays or reusable C++ buffers. Use positional I/O for individual windows or memory-map a finished file for repeated reads.
- **Keep events with the recording.** Store UTF-8 labels and optional durations in EDF+/BDF+ annotations, or use a BioSemi Status channel for sample-aligned trigger codes.
- **Preview a long recording.** Reading the first 10 seconds across 64 channels of an [8-hour BDF](docs/benchmark-2026-12-13.md#recording-length-and-memory) took **0.74 ms** in Python (warm-cache median).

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

Read the first 10 seconds of two channels from an existing file. Substitute your file and channel names.

```python
import fastbdf

with fastbdf.Reader("recording.bdf") as reader:
    fp1, fp2 = reader.read_physical_window(
        ["Fp1", "Fp2"], start_s=0, stop_s=10, as_list=True
    )
```

Create a one-second BDF+ recording with two sampling rates and a text event. Both examples create or overwrite `example.bdf` in the current directory.

<details>
<summary>Python · Write and read back a BDF+ file</summary>

```python
import fastbdf
import numpy as np

signals = [
    fastbdf.Signal("EEG", sample_rate_hz=4, unit="uV"),
    fastbdf.Signal("Temp", sample_rate_hz=1, unit="C"),
]
info = fastbdf.RecordingInfo(signals, format=fastbdf.Format.bdf_plus)
with fastbdf.Writer("example.bdf", info) as writer:
    writer.write_signals(
        [np.array([-200, 0, 200, 400], np.int32), np.array([20], np.int16)]
    )
    writer.add_event(0.25, "stimulus")

with fastbdf.Reader("example.bdf") as reader:
    eeg, temp = reader.read_physical_window(["EEG", "Temp"], start_s=0, stop_s=1, as_list=True)
    event = reader.events[0]
    print(f"{eeg.size} EEG samples, {temp.size} temperature sample, {event.text}")
    assert (eeg.size, temp.size) == (4, 1)
    assert event.text == "stimulus"
```

Use `read_digital` for integer sample codes and `read_physical` for calibrated values. The package includes type hints for IDEs, mypy and Pyright. For example, `read_physical("EEG", dtype=np.float32)` returns an `NDArray[np.float32]`.

The keyword-only `mapped` option selects file access for the lifetime of the reader.

| Python call | File access |
| --- | --- |
| `Reader(path)` or `Reader(path, mapped=False)` | Reads by file offset on every request, including repeated short reads. |
| `Reader(path, mapped=True)` | Creates a read-only memory mapping at open. Useful for repeated short reads on a finished recording. Keep the file unchanged until the reader closes. |

[Python and NumPy guide](docs/python-usage.md)

</details>

<details>
<summary>C++ · Write and read back a BDF+ file</summary>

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

When every selected channel has the same number of samples, pass `fastbdf::MatrixView<double>::row_major(buffer, channels, samples)` directly to `read_physical_into`. Use `column_major` for sample-interleaved storage or `strided(buffer, channels, samples, fastbdf::MatrixStrides{.channel = row_pitch, .sample = 1})` for a padded matrix or subview. Both strides are in elements. For unequal sample counts, keep one output row per channel.

In C++, the third constructor argument defaults to `fastbdf::FileAccess::positional`. To map a finished recording, use `fastbdf::Reader reader(path, fastbdf::AnnotationMode::lazy, fastbdf::FileAccess::mapped);`. Call `finish()` on a writer to finalize the record count and events.

</details>

## Benchmarks

**Interactive charts** · [Linux (WSL2)](https://blog.miyan.site/fastbdf/benchmarks/?lang=en&platform=linux) · [Windows 11](https://blog.miyan.site/fastbdf/benchmarks/?lang=en&platform=windows)

Switch platforms to compare the same workload. Choose a baseline or explore memory mapping, preallocated buffers and write options. The Linux build includes BioSig (seven interfaces). The Windows build covers the other six.

Each format has six synthetic files of different durations. Each point shows the median time to read or write one whole file. The table shows the 10-minute Linux results in milliseconds, including open and close. Each case ran seven times with a warm cache on a Ryzen 7 9700X running Ubuntu 24.04 under WSL2. All workers used the same [glibc allocation settings](benchmarks/comparison/README.md#output-allocation-on-linux).

| Format | Operation | fastbdf C++ | fastbdf Python | EDFlib |
| --- | --- | ---: | ---: | ---: |
| BDF | Full read | 17.65 | 16.71 | 124.59 |
| BDF | Write | 30.06 | 29.25 | 61.37 |
| EDF | Full read | 13.87 | 13.44 | 98.12 |
| EDF | Write | 26.60 | 25.48 | 46.35 |

**Public recordings** · We compare fastbdf C++ and Python, each with and without memory mapping, against EDFlib, pyEDFlib, edfio, MNE and BioSig. [Sleep-EDF](https://blog.miyan.site/fastbdf/benchmarks/?lang=en&dataset=sleep-edf) spans 22 h 5 min at mixed rates. [BioSemi](https://blog.miyan.site/fastbdf/benchmarks/?lang=en&dataset=biosemi) spans 5 min 28 s with 65 channels at 1024 Hz. Bar charts compare median times by library for full reads, the first 10 seconds and opening the file, plus P95 latency for random reads. Write comparisons use synthetic EDF and BDF files.

[Method and reproduction](benchmarks/comparison/README.md) · [Linux results](docs/results/2026-12-13/table-en.md) · [Windows results](docs/results/2026-12-13/windows/table-en.md)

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
