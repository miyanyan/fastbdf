# EDF and BDF waveform comparison

This benchmark measures six public library interfaces from a Python process. It uses fastbdf's installed NumPy extension and the Python APIs of edfio, pyEDFlib and MNE. A small C adapter calls EDFlib and BioSig directly and places their output in NumPy arrays. The timings include these call boundaries and array allocations. For a comparison compiled entirely in C++, see the [Google Benchmark suite](../bench.cpp).

## Reproduce the README measurements

The [six-library report](../../docs/results/2026-12-09/quantization/comparison.json) uses fastbdf source commit `f38c255` on a Ryzen 7 9700X, Ubuntu 24.04 under WSL2, with temporary files on the Linux filesystem. The extension and C adapter used GCC 13.3 in Release mode. The fastbdf package metadata still reads 0.0.1. The [earlier PyPI wheel measurements](../../docs/results/2026-12-09/comparison.json) are archived separately.

From the repository root, with Python 3.12 and the EDFlib and BioSig development packages installed:

```sh
python3.12 -m venv .venv
. .venv/bin/activate
python -m pip install numpy==2.4.6 edfio==0.4.18 pyEDFlib==0.1.42 mne==1.13.2 .
cmake -S benchmarks/comparison -B build/comparison -DCMAKE_BUILD_TYPE=Release
cmake --build build/comparison --config Release
python benchmarks/comparison/run.py --peers build/comparison/libcomparison_peers.so --repeats 15 --json build/comparison/run-1.json
python benchmarks/comparison/run.py --peers build/comparison/libcomparison_peers.so --repeats 15 --json build/comparison/run-2.json
```

The README pools the raw observations from both invocations and computes each workload's median (P95 for individual digital requests). Each invocation discards one warm-up and rotates library order across repetitions. The published report stores the two batches consecutively and includes versions, seed and input hashes. The C adapter used EDFlib 1.27 and Ubuntu's libbiosig-dev 2.6.0-1ubuntu1 (runtime version 3.0.2). On Debian/Ubuntu the development packages are `libedf-dev` and `libbiosig-dev`. To use a specific EDFlib build, set `-DEDFLIB_INCLUDE=/path/to/include -DEDFLIB_LIBRARY=/path/to/libEDFlib.a` at configure time. For a single run with the project's locked Python dependencies, use `pixi run --locked -e mne bench-comparison`.

### Compare fastbdf builds

The [paired observations](../../docs/results/2026-12-09/quantization/write-pairs.json) compare `5ffbd97` (batched writes) with `f38c255` (optimized quantization). Linux used GCC 13.3 and Windows x64 used xclang 23.1.5 targeting MSVC. On each platform, install the respective source revisions and the comparison dependencies in two separate Python environments. Run the existing write workload in alternating order, discarding one warm-up per format and build:

```sh
python benchmarks/comparison/paired_writes.py --before-python /path/to/before/python --after-python /path/to/after/python --json paired.json
```

Each worker writes and closes a fresh recording, then reopens and checks it outside the timer. The [native C++ timings](../../docs/results/2026-12-09/quantization/native-write.json) use the existing `fastbdf_writer_bench edf-physical` and `bdf-physical` cases, built with GCC 13.3 at `-O3`. Each case writes 1,024 records through `write_record`. The README reports the median `total_ms` from 15 measured runs per build and format after warm-up.

### Render tables and figures

From the repository root, use the archived reports to regenerate both README figures and the tables:

```sh
results=docs/results/2026-12-09/quantization
for lang in en zh; do
    python benchmarks/comparison/table.py "$results/comparison.json" --language "$lang"
    python benchmarks/comparison/plot.py "$results/comparison.json" "docs/assets/benchmark-$lang.png" --language "$lang" --write-pairs "$results/write-pairs.json"
    python benchmarks/comparison/plot.py "$results/comparison.json" "docs/assets/benchmark-reads-$lang.png" --language "$lang"
done
```

The renderer uses Matplotlib. For Chinese labels, install Noto Sans CJK SC or pass a CJK font file with `--font`. The [larger-file suite](../../CONTRIBUTING.md#benchmarks) also exercises mixed sampling rates, Plus events, Sleep-EDF and BioSemi recordings.

## Workloads

Each input has 16 EEG channels at 256 Hz for 120 seconds, with one-second records. A seeded generator creates the same physical waveforms for EDF and BDF. edfio encodes each input once before timing. Every implementation reads identical bytes for a given format. One warm-up is discarded per workload and the engine order rotates over the measured repetitions. All runs use warm filesystem caches.

| Workload | Timed work | Output check outside the timer |
| --- | --- | --- |
| Open | Open the file with each library's normal waveform reader and close it. | The same input is decoded in the read workloads. |
| First 10 s / full | Open, return one owned channel-major float64 matrix in µV, then close. | Compare every sample against the decoded fixture, absolute tolerance 1e-10 µV. |
| Random digital P95 | On an open reader, request 64 consecutive digital codes from a seeded random channel and offset. Pool 64 request timings per repetition. | Compare every returned int32 code exactly. |
| Random session | Open, run those same 64 requests, retain the returned arrays, then close. Includes setup and the first request. | Same sample check as the per-request metric. |
| Plus annotations | Open the EDF+C or BDF+C variant, materialize its 120 event labels, onsets and durations, then close. | Compare all event tuples to the generated sequence. |
| Write | Starting with a float64 matrix in µV, declare channels and calibration, encode all waveforms, and finalize the file. Each repetition writes to a fresh path. | Reopen the file and check its format, sample counts, labels, units, sampling rates and every physical sample within one quantization step (plus 1% numerical tolerance). |

The waveform fixtures use classic EDF and BDF. The event fixtures contain the same signals with one timed annotation per second. The write comparison allows either classic or continuous Plus output of the requested bit depth and measures waveform encoding only. EDFlib writes Plus files. MNE 1.13.2 uses edfio for EDF and BDF export. The timer includes any layout or unit conversion and closes the file without requesting a disk flush to stable storage.

MNE's public waveform reader exposes calibrated data, so its digital-code cells are unavailable. BioSig's digital adapter decodes the entire file into its per-reader buffer at the first request, then copies the requested codes. edfio loads BDF sample data when opening. Read the session median alongside the per-request P95 to see those setup costs. [MNE Raw API](https://mne.tools/1.13/generated/mne.io.Raw.html)
