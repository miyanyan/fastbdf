# EDF/BDF benchmarks · December 7, 2026

See the [current positional and mapped results](benchmark-2026-12-08.md) or the [archived automatic-mapping experiment](benchmark-default-short-reads.md).

fastbdf `1bf95b3` on Windows 11 Pro x64 (build 26200), AMD Ryzen 7 9700X, 8 cores and 16 threads. Release build with MSVC 19.51. The locked Python environment used Python 3.12.16, fastbdf 0.1.0, NumPy 2.5.5, edfio 0.4.18, pyEDFlib 0.1.42 and MNE 1.13.2. Native comparisons used EDFlib 1.27 and Google Benchmark 1.9.5. The benchmark processes ran sequentially with normal scheduling and a warm OS file cache.

## Python waveform I/O

The mapped reader had lower elapsed time than both Python peers in all 24 input/workload combinations in the primary run and the repeat. The default reader led both peers in 21 of 24 in each run. Its three exceptions were the 64-code P95 on synthetic BDF, synthetic BDF+C and Sleep-EDF.

Each library opened the same recording, returned one float64 waveform per channel at its native rate and in its header unit, then closed the file. The first window covers [0, 10 s). Both physical reads on Plus files also retrieve every event. The open-only timer covers opening and closing without requesting waveforms. edfio uses lazy EDF access for open-only, first window and random reads, eager EDF access for full reads, and eager BDF access throughout.

Random requests read the same 64 digital codes from an already-open reader into an independent int32 array. Seed 2026 fixes each channel and offset. The driver warms each workload once, rotates engine order, and checks every sample, shape, dtype and Plus event outside the timer. The tables use nine-run medians for open and physical reads and P95 over 240 requests for digital reads. [Driver](../benchmarks/library_reads.py) · [Primary observations and input hashes](results/2026-12-07/python-reads.json) · [Independent repeat](results/2026-12-07/python-repeat.json)

