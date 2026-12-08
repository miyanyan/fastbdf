# Archived Windows automatic-mapping experiment · December 7, 2026

This report measures the automatic short-read mapping tested at `a07835c`. The current reader uses positional I/O by default and requires an explicit argument to enable mapping. See the [current benchmark results](benchmark-2026-12-08.md).

The default Python reader at `a07835c` finished ahead of both edfio and pyEDFlib in all 24 file/workload pairs in two independent runs. At `1bf95b3` the default reader led in 21 of 24 in both runs. The three former exceptions were random single-channel reads of 64 digital samples. The same input SHA-256s, seed, request counts and correctness checks were used throughout. [Prior measurements](benchmark-2026-12-07.md) · [Benchmark driver](../benchmarks/library_reads.py)

## The three former exceptions

Each cell gives P95 in microseconds for run 1 / run 2. Each run includes 240 requests. The Python call returns an independently owned int32 array, and all four readers must return exactly the same codes for every request.

| Input | Previous default | New default | edfio | pyEDFlib |
| --- | ---: | ---: | ---: | ---: |
| Synthetic BDF | 11.90 / 12.20 | 2.60 / 2.60 | 6.50 / 6.90 | 27.20 / 27.00 |
| Synthetic BDF+C | 13.02 / 12.81 | 2.50 / 2.50 | 7.30 / 6.70 | 27.41 / 27.43 |
| Sleep-EDF PSG | 16.23 / 20.81 | 4.70 / 4.70 | 11.80 / 13.00 | 49.61 / 48.90 |

