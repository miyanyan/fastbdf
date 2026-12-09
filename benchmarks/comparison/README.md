# EDF and BDF waveform comparison

This benchmark measures six public library interfaces from a Python process. It uses fastbdf's installed NumPy extension and the Python APIs of edfio, pyEDFlib and MNE. A small C adapter calls EDFlib and BioSig directly and places their output in NumPy arrays. The timings include these call boundaries and array allocations. For a comparison compiled entirely in C++, see the [Google Benchmark suite](../bench.cpp).

## Reproduce the published run

The [observations](../../docs/results/2026-12-09/comparison.json) were collected on a Ryzen 7 9700X, Ubuntu 24.04 under WSL2, with temporary recordings on the Linux filesystem. The Python environment used the published fastbdf wheel. The C adapter used GCC 13.3, Release mode, EDFlib 1.27 and Ubuntu's libbiosig-dev 2.6.0-1ubuntu1 (runtime version 3.0.2).

With Python 3.12, CMake 3.25+, a C compiler and the EDFlib and BioSig development packages installed, run from the repository root:

```sh
python3.12 -m venv .venv
. .venv/bin/activate
python -m pip install fastbdf==0.0.1 numpy==2.4.6 edfio==0.4.18 pyEDFlib==0.1.42 mne==1.13.2
cmake -S benchmarks/comparison -B build/comparison -DCMAKE_BUILD_TYPE=Release -DPython3_EXECUTABLE="$(command -v python)"
cmake --build build/comparison --config Release
ctest --test-dir build/comparison -C Release --output-on-failure
```

On Debian/Ubuntu the development packages are called `libedf-dev` and `libbiosig-dev`. To reproduce with EDFlib 1.27 on a distribution that packages another version, supply `-DEDFLIB_INCLUDE=/path/to/include -DEDFLIB_LIBRARY=/path/to/libEDFlib.a` at configure time. The report records the linked versions. To measure a checkout with the project's locked Python dependencies, install the same native development libraries and run `pixi run --locked -e mne bench-comparison`.

CTest runs [run.py](run.py) and saves all observations, versions, input hashes, percentiles and unsupported operations to `build/comparison/comparison.json`. To change the seed, repetitions or number of requests, run the script directly with `--peers` pointing to the built shared library and `--json` pointing to an output file. Render the README matrix with `python benchmarks/comparison/table.py build/comparison/comparison.json` (add `--language zh` for Chinese). The [larger-file suite](../../CONTRIBUTING.md#benchmarks) also exercises mixed sampling rates, Plus events, Sleep-EDF and BioSemi recordings.

### Render the comparison charts

From the repository root, render both README figures from the same JSON used for the tables. Each cell divides the measured time by the fastest supported result for that format and workload. The tables retain the absolute timings.

```sh
python benchmarks/comparison/plot.py docs/results/2026-12-09/comparison.json docs/assets/benchmark-en.png
python benchmarks/comparison/plot.py docs/results/2026-12-09/comparison.json docs/assets/benchmark-zh.png --language zh
```

The renderer uses Matplotlib. For Chinese labels, install Noto Sans CJK SC or pass a CJK font file with `--font`. To visualize a new run, use `build/comparison/comparison.json` as the input.

## Workloads

Each input has 16 EEG channels at 256 Hz for 120 seconds, with one-second records. A seeded generator creates the same physical waveforms for EDF and BDF. edfio encodes each input once before timing. Every implementation reads identical bytes for a given format. One warm-up is discarded per workload and the engine order rotates over seven measured repetitions. All runs use warm filesystem caches.

| Workload | Timed work | Output check outside the timer |
| --- | --- | --- |
| Open | Open the file with each library's normal waveform reader and close it. | The same input is decoded in the read workloads. |
| First 10 s / full | Open, return one owned channel-major float64 matrix in µV, then close. | Compare every sample against the decoded fixture, absolute tolerance 1e-10 µV. |
| Random digital P95 | On an open reader, request 64 consecutive digital codes from a seeded random channel and offset. Pool 64 request timings per repetition. | Compare every returned int32 code exactly. |
| Random session | Open, run those same 64 requests, retain the returned arrays, then close. Includes setup and the first request. | Same sample check as the per-request metric. |
| Plus annotations | Open the EDF+C or BDF+C variant, materialize its 120 event labels, onsets and durations, then close. | Compare all event tuples to the generated sequence. |
| Write | Starting with a float64 matrix in µV, declare channels and calibration, encode all waveforms, and finalize the file. Each repetition writes to a fresh path. | Reopen the file and check its format, sample counts, labels, units, sampling rates and every physical sample within one quantization step (plus 1% numerical tolerance). |

The waveform fixtures use classic EDF and BDF. The event fixtures contain the same signals with one timed annotation per second. The write comparison allows either classic or continuous Plus output of the requested bit depth and measures waveform encoding only. EDFlib writes Plus files. MNE 1.13.2 uses edfio for EDF and BDF export. The timer includes any layout or unit conversion and closes the file without requesting a disk flush to stable storage.

MNE's public waveform reader exposes calibrated data, so its digital-code cells are unavailable. The archived 0.0.1 comparison also skipped MNE's BDF writer. The current suite measures it and validates the 24-bit output. BioSig's digital adapter decodes the entire file into its per-reader buffer at the first request, then copies the requested codes. edfio loads BDF sample data when opening. Read the session median alongside the per-request P95 to see those setup costs. [MNE Raw API](https://mne.tools/1.13/generated/mne.io.Raw.html)