The four synthetic files contain the same 120 s of waveforms on 16 channels at 128.25, 256, 512 and 1024 Hz. Each Plus file also has three events. Sleep-EDF contributes 7 mixed-rate channels (24,168,000 samples). The BioSemi recording contributes all 65 channels including Status (21,831,680 samples). [Sleep-EDF PSG](https://physionet.org/files/sleep-edfx/1.0.0/sleep-cassette/SC4001E0-PSG.edf) · [BioSemi BDF](https://s3.amazonaws.com/openneuro.org/ds005284/sub-001/eeg/sub-001_task-26ByBiosemi_eeg.bdf) · [BioSemi dataset](https://doi.org/10.18112/openneuro.ds005284.v1.0.0)

| Input | Workload | fastbdf default | fastbdf mapped | edfio | pyEDFlib |
| --- | --- | ---: | ---: | ---: | ---: |
| Synthetic EDF | Open + close (ms) | **0.060** | 0.069 | 0.486 | 0.079 |
| Synthetic EDF | Open + first 10 s (ms) | **0.22** | 0.23 | 0.89 | 2.81 |
| Synthetic EDF | Open + full read (ms) | **1.12** | 1.45 | 2.61 | 31.04 |
| Synthetic EDF | 64 digital samples, P95 (µs) | 12.4 | **2.1** | 12.7 | 16.3 |
| Synthetic EDF+C | Open + close (ms) | 0.245 | **0.110** | 0.530 | 0.451 |
| Synthetic EDF+C | Open + first 10 s (ms) | 0.42 | **0.31** | 1.15 | 3.40 |
| Synthetic EDF+C | Open + full read (ms) | **1.26** | 1.46 | 2.68 | 31.94 |
| Synthetic EDF+C | 64 digital samples, P95 (µs) | 10.0 | **1.9** | 12.6 | 16.0 |
| Synthetic BDF | Open + close (ms) | **0.071** | 0.107 | 5.365 | 0.189 |
| Synthetic BDF | Open + first 10 s (ms) | **0.20** | 0.28 | 5.76 | 3.57 |
| Synthetic BDF | Open + full read (ms) | **1.32** | 1.93 | 6.78 | 39.67 |
| Synthetic BDF | 64 digital samples, P95 (µs) | 11.9 | **2.5** | 6.4 | 16.4 |
| Synthetic BDF+C | Open + close (ms) | 0.286 | **0.154** | 5.016 | 0.726 |
| Synthetic BDF+C | Open + first 10 s (ms) | 0.40 | **0.29** | 5.67 | 4.09 |
| Synthetic BDF+C | Open + full read (ms) | **1.53** | 1.90 | 6.99 | 39.94 |
| Synthetic BDF+C | 64 digital samples, P95 (µs) | 13.0 | **2.9** | 12.3 | 22.4 |
| Sleep-EDF PSG | Open + close (ms) | **0.072** | 0.081 | 0.512 | 0.091 |
| Sleep-EDF PSG | Open + first 10 s (ms) | **0.10** | 0.11 | 0.64 | 0.26 |
| Sleep-EDF PSG | Open + full read (ms) | **32.60** | 42.61 | 60.88 | 876.28 |
| Sleep-EDF PSG | 64 digital samples, P95 (µs) | 16.2 | **4.3** | 11.4 | 29.3 |
| BioSemi BDF | Open + close (ms) | **0.148** | 0.226 | 124.926 | 0.329 |
| BioSemi BDF | Open + first 10 s (ms) | **1.46** | 1.74 | 126.69 | 31.47 |
| BioSemi BDF | Open + full read (ms) | **24.01** | 37.91 | 165.96 | 1,024.83 |
| BioSemi BDF | 64 digital samples, P95 (µs) | 19.5 | **4.4** | 30.5 | 31.1 |

## Random-read optimization

At baseline `241c297`, the slow cases included BDF readers paying for file I/O on each request and low-rate Sleep-EDF channels spanning several interleaved records. The default reader now combines small reads across nearby records. The optional mapped reader serves those requests from a read-only file mapping. Opening creates the mapping and subsequent access faults in pages as needed. Keep the underlying file intact while mapped. Full-recording scans often favored the default reader on this machine. [Baseline observations](results/2026-12-07/python-before.json)

| 64-code P95 (µs) | Baseline default | Current default | Current mapped | Repeat mapped | Repeat edfio | Repeat pyEDFlib |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Synthetic EDF | 11.9 | 12.4 | 2.1 | 2.5 | 15.0 | 17.8 |
| Synthetic EDF+C | 12.3 | 10.0 | 1.9 | 1.9 | 11.8 | 16.0 |
| Synthetic BDF | 13.0 | 11.9 | 2.5 | 2.4 | 6.5 | 16.7 |
| Synthetic BDF+C | 12.4 | 13.0 | 2.9 | 2.3 | 8.0 | 17.3 |
| Sleep-EDF PSG | 23.0 | 16.2 | 4.3 | 6.4 | 15.3 | 34.0 |
| BioSemi BDF | 13.5 | 19.5 | 4.4 | 2.9 | 17.0 | 20.9 |

## Native API against EDFlib

Both implementations use 1,000 one-second BDF+ records with 16 channels at 1024 Hz (16,384,000 digital samples). The writer timer includes file creation through finalization with ordinary OS buffering. An independent EDFlib reader verifies the resulting codes. Reader scans keep the file open, the full-window case includes allocating the output, and the first-screen case includes opening and closing the file. Neither native reader loads user events here. Seven randomly interleaved repetitions use wall time. For the two P95 rows the table takes the median of the seven per-repetition P95 counters. Other rows use the median of repetition means. [Driver](../benchmarks/bench.cpp) · [Individual repetitions](results/2026-12-07/native.json)

| Workload | fastbdf default | EDFlib 1.27 |
| --- | ---: | ---: |
| Scan one channel (ms) | **6.12** | 45.17 |
| Scan each channel in turn (ms) | **99.62** | 727.74 |
| Full 16-channel window (ms) | **16.05** | 728.61 |
| 512 random reads (ms) | **3.48** | 4.50 |
| One random read, P95 (µs) | **11.40** | 13.30 |
| Open + first 10 s, P95 (µs) | **1,088.30** | 7,651.10 |
| Write and finalize (ms) | **28.64** | 80.40 |

## MNE-Python

The Python comparison returns C-contiguous float64 matrices in volts. On the BioSemi file it selects the 64 EEG channels and excludes Status. First-window and full reads include open and close, with one warm-up and five paired measurements in alternating order. The random window reads four channels for four seconds from open readers. Peak working set for a full read includes imports and the result, measured in a fresh process for each engine. [Python driver](../benchmarks/python_bench.py) · [Python results](results/2026-12-07/mne-python.txt)

| Synthetic BDF | fastbdf default | MNE 1.13.2 |
| --- | ---: | ---: |
| Open + first 10 s (ms) | **0.579** | 4.475 |
| 4-channel window, median (ms) | **0.139** | 0.523 |
| Open + full read (ms) | **6.336** | 19.030 |
| 4-channel window, P95 (ms) | **0.183** | 0.641 |
| Full-read peak working set (MiB) | **77.3** | 123.3 |

| BioSemi BDF | fastbdf default | MNE 1.13.2 |
| --- | ---: | ---: |
| Open + first 10 s (ms) | **0.966** | 5.735 |
| 4-channel window, median (ms) | **0.153** | 0.895 |
| Open + full read (ms) | **30.940** | 88.849 |
| 4-channel window, P95 (ms) | **0.190** | 1.058 |
| Full-read peak working set (MiB) | **211.3** | 256.4 |

The separate C++ comparison generates continuous Plus recordings, reads the complete float64 matrix, converts to volts and compares every value in MNE and against the fixture formula. Each engine is warmed up, then measured five times. [Native/MNE driver](../benchmarks/mne_bench.py) · [Native/MNE results](results/2026-12-07/mne-native.txt)

| Input | Channels × samples | fastbdf C++ (ms) | MNE (ms) |
| --- | --- | ---: | ---: |
| EDF+ | 16 × 262,144 | **9.153** | 14.047 |
| BDF+ | 16 × 262,144 | **10.864** | 26.936 |

## Reproduce

From the repository root, use a C++20 toolchain, bootstrapped vcpkg with `VCPKG_ROOT` set, and Pixi. Download the two linked public files into `build/public-fixtures` under the names used below, or substitute their paths. The Python driver also runs standalone with just its four synthetic inputs.

```powershell
cmake --preset dev
cmake --build --preset dev
pixi run --locked -e mne install-binding
pixi run --locked -e mne python benchmarks/library_reads.py --include-mapped --repeats 9 --windows 240 --seed 2026 --file build/public-fixtures/SC4001E0-PSG-complete.edf --file build/public-fixtures/sub-001_task-26ByBiosemi_eeg.bdf --json python-reads.json
build/dev/benchmarks/Release/fastbdf_bench.exe 1000 '--benchmark_filter=^(fastbdf|EDFlib)/(write|scan_single|scan_all|full_window|random_windows|random_request_p95|first_screen_p95)/' --benchmark_min_warmup_time=0.1 --benchmark_min_time=0.15s --benchmark_repetitions=7 --benchmark_enable_random_interleaving=true --benchmark_display_aggregates_only=true --benchmark_out=native.json --benchmark_out_format=json
pixi run --locked -e mne python benchmarks/python_bench.py --file build/public-fixtures/sub-001_task-26ByBiosemi_eeg.bdf
pixi run --locked -e mne bench-mne
```

Windows and WSL2 Ubuntu each passed 108 native and EDFlib tests, including the public PSG and mapped-view lifetime tests. The Windows binding, Python interoperability and MNE suites also passed. Four additional BioSig tests on Ubuntu checked file interoperability. BioSig timing was outside this run. [Library interoperability](library-comparison.md)
