# EDF/BDF read benchmarks · 2026-12-02

[中文摘要](../README.zh-CN.md) · [English summary](../README.md) · [Python observations, inputs and hashes](results/2026-12-02/python-reads.json) · [Original native run](results/2026-12-02/native-reads.json) · [Shape-checked native full-window rerun](results/2026-12-02/native-full-window.json)

On the public BioSemi recording, reading physical values for all 65 channels via Python took 35.61 ms with fastbdf, 172.52 ms with edfio, and 964.89 ms with pyEDFlib (medians). For a different task, reading 64 digital samples from an already open synthetic BDF+C, fastbdf had the lowest median (4.4 µs) and edfio the lowest P95 (7.2 µs). Opening the BDF and creating its in-memory representation are outside this second timer.

## Environment and inputs

- Measured locally on Windows 11 Pro x64 build 26200, Ryzen 7 9700X (8 cores, 16 logical processors), 47.1 GiB usable RAM, NTFS. Default OS scheduling, no CPU pinning or cache eviction. The Python and native benchmark processes ran sequentially. Each file was freshly written or read before measurement.
- fastbdf 0.1.0 at `2e76edc` with the benchmark changes in this working tree. Native Release, MSVC 19.51 x64, C++20, `/O2 /Ob2 /DNDEBUG`; EDFlib 1.27 and Google Benchmark 1.9.5 from the vcpkg manifest, `x64-windows`. The Python binding was rebuilt from this checkout with scikit-build-core 1.1.2, nanobind 3.1.0 (Release with nanobind's MSVC `/Os` size preference), Python 3.12.16. The locked environment supplied NumPy 2.5.5, edfio 0.4.18 and pyEDFlib 0.1.42. Third-party binary package compiler flags were not independently recorded.
- Python synthetic files contain 120 s, 16 waveform channels in µV, 30 four-second records and 921,720 waveform samples. The four rates 128.25, 256, 512 and 1024 Hz repeat four times. Every channel uses the same deterministic digital sequence in classic and Plus files of the same width. Each Plus file additionally has three UTF-8 events at 0.25, 63.5 and 119.75 s with durations 0.125 s, absent and 0.25 s.
- The Sleep-EDF PSG has 7 channels, 30-second records and 24,168,000 waveform samples at 1 or 100 Hz. The separately distributed hypnogram is used only for annotation correctness. The BioSemi BDF has 65 channels at 1024 Hz including Status, 328 one-second records and 21,831,680 samples. Both timed public files are classic format. The Python JSON gives byte length, SHA-256, channel labels, units and samples per record for all six inputs. [Sleep-EDF PSG](https://physionet.org/files/sleep-edfx/1.0.0/sleep-cassette/SC4001E0-PSG.edf) · [Sleep-EDF hypnogram](https://physionet.org/files/sleep-edfx/1.0.0/sleep-cassette/SC4001EC-Hypnogram.edf) · [BioSemi BDF](https://s3.amazonaws.com/openneuro.org/ds005284/sub-001/eeg/sub-001_task-26ByBiosemi_eeg.bdf) · [OpenNeuro dataset](https://doi.org/10.18112/openneuro.ds005284.v1.0.0)

## Python public APIs

**Build and import provenance.** The source checkout was `D:\github\miyanyan\fastbdf` on branch `measure-packed-batch-sizes`, based on `2e76edc5804b80623a09d0318703b135c7019c58`. The benchmarks ran with uncommitted driver changes. The fastbdf headers and binding sources matched that commit. The original `pixi run --locked -e mne install-binding` invocation built and installed `fastbdf-0.1.0-cp312-abi3-win_amd64.whl` from this checkout (wheel SHA-256 `bcebad41934f36d817b0c0865af03becd6e934f7e190a90e9d455686f668e43c`).

During review, importing fastbdf again in the same environment, without reinstalling, resolved `fastbdf.__file__` to `D:\github\miyanyan\fastbdf\.pixi\envs\mne\Lib\site-packages\fastbdf.pyd`. Its SHA-256 was `4f6a3362a73ae95e8d49bd04c43113a193fc1df9d97fbbbf1d398b369c2b9869`, matching the installed wheel's `RECORD`. The distribution's `direct_url.json` names the checkout above. These are post-run provenance checks; the original timing JSON records the package version.

**Open and read.** Each cell is median [P25, P75] elapsed milliseconds across nine measured opens. Each workload/engine has one unrecorded warm-up. The script rotates which engine goes first. All three open the same file, return one float64 array per channel in file order and in its header unit, and release the reader. First screen requests samples in [0 s, 10 s). Full reads request every sample. For Plus, both workloads retrieve **all** events, including those after 10 s, and normalize text, onset and optional duration inside the timer. Classic files have no Plus events. Imports, fixture generation, SHA-256, result comparison and disposal of the returned arrays are outside the timer.

| Input | Waveforms | fastbdf | edfio | pyEDFlib |
|---|---|---:|---:|---:|
| Synthetic EDF | First 10 s | 0.26 [0.24, 0.27] | 0.98 [0.87, 1.03] | 2.69 [2.67, 2.74] |
| Synthetic EDF | Full | 1.55 [1.49, 1.59] | 2.83 [2.70, 3.00] | 29.89 [29.37, 30.02] |
| Synthetic EDF+C | First 10 s | 0.37 [0.36, 0.41] | 1.13 [0.98, 1.47] | 3.00 [2.95, 3.15] |
| Synthetic EDF+C | Full | 1.62 [1.55, 1.68] | 2.85 [2.81, 3.00] | 29.83 [29.74, 30.17] |
| Synthetic BDF | First 10 s | 0.29 [0.27, 0.36] | 5.90 [5.78, 6.18] | 3.40 [3.37, 3.42] |
| Synthetic BDF | Full | 1.74 [1.68, 1.84] | 6.77 [6.76, 6.88] | 36.89 [36.82, 37.19] |
| Synthetic BDF+C | First 10 s | 0.42 [0.41, 0.50] | 6.13 [5.90, 6.28] | 3.85 [3.77, 4.10] |
| Synthetic BDF+C | Full | 2.02 [1.92, 2.21] | 7.72 [7.21, 9.08] | 39.04 [38.82, 39.39] |
| Sleep-EDF PSG | First 10 s | 0.15 [0.12, 0.32] | 0.88 [0.73, 1.02] | 0.32 [0.29, 0.33] |
| Sleep-EDF PSG | Full | 31.14 [30.79, 31.21] | 62.63 [61.78, 63.69] | 826.44 [820.56, 828.44] |
| BioSemi BDF | First 10 s | 1.69 [1.63, 1.76] | 128.62 [127.68, 130.89] | 29.49 [29.38, 30.93] |
| BioSemi BDF | Full | 35.61 [31.54, 36.72] | 172.52 [166.89, 200.70] | 964.89 [964.51, 969.24] |

**Open reader, random position.** Cells are median / P95 elapsed **microseconds** over 240 single-channel, 64-sample requests. Each engine gets the same channel and offset sequence (NumPy seed 2026) and one warm-up request. The clock covers the public call and allocation of an independent int32 output. File open, annotation access, close and comparisons are outside the timer. edfio uses lazy EDF access for this workload and first screen, eager EDF access for full reads, and eager BDF loading on open in all three workloads. fastbdf submits the physical multichannel window in one call; edfio and pyEDFlib read the requested slices per channel. These are end-to-end API costs. [Driver](../benchmarks/library_reads.py) · [edfio reader API](https://edfio.readthedocs.io/en/stable/reference.html) · [pyEDFlib reader API](https://pyedflib.readthedocs.io/en/latest/ref/edfreader.html)

| Input | fastbdf | edfio | pyEDFlib |
|---|---:|---:|---:|
| Synthetic EDF | 4.3 / 8.2 | 9.9 / 14.4 | 8.2 / 12.2 |
| Synthetic EDF+C | 4.3 / 8.6 | 10.1 / 22.8 | 8.2 / 16.2 |
| Synthetic BDF | 4.2 / 8.3 | 5.7 / 6.2 | 9.2 / 13.4 |
| Synthetic BDF+C | 4.4 / 9.6 | 5.9 / 7.2 | 9.4 / 14.7 |
| Sleep-EDF PSG | 11.7 / 20.9 | 9.5 / 25.2 | 15.5 / 36.2 |
| BioSemi BDF | 4.6 / 10.6 | 16.5 / 18.8 | 13.6 / 20.5 |

After **each** physical read, compare channel count, shape, float64 dtype and every value against both peers, with relative tolerance `1e-12` and absolute tolerance `64 × float64 epsilon × max(abs(physical_min), abs(physical_max))` per channel. Compare the complete Plus event list with the fixture's expected times, duration and text. Every short read must return an owned int32 array of length 64 with exactly equal codes. The independent interoperability test also reads known digital codes and physical calibration endpoints in both directions for all four formats. [Interoperability test](../tests/python_interop.py)

## Native C++ / EDFlib C API

The synthetic continuous BDF+ fixture has 1,000 one-second records, 16 channels at 1024 Hz and 46.875 MiB of packed waveform bytes. In each record the digital code at flattened channel-major index `i` is `i - 8192`. Both readers use the same deterministic fastbdf writer fixture, skip user-event loading and return int32 digital codes. There are timekeeping annotations and no user events. Single-channel scan reuses an output buffer. Full window reads all channels including output allocation; EDFlib seeks and reads each channel, fastbdf requests the multichannel window. Both include a checksum and exclude the point-by-point validation against the input formula, input generation and reader open/close. [Native driver](../benchmarks/bench.cpp)

| Workload | fastbdf, ms | EDFlib 1.27, ms |
|---|---:|---:|
| One channel, 1,024,000 samples | 4.96 [4.82, 5.36] | 42.09 [41.95, 42.33] |
| Full window, 16,384,000 samples | 24.40 [23.99, 25.52] | 691.45 [685.83, 694.55] |

Values are median [P25, P75] of seven Google Benchmark repetition means (`real_time`, converted from ns). Repetitions were randomly interleaved; warm-up 0.1 s and minimum measurement time 0.15 s. The raw JSON retains iteration counts, individual repetitions, counters and aggregates. Python timings above use different files, units and open/close boundaries.

The single-channel row uses the original native run. Both full-window cells use the subsequent full-window-only paired run. In the original driver, a row containing a correct but incomplete prefix could pass sample validation. The revised driver checks for exactly 16 channels and 1,024,000 samples per channel while timing is paused, then verifies every digital code. In a four-record diagnostic, an extra channel, a missing channel, an empty row and a one-sample-short row each produced a benchmark error with no throughput result. The Python and single-channel timings were retained from the first run.

## Reproduce

Run from the repository root with Pixi, an MSVC C++20 toolchain and bootstrapped vcpkg (`VCPKG_ROOT`). Keep the public files under the names below, or pass their actual paths. Omitting both `--file` arguments measures only the four generated fixtures. Output paths can point to any existing directory.

```powershell
cmake --preset dev
cmake --build --preset dev
pixi run --locked -e mne install-binding
pixi run --locked -e mne build-mne
pixi run --locked -e mne python benchmarks/library_reads.py --repeats 9 --windows 240 --seed 2026 --file build/public-fixtures/SC4001E0-PSG-complete.edf --file build/public-fixtures/sub-001_task-26ByBiosemi_eeg.bdf --json python-reads.json
build/dev/benchmarks/Release/fastbdf_bench.exe 1000 '--benchmark_filter=^(fastbdf|EDFlib)/(scan_single|full_window)/' --benchmark_min_warmup_time=0.1 --benchmark_min_time=0.15s --benchmark_repetitions=7 --benchmark_enable_random_interleaving=true --benchmark_display_aggregates_only=true --benchmark_out=native-reads.json --benchmark_out_format=json
build/dev/benchmarks/Release/fastbdf_bench.exe 1000 '--benchmark_filter=^(fastbdf|EDFlib)/full_window/' --benchmark_min_warmup_time=0.1 --benchmark_min_time=0.15s --benchmark_repetitions=7 --benchmark_enable_random_interleaving=true --benchmark_display_aggregates_only=true --benchmark_out=native-full-window.json --benchmark_out_format=json
```

```powershell
$env:FASTBDF_INTEROP_FILE = (Resolve-Path 'build/public-fixtures/SC4001E0-PSG-complete.edf').Path
ctest --preset dev -j4
build/dev/tests/Release/fastbdf_interop.exe build/public-fixtures/SC4001EC-Hypnogram.edf
pixi run --locked -e mne ctest --preset python-binding
pixi run --locked -e mne ctest --preset mne
```

### Recalculate the README values

Run this Python snippet from the repository root. It reads individual observations and excludes Google Benchmark's precomputed aggregates. Python P95 uses linear interpolation over the 240 individual requests.

```python
import json
from pathlib import Path
from statistics import median, quantiles

root = Path("docs/results/2026-12-02")
files = json.loads((root / "python-reads.json").read_bytes())["files"]
observations = {f["file"]: f["observations_ms"] for f in files}
for file, workload in [
    ("sub-001_task-26ByBiosemi_eeg.bdf", "full"),
    ("mixed-plus.bdf", "first10s"),
    ("mixed-plus.bdf", "digital64"),
]:
    for engine, times in observations[file][workload].items():
        if workload == "digital64":
            p95_us = 1000 * quantiles(times, n=100, method="inclusive")[94]
            print(file, workload, engine, f"{p95_us:.1f} us")
        else:
            print(file, workload, engine, f"{median(times):.2f} ms")

runs = json.loads((root / "native-full-window.json").read_bytes())["benchmarks"]
for engine in ("fastbdf", "EDFlib"):
    rows = [r for r in runs if r["run_type"] == "iteration"
            and r["run_name"] == f"{engine}/full_window/1000/real_time"]
    assert len(rows) == 7 and all(
        r["time_unit"] == "ns" and not r.get("error_occurred") for r in rows
    )
    print("full_window", engine, f"{median(r['real_time'] for r in rows) / 1e6:.2f} ms")
```

## Coverage and earlier results

- **Validated in this run.** All 104 native/EDFlib tests passed with the public PSG; a separate EDFlib differential read matched all 154 hypnogram events. Python binding and two-way edfio/pyEDFlib interoperability passed. MNE 1.13.2 passed the waveform/event interoperability test. On WSL2 Ubuntu, BioSig passed four native mixed-rate waveform/event tests using the existing Ubuntu 2.6.0-1ubuntu1 packages. [MNE test](../tests/mne_compare.py) · [BioSig test](../tests/biosig.cpp) · [BioSig build instructions](library-comparison.md)
- **Performance scope.** Historical MNE timings selected the 64 BioSemi EEG channels and converted their output to volts. The current Python run includes Status and retains file units for all 65 channels. For MNE and BioSig this round covered interoperability only. Fixture writes used ordinary OS buffering. No cold cache, forced durability, write throughput or packed batch size was measured.
- **Historical measurements.** [Classic EDF/BDF cross-library comparison](library-comparison.md), [MNE in SI volts](python-benchmark.md), [interactive reader workloads](reader-performance.md) and [writer batching and finalization](writer-performance.md) have their own hardware, inputs and timing scopes. No numbers in the tables above were copied from those runs.
