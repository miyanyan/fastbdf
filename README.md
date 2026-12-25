# <img src="docs/assets/fastbdf.svg" width="60" height="60" alt=""> <img src="docs/assets/fastbdf-wordmark.svg" width="223" height="60" alt="fastbdf">

**EDF and BDF I/O for C++20 and NumPy.** Read a time window from a long recording, stream samples to disk and preserve each channel’s sampling rate, calibration and annotations.

[![PyPI](https://img.shields.io/pypi/v/fastbdf?label=PyPI)](https://pypi.org/project/fastbdf/)
[![Python versions](https://img.shields.io/badge/Python-3.10%2B-405fff)](https://pypi.org/project/fastbdf/#files)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-405fff)](docs/cpp-usage.md)
[![Interop CI](https://github.com/miyanyan/fastbdf/actions/workflows/interop.yml/badge.svg?branch=main)](https://github.com/miyanyan/fastbdf/actions/workflows/interop.yml)
[![Wheels](https://github.com/miyanyan/fastbdf/actions/workflows/wheels.yml/badge.svg?event=push)](https://github.com/miyanyan/fastbdf/actions/workflows/wheels.yml)
[![License](https://img.shields.io/badge/license-Apache--2.0-405fff)](LICENSE)

**English** · [简体中文](README.zh-CN.md) · [Python guide](docs/python-usage.md) · [C++ guide (中文)](docs/cpp-usage.md) · [Feature comparison](#feature-comparison) · [Benchmarks](#benchmarks) · [Release notes](CHANGELOG.md)

<p align="center">
  <a href="https://blog.miyan.site/fastbdf/benchmarks/?lang=en&amp;dataset=biosemi&amp;platform=linux&amp;baseline=BioSig">
    <picture>
      <source media="(prefers-color-scheme: dark)" srcset="docs/assets/benchmark-dark.png">
      <img src="docs/assets/benchmark-light.png" width="860" alt="BioSemi BDF full read on Linux (WSL2). Median time and fastbdf C++ speedup for each reader. fastbdf C++ 9.40 ms (1.00×), fastbdf Python 10.28 ms (1.09×), BioSig 52.13 ms (5.55×), MNE 57.69 ms (6.14×), EDFlib 107.62 ms (11.45×), edfio 171.27 ms (18.23×), pyEDFlib 551.26 ms (58.66×).">
    </picture>
  </a>
  <br>
  <em>All seven readers processed the same 65-channel file with default settings. Speedup is the median read time for each row divided by the median for fastbdf C++.</em>
  <br>
  <a href="https://blog.miyan.site/fastbdf/benchmarks/?lang=en&amp;dataset=biosemi&amp;platform=linux&amp;baseline=BioSig"><strong>Compare readers and platforms ↗</strong></a> · <a href="#write-benchmarks">Compare writers ↓</a>
</p>

## Feature comparison

✓ Direct support · ✗ No direct API · [Versions and checks (中文)](docs/library-comparison.md#功能对比依据)

| Feature | **fastbdf** | [edfio](https://edfio.readthedocs.io/en/stable/) | [pyEDFlib](https://pyedflib.readthedocs.io/en/latest/ref/edfreader.html) | [MNE](https://mne.tools/stable/generated/mne.io.read_raw_edf.html) | [EDFlib](https://gitlab.com/Teuniz/EDFlib/-/blob/v1.27/edflib.h) | [BioSig](https://biosig.sourceforge.net/) |
|:---|:---:|:---:|:---:|:---:|:---:|:---:|
| Read EDF/BDF and Plus annotations | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| Raw digital waveform samples | ✓ | ✓ | ✓ | ✗ | ✓ | ✓ |
| Mixed-rate time window | **One call, native rates** | Per channel | Per channel | Upsampled | Per channel | Shared grid |
| Reuse output buffers | ✓ | ✗ | ✓ | ✗ | ✓ | ✓ |
| One call into unequal-length buffers | ✓ | ✗ | ✗ | ✗ | ✗ | ✗ |
| Read physical values as `float32` | ✓ | ✗ | ✗ | ✗ | ✗ | ✗ |
| Memory-map the source file | ✓ | EDF only | ✗ | ✗ | ✗ | ✗ |
| EDF+D time gaps | **Preserved** | Joined | Rejected | Joined | Rejected | By record |
| Write EDF/BDF | ✓ | ✓ | ✓ | Via edfio | Plus only | ✓ |
| Write one record at a time | ✓ | ✗ | ✓ | ✗ | ✓ | ✓ |
| Flush records and Plus annotations before close | ✓ | ✗ | ✗ | ✗ | ✗ | ✗ |
| [Built-in header anonymization](docs/python-usage.md#anonymize-a-recording-header) | ✓ | ✓ | ✓ | ✓ | ✗ | Ignore names |

For the same second of [mixed-rate data](tests/python_interop.py), one fastbdf call fills two arrays with **32 and 14 samples**. Loading both channels into one MNE `Raw` gives 32 samples each.

fastbdf reads and writes 16-bit EDF, 24-bit BDF and their continuous Plus variants. EDF+D and BDF+D are read-only. Store events as UTF-8 annotations with optional durations or [BioSemi Status codes](docs/python-usage.md#bdf-status-channel).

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
    fp1, fp2 = reader.read_physical(
        ["Fp1", "Fp2"], fastbdf.TimeRange(0, 10), as_list=True
    )
```

Write one channel or equal-rate rows in a single call. Supply whole records using the default settings of `Writer`. This example creates or overwrites `pair.edf` as EDF+.

```python
import fastbdf
import numpy as np

data = np.array([[0.5, 1.0, -0.5, 0.0], [1.0, 2.0, 3.0, 4.0]])
fastbdf.write("pair.edf", data, sample_rate_hz=4, labels=["Fp1", "Fp2"], unit="uV", annotations=[(0.25, "start")])
```

<details>
<summary>C++ · Write the same recording with fastbdf::write()</summary>

```cpp
#include <chrono>

#include <fastbdf/writer.hpp>

int main()
{
    using namespace std::chrono_literals;
    const double data[][4] = {{0.5, 1.0, -0.5, 0.0}, {1.0, 2.0, 3.0, 4.0}};
    fastbdf::write("pair.edf", data, 4,
                   {.labels = {"Fp1", "Fp2"}, .unit = "uV", .annotations = {{250ms, {}, "start"}}});
}
```

</details>

Use `Writer` for custom record durations, more annotation space, mixed rates or streaming data. Both examples below create or overwrite `example.bdf` with two sampling rates and a text annotation.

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
    writer.write_digital(
        [np.array([-200, 0, 200, 400], np.int32), np.array([20], np.int16)]
    )
    writer.add_annotation(onset_s=0.25, text="stimulus")

with fastbdf.Reader("example.bdf") as reader:
    eeg, temp = reader.read_physical(["EEG", "Temp"], fastbdf.TimeRange(0, 1), as_list=True)
    annotation = reader.annotations[0]
    print(f"{eeg.size} EEG samples, {temp.size} temperature sample, {annotation.text}")
    assert (eeg.size, temp.size) == (4, 1)
    assert annotation.text == "stimulus"
```

Use `read_digital` for integer sample codes and `read_physical` for calibrated values. Digital reads default to `int32`. EDF and EDF+ also accept `dtype=np.int16`. The package includes type hints for IDEs, mypy and Pyright. For example, `read_physical("EEG", dtype=np.float32)` returns an `NDArray[np.float32]`.

The keyword-only `mapped` option selects file access for the lifetime of the reader.

| Python call | File access |
| --- | --- |
| `Reader(path)` or `Reader(path, mapped=False)` | Reads by file offset on every request, including repeated short reads. |
| `Reader(path, mapped=True)` | Creates a read-only memory mapping at open. Useful for repeated short reads on a finished recording. Keep the file unchanged until the reader closes. |

[Python and NumPy guide](docs/python-usage.md)

</details>

<details>
<summary>C++ · Write and read back a BDF+ file</summary>

Specify each channel's rate in Hz. The writer chooses the shortest compatible whole number of seconds. Set `info.record_duration` explicitly for shorter records. Inspect `writer.info().record_duration` and `writer.info().signals[i].samples_per_record` for the resulting layout.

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
    info.add_signal({.label = "Fp1", .unit = "uV", .sample_rate_hz = 4});
    info.add_signal({.label = "Temp", .unit = "C", .sample_rate_hz = 1});

    auto writer = fastbdf::Writer::create("example.bdf", info);
    writer.write_digital_record(std::array<std::int32_t, 5>{-200, 0, 200, 400, 20});
    writer.add_annotation({250ms, std::nullopt, "stimulus"});
    writer.close();

    fastbdf::Reader reader("example.bdf");
    const auto channels = reader.select({"Fp1", "Temp"});
    std::vector<std::vector<double>> rows;
    reader.read_physical(channels, {0s, 1s}, rows);
    return rows[0].size() == 4 && rows[1].size() == 1 ? 0 : 1;
}
```

C++ `read_physical` fills `float` or `double` buffers in each channel’s file unit (`reader.signals()[id].unit`). `read_digital` fills `std::int32_t` buffers with digital codes. EDF and EDF+ also support `std::int16_t` digital output. BDF and BDF+ require `std::int32_t` for 24-bit codes. Pass a single channel index for one row or a sequence of indices for multiple rows. Vectors resize to fit the window. To reuse fixed storage, pass non-overlapping spans, each with exactly `reader.sample_count(channel, window)` samples.

When every selected channel has the same sampling rate, pass `fastbdf::MatrixView<double>::row_major(buffer, channels, samples)` directly to `read_physical`. Use `column_major` for sample-interleaved storage or `strided(buffer, channels, samples, fastbdf::MatrixStrides{.channel = row_pitch, .sample = 1})` for a padded matrix or subview. Both strides are in elements. For mixed sampling rates, keep one output row per channel.

In C++, `ReaderOptions::access` defaults to `fastbdf::FileAccess::positional`. To map a finished recording, use `fastbdf::Reader reader(path, {.access = fastbdf::FileAccess::mapped});`.

During recording, call `writer.flush()` to make complete records and annotations readable. If annotations still need space, the writer raises an error and keeps them queued. Call `close()` explicitly to finalize the record count and catch errors. The C++ destructor also attempts to close the file during stack unwinding.

</details>

## Benchmarks

**Interactive charts** · [Linux (WSL2)](https://blog.miyan.site/fastbdf/benchmarks/?lang=en&platform=linux) · [Windows 11](https://blog.miyan.site/fastbdf/benchmarks/?lang=en&platform=windows)

**Public recordings** · [Sleep-EDF](https://blog.miyan.site/fastbdf/benchmarks/?lang=en&dataset=sleep-edf) spans 22 h 5 min at mixed sampling rates. [BioSemi](https://blog.miyan.site/fastbdf/benchmarks/?lang=en&dataset=biosemi) spans 5 min 28 s across 65 channels. We timed nine full reads per configuration. The headline shows the largest lead over the fastest third-party reader across both files and platforms, using default settings. BioSig is included on Linux only. On Windows 11, the same BioSemi read took 17.45 ms with fastbdf C++, 18.29 ms with fastbdf Python and 94.30 ms with MNE, the fastest third-party reader.

**Reusing Python buffers** · For mixed sample rates, pass one array per channel to `reader.read_physical(out=rows)`. In a [separate Sleep-EDF test](benchmarks/comparison/README.md#reusing-python-buffers-at-different-sample-rates), reading all seven channels in one call took **18.00 ms** on Windows 11, down from 35.12 ms with two calls grouped by sample rate in v0.0.2. On Linux (WSL2), the median fell from 12.84 to 11.94 ms.

### Write benchmarks

Seven interfaces write the same 10 minutes of synthetic signals to EDF and BDF. Both drivers map the same input files and prepare fastbdf channel and record views before timing. Both columns use the same time scale. Each speedup divides the writer’s median time by the fastbdf C++ median for that format.

<p align="center">
  <a href="https://blog.miyan.site/fastbdf/benchmarks/?lang=en&amp;platform=linux&amp;op=write">
    <picture>
      <source media="(prefers-color-scheme: dark)" srcset="docs/assets/benchmark-writers-dark.png">
      <img src="docs/assets/benchmark-writers-light.png" width="860" alt="Median times and speedups for seven writers on Linux (WSL2). For 10 minutes of EDF, fastbdf C++ took 23.46 ms and fastbdf Python took 23.77 ms. BDF took 26.74 ms and 27.40 ms respectively.">
    </picture>
  </a>
</p>

Medians cover seven warm-cache runs on a Ryzen 7 9700X under Linux (WSL2). Explore write options and six durations from 15 seconds to 10 minutes · [EDF](https://blog.miyan.site/fastbdf/benchmarks/?lang=en&platform=linux&op=write&format=edf) · [BDF](https://blog.miyan.site/fastbdf/benchmarks/?lang=en&platform=linux&op=write)

<details>
<summary>Read and write times for 10-minute synthetic files (ms)</summary>

| Format | Operation | fastbdf C++ | fastbdf Python | EDFlib |
| --- | --- | ---: | ---: | ---: |
| BDF | Full read | 8.60 | 9.23 | 108.17 |
| BDF | Write | 26.74 | 27.40 | 59.55 |
| EDF | Full read | 6.68 | 7.11 | 86.14 |
| EDF | Write | 23.46 | 23.77 | 44.03 |

</details>

Whole-file timings include open, decoding or encoding, and close. Each case reuses the same caller-provided buffers from warm-up through all measurements. Allocations inside each library are timed. The charts compare memory mapping, float32 output and write policies. Whiskers show the 25th to 75th percentiles.

[Method and reproduction](benchmarks/comparison/README.md) · [Linux results](docs/results/linux/table-en.md) · [Windows results](docs/results/windows/table-en.md)

## Interoperability

| Library | File exchange covered by the test suite |
|---|---|
| edfio and pyEDFlib | Both directions for EDF, BDF, EDF+C and BDF+C, including digital codes, calibration and Plus annotations. |
| EDFlib (C) | Both directions for continuous Plus files. EDFlib also reads classic files written by fastbdf. |
| MNE-Python | Reads fastbdf waveforms and annotations. fastbdf reads EDF+ exported by MNE through edfio. |
| BioSig | Reads all four continuous formats written by fastbdf, with mixed-rate samples checked on their native grids. |

## Documentation

- [Python API and examples](docs/python-usage.md) · [C++ API guide (中文)](docs/cpp-usage.md)
- [Header anonymization in Python](docs/python-usage.md#anonymize-a-recording-header) · [C++ (中文)](docs/cpp-usage.md#文件头匿名化)
- [Cross-library interoperability (中文)](docs/library-comparison.md) · [EDFlib API coverage (中文)](docs/edflib-1.27.md)
- [Reader workloads (中文)](docs/reader-performance.md) · [Writer batching (中文)](docs/writer-performance.md)
- [Contributing and running tests](CONTRIBUTING.md) · [License](LICENSE)