In the experiment, the first short request on Windows used the existing file handle. On a subsequent request of at most 1 KiB of packed samples the reader tried to map the same local file under a read-handle opportunistic lock. It gathered only the selected channel bytes across record boundaries and released the view when a writer requested access. If mapping was unavailable, the reader continued with positional reads. [Windows oplock semantics](https://learn.microsoft.com/en-us/windows/win32/api/winioctl/ni-winioctl-fsctl_request_oplock)

## Complete short-read sessions

A separate run opened one reader at a time and replayed the same 240 requests. The complete-session timer includes open, all requests, per-call timing, output allocation and close. The second default request includes the one-time attempt to establish the temporary mapping. Each table entry is the median across nine fresh sessions after one warm-up session. Code arrays were compared outside the timer. [Individual session totals, first two calls and P95](results/2026-12-07/default-short-reads/isolated-sessions.json)

| Input | Metric | fastbdf default | fastbdf mapped | edfio | pyEDFlib |
| --- | --- | ---: | ---: | ---: | ---: |
| Synthetic BDF | Open + 240 reads + close (ms) | 0.80 | **0.51** | 6.58 | 3.11 |
| Synthetic BDF | Request P95 (µs) | 2.40 | **2.10** | 5.80 | 16.50 |
| Synthetic BDF+C | Open + 240 reads + close (ms) | 0.98 | **0.50** | 6.54 | 3.48 |
| Synthetic BDF+C | Request P95 (µs) | 2.30 | **1.81** | 6.00 | 16.10 |
| Sleep-EDF PSG | Open + 240 reads + close (ms) | 1.15 | **0.82** | 2.98 | 4.52 |
| Sleep-EDF PSG | Request P95 (µs) | 3.50 | **3.10** | 9.91 | 27.11 |

Session setup matters for short-lived readers. Median second-request latency in the default reader was 208.7 µs on Synthetic BDF, 222.1 µs on Synthetic BDF+C, 195.8 µs on Sleep-EDF PSG.

## All Python workloads

Windows 11 Pro x64 build 26200, Ryzen 7 9700X, MSVC 19.51 Release, Python 3.12.16, NumPy 2.5.5, edfio 0.4.18, pyEDFlib 0.1.42. Timed processes ran sequentially under normal scheduling with a warm OS file cache. Primary and repeat runs each rotated engine order, used seed 2026, and verified file hashes, array shapes, dtypes, values and Plus events. The default entry calls `fastbdf.Reader(path)` with the mapping argument omitted. [Primary raw observations](results/2026-12-07/default-short-reads/python-reads.json) · [Independent repeat](results/2026-12-07/default-short-reads/python-repeat.json)

The table shows the primary run. The first three workloads include open and close, and use medians over nine measurements after warm-up. Physical reads retain each channel’s original unit and sample grid and retrieve all Plus events. The 64-code workload uses P95 for an already-open reader. edfio loads digital BDF data on open.

| File | Workload | fastbdf default | fastbdf mapped | edfio | pyEDFlib |
| --- | --- | ---: | ---: | ---: | ---: |
| Synthetic EDF | Open + close (ms) | **0.056** | 0.071 | 0.454 | 0.079 |
| Synthetic EDF | Open + first 10 s (ms) | **0.19** | 0.22 | 0.87 | 2.80 |
| Synthetic EDF | Open + full read (ms) | **1.07** | 1.49 | 2.63 | 31.84 |
| Synthetic EDF | 64 digital samples, P95 (µs) | 3.21 | **2.90** | 20.44 | 35.50 |
| Synthetic EDF+C | Open + close (ms) | 0.306 | **0.126** | 0.610 | 0.474 |
| Synthetic EDF+C | Open + first 10 s (ms) | 0.42 | **0.28** | 1.12 | 3.32 |
| Synthetic EDF+C | Open + full read (ms) | **1.34** | 1.46 | 2.75 | 32.03 |
| Synthetic EDF+C | 64 digital samples, P95 (µs) | 2.50 | **2.20** | 15.71 | 27.43 |
| Synthetic BDF | Open + close (ms) | **0.077** | 0.119 | 5.237 | 0.214 |
| Synthetic BDF | Open + first 10 s (ms) | **0.18** | 0.34 | 5.89 | 3.54 |
| Synthetic BDF | Open + full read (ms) | **1.35** | 1.95 | 6.66 | 39.03 |
| Synthetic BDF | 64 digital samples, P95 (µs) | **2.60** | **2.60** | 6.50 | 27.20 |
| Synthetic BDF+C | Open + close (ms) | 0.277 | **0.158** | 5.039 | 0.766 |
| Synthetic BDF+C | Open + first 10 s (ms) | 0.44 | **0.35** | 6.01 | 4.24 |
| Synthetic BDF+C | Open + full read (ms) | **1.57** | 1.89 | 6.81 | 40.06 |
| Synthetic BDF+C | 64 digital samples, P95 (µs) | 2.50 | **2.20** | 7.30 | 27.41 |
| Sleep-EDF PSG | Open + close (ms) | **0.067** | 0.079 | 0.513 | 0.086 |
| Sleep-EDF PSG | Open + first 10 s (ms) | **0.09** | 0.10 | 0.57 | 0.25 |
| Sleep-EDF PSG | Open + full read (ms) | **32.50** | 42.56 | 60.72 | 875.60 |
| Sleep-EDF PSG | 64 digital samples, P95 (µs) | 4.70 | **4.11** | 11.80 | 49.61 |
| BioSemi BDF | Open + close (ms) | **0.111** | 0.166 | 124.396 | 0.325 |
| BioSemi BDF | Open + first 10 s (ms) | **1.36** | 1.74 | 126.07 | 31.53 |
| BioSemi BDF | Open + full read (ms) | **23.98** | 37.57 | 162.35 | 1,023.61 |
| BioSemi BDF | 64 digital samples, P95 (µs) | **2.90** | 3.00 | 17.72 | 33.02 |

## Native and MNE reruns

For EDFlib 1.27, both libraries read or wrote the same 1,000-record, 16-channel BDF+ workload. Full windows contain 16,384,000 digital samples. The table reports medians across seven interleaved repetitions, using the request-latency counter for the P95 rows. [Individual repetitions](results/2026-12-07/default-short-reads/native.json)

| Workload | fastbdf default | EDFlib 1.27 |
| --- | ---: | ---: |
| Write and finalize (ms) | **28.46** | 61.85 |
| Scan one channel (ms) | **6.07** | 45.31 |
| Scan channels in turn (ms) | **99.38** | 727.43 |
| Full window (ms) | **16.78** | 739.57 |
| 512 random reads (ms) | **0.24** | 4.47 |
| Random request, P95 (µs) | **0.70** | 13.30 |
| Open + first 10 s, P95 (µs) | **1,048.90** | 7,564.40 |

For MNE-Python 1.13.2 the Python drivers returned matching float64 matrices in volts. BioSemi uses all 64 EEG channels here. The native-grid Python comparison above includes all 65 channels including Status. Open + full read is the median of five paired measurements. The logs also include first-window latency, random-window P95, peak working set and the independent C++/MNE Plus-file comparison. [Python/MNE results](results/2026-12-07/default-short-reads/mne-python.txt) · [C++/MNE results](results/2026-12-07/default-short-reads/mne-native.txt)

| Python open + full read (ms) | fastbdf default | MNE-Python |
| --- | ---: | ---: |
| Synthetic BDF | **7.05** | 18.40 |
| BioSemi BDF | **30.29** | 90.95 |

## Reproduce

Check out commit `a07835c`. Use the locked Pixi environment and the same public files as the [baseline report](benchmark-2026-12-07.md#python-waveform-io). Run the first two timing commands as separate processes. Appending `--include-sessions` collects the additional isolated-reader measurements. Its JSON `short_read_sessions` fields are archived separately above.

```powershell
cmake --preset dev
cmake --build --preset dev
pixi run --locked -e mne install-binding
$argsRead = @('--include-mapped', '--repeats', '9', '--windows', '240', '--seed', '2026',
              '--file', 'build/public-fixtures/SC4001E0-PSG-complete.edf',
              '--file', 'build/public-fixtures/sub-001_task-26ByBiosemi_eeg.bdf')
pixi run --locked -e mne python benchmarks/library_reads.py @argsRead --json python-reads.json
pixi run --locked -e mne python benchmarks/library_reads.py @argsRead --json python-repeat.json
pixi run --locked -e mne python benchmarks/library_reads.py @argsRead --include-sessions --json sessions.json
build/dev/benchmarks/Release/fastbdf_bench.exe 1000 '--benchmark_filter=^(fastbdf|EDFlib)/(write|scan_single|scan_all|full_window|random_windows|random_request_p95|first_screen_p95)/' --benchmark_min_warmup_time=0.1 --benchmark_min_time=0.15s --benchmark_repetitions=7 --benchmark_enable_random_interleaving=true --benchmark_display_aggregates_only=true --benchmark_out=native.json --benchmark_out_format=json
pixi run --locked -e mne python benchmarks/python_bench.py --file build/public-fixtures/sub-001_task-26ByBiosemi_eeg.bdf
pixi run --locked -e mne bench-mne
```

Windows and WSL Ubuntu each passed 111 native/EDFlib tests, including concurrent reads, rename, pre-existing writers and truncation. Windows also passed the Python binding, two-way interop and MNE tests. Four BioSig compatibility tests passed on Ubuntu.
