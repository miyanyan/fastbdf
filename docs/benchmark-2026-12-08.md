# Positional and mapped reads · December 8, 2026

The default reader used positional I/O throughout each session. The mapped reader used a read-only mapping from open to close. All six input hashes matched the [December 7 baseline](benchmark-2026-12-07.md#python-waveform-io).

## Python waveform I/O

Windows 11 Pro x64 (build 26300, up from 26200 in the December 7 runs), Ryzen 7 9700X, MSVC 19.51 Release, Python 3.12.16, NumPy 2.5.5, edfio 0.4.18 and pyEDFlib 0.1.42. Two sequential runs used a warm OS file cache and the same seed (2026). Open/close, the first 10 seconds and the full recording include open and close and use nine-run medians. Random reads report P95 over 240 single-channel requests on an open reader. Each request returns 64 digital samples in an independently owned int32 array. Physical reads include Plus events and preserve each channel’s sampling rate and file unit. The driver checks the results outside the timed regions.

edfio uses lazy memory-mapped access for local EDF short reads and loads EDF channels eagerly for the full-read workload. It decodes BDF into memory on open. Its BDF random-read timings therefore measure in-memory slices plus the copy into an owned int32 array. [Benchmark driver](../benchmarks/library_reads.py)

Entries below are from the first run. Against both edfio and pyEDFlib, the default reader led in 22/24 and 21/24 comparisons. With explicit mapping it led in all 24 comparisons in both runs. edfio had lower random-read P95 than the default reader on synthetic BDF and BDF+C in both runs and on Sleep-EDF in the repeat. [Primary observations](results/2026-12-08/python-reads.json) · [Independent repeat](results/2026-12-08/python-repeat.json)

| Recording | Workload | fastbdf (default) | fastbdf (`mapped=True`) | edfio | pyEDFlib |
| --- | --- | ---: | ---: | ---: | ---: |
| Synthetic EDF | Open and close (ms) | **0.080** | 0.089 | 0.631 | 0.102 |
| Synthetic EDF | First 10 s (ms) | **0.17** | 0.24 | 0.86 | 2.83 |
| Synthetic EDF | Full recording (ms) | **1.15** | 1.50 | 2.66 | 30.93 |
| Synthetic EDF | Random 64 samples, P95 (µs) | 11.10 | **2.20** | 13.00 | 15.90 |
| Synthetic EDF+C | Open and close (ms) | 0.279 | **0.116** | 0.559 | 0.490 |
| Synthetic EDF+C | First 10 s (ms) | 0.38 | **0.28** | 1.02 | 3.31 |
| Synthetic EDF+C | Full recording (ms) | **1.37** | 1.50 | 2.80 | 31.68 |
| Synthetic EDF+C | Random 64 samples, P95 (µs) | 11.51 | **2.30** | 15.27 | 16.20 |
| Synthetic BDF | Open and close (ms) | **0.065** | 0.111 | 5.615 | 0.209 |
| Synthetic BDF | First 10 s (ms) | **0.20** | 0.29 | 5.93 | 3.63 |
| Synthetic BDF | Full recording (ms) | **1.48** | 2.04 | 7.21 | 39.41 |
| Synthetic BDF | Random 64 samples, P95 (µs) | 12.31 | **2.51** | 6.70 | 17.10 |
| Synthetic BDF+C | Open and close (ms) | 0.271 | **0.169** | 5.245 | 0.745 |
| Synthetic BDF+C | First 10 s (ms) | 0.41 | **0.34** | 6.24 | 4.14 |
| Synthetic BDF+C | Full recording (ms) | **1.66** | 2.06 | 7.16 | 39.97 |
| Synthetic BDF+C | Random 64 samples, P95 (µs) | 12.30 | **1.90** | 6.90 | 16.60 |
| Sleep-EDF | Open and close (ms) | **0.067** | 0.077 | 0.474 | 0.085 |
| Sleep-EDF | First 10 s (ms) | **0.10** | **0.10** | 0.60 | 0.25 |
| Sleep-EDF | Full recording (ms) | **33.74** | 43.24 | 63.28 | 863.88 |
| Sleep-EDF | Random 64 samples, P95 (µs) | 17.50 | **5.00** | 19.41 | 31.91 |
| BioSemi | Open and close (ms) | **0.129** | 0.166 | 133.061 | 0.307 |
| BioSemi | First 10 s (ms) | **1.43** | 1.84 | 134.14 | 31.76 |
| BioSemi | Full recording (ms) | **25.01** | 37.24 | 175.21 | 1,017.72 |
| BioSemi | Random 64 samples, P95 (µs) | 12.71 | **2.60** | 17.10 | 20.70 |

## Native and MNE

Native timings use the same 1,000-record, 16-channel BDF+ workload and seven interleaved repetitions. The full digital window includes output allocation in both libraries. The P95 rows use the median of the request-latency counters. The other rows use the median of the repetition means. [Native observations](results/2026-12-08/native.json)

| Workload | fastbdf default | EDFlib 1.27 |
| --- | ---: | ---: |
| Write and finalize (ms) | **27.49** | 80.38 |
| Scan one channel (ms) | **6.06** | 45.12 |
| Scan channels in turn (ms) | **99.43** | 722.15 |
| Full window (ms) | **16.36** | 732.94 |
| 512 random reads (ms) | **3.39** | 4.40 |
| Random request P95 (µs) | **10.80** | 13.10 |
| Open + first 10 s P95 (µs) | **969.10** | 7,239.30 |

The Python/MNE comparison uses float64 output in volts and five paired measurements. The BioSemi selection includes the 64 EEG channels. [Python/MNE timings and peak memory](results/2026-12-08/mne-python.txt)

| Open + full read (ms) | fastbdf default | MNE 1.13.2 |
| --- | ---: | ---: |
| Synthetic BDF | **7.31** | 19.87 |
| BioSemi BDF | **30.17** | 91.11 |

The C++/MNE comparison reads 16 channels at 512 Hz for 512 seconds. Each timed read includes a fresh float64 output buffer, opening the reader, decoding, conversion to volts and close. C++ passes a span per channel over a single allocation made with `std::make_unique_for_overwrite`. All samples were checked against MNE and the generated signal. [C++/MNE measurements](results/2026-12-08/mne-native.txt)

| C++ open + full read (ms) | fastbdf default | MNE 1.13.2 |
| --- | ---: | ---: |
| Synthetic EDF+ | **8.56** | 14.27 |
| Synthetic BDF+ | **9.09** | 26.35 |

## Reproduce

Run `pixi run --locked -e mne benchmark-public --suite libraries` to verify both recordings and collect one set of measurements. To reproduce the independent repeat in this report, run the same command again with `--output build/repeat`. The driver opens `Reader(path)` for the default column and `Reader(path, mapped=True)` for the mapped column. [Setup, inputs and output files](../CONTRIBUTING.md#benchmarks)
