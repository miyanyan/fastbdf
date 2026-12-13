# Waveform I/O · December 13, 2026

The [README comparison](../benchmarks/comparison/README.md) measures seven interfaces on Linux with recordings from [15 seconds to 5 minutes](results/2026-12-13/curves.json) and a [10-minute suite](results/2026-12-13/comparison.json). The Windows experiments below examine buffer reuse, recording length and individual options. These timings are separate from the Linux results.

We measured three questions on one machine. How much time does the Python binding add to the native read path? Does previewing ten seconds get slower as the recording grows? Which reader and writer options help?

All inputs are synthetic, with **64 channels at 512 Hz**, one-second records and physical values in µV. The Windows 11 machine (build 26300) used a Ryzen 7 9700X, MSVC 19.51, fastbdf core and bindings at `8bd63b4`, Python 3.12.16 and NumPy 2.5.5. The local build still reports package version 0.0.1. Each timing series discards one warm-up, rotates implementation order and reports the median. Files were in the OS cache. These results describe this machine and these API calls.

## Native and Python reads

[Raw observations](results/2026-12-13/native.json) · [C++ driver](../benchmarks/native_io.cpp) · [Python driver](../benchmarks/native_io.py)

| Format | Workload | fastbdf C++ | fastbdf Python | EDFlib 1.27 |
| --- | --- | ---: | ---: | ---: |
| EDF | First 10 s | 0.329 ms | 0.299 ms | 17.998 ms |
| EDF | Full hour | 58.05 ms | 58.32 ms | 6,006.08 ms |
| EDF | 1,024 short reads | 7.21 ms | 7.72 ms | 9.19 ms |
| BDF | First 10 s | 0.285 ms | 0.259 ms | 18.000 ms |
| BDF | Full hour | 75.19 ms | 78.03 ms | 6,922.85 ms |
| BDF | 1,024 short reads | 6.40 ms | 6.84 ms | 8.64 ms |

The full hour contains 117,964,800 samples. The preview and full read include opening the file and closing it. Each implementation fills a preallocated, pre-touched float64 matrix of the same shape. C++ uses a row-major `MatrixView`, Python uses `read_physical_window_into` and EDFlib reads each channel with `edfread_physical_samples`. The archived run passed preallocated buffers to a shared library. The reproduction commands now use a standalone executable with its own buffers. In both cases timing starts and ends inside C++, excluding process launch, buffer preparation and validation.

Short reads start with an open reader. Request *i* reads 64 consecutive samples on channel *i* modulo 64, starting at sample *i* × 512. The timer covers the entire loop including seeks, Python iteration and creating NumPy row views. We took 15 timings for each preview and short batch, five for each full read. Each result was checked against the generated waveform with absolute tolerance 1e-10 µV.

The C++ and Python medians were close for full reads. Python had the lower median for the first ten seconds in this run. These end-to-end timings do not isolate the cost of a single binding call.

## Writing and closing

[Raw observations](results/2026-12-13/write.json)

| 600 records, float64 | EDF+ | BDF+ |
| --- | ---: | ---: |
| fastbdf C++ | 22.78 ms | 25.96 ms |
| fastbdf Python | 23.47 ms | 26.24 ms |
| EDFlib 1.27 | 69.44 ms | 98.97 ms |

Each writer receives the same 19,660,800 finite samples (NumPy seed 2026), scaled to a ±100 µV physical range. All writers encode continuous Plus files without user events. The timer includes configuring channels, creating a fresh file, encoding one second per call and finalizing the file. fastbdf uses `write_record` and EDFlib uses `edf_blockwrite_physical_samples`. Closing does not request a durable disk flush. Outside the timer, fastbdf reopens each file and checks labels, units, rates and every waveform within 1.01 quantization steps. We measured five writes per implementation and format.

## Python options

[Reader observations](results/2026-12-13/options.json) · [Writer observations](results/2026-12-13/write.json)

| Operation | Change | EDF | BDF |
| --- | --- | ---: | ---: |
| First 10 s | New float64 matrix | 0.537 ms | 0.556 ms |
| First 10 s | `mapped=True` | 0.671 ms | 0.750 ms |
| First 10 s | `dtype=np.float32` | 0.465 ms | 0.531 ms |
| First 10 s | Reuse float64 matrix | 0.369 ms | 0.452 ms |
| 1,024 short reads | Default positional I/O | 6.62 ms | 6.71 ms |
| 1,024 short reads | `mapped=True` | 1.17 ms | 1.25 ms |
| Write Plus | `write_record`, reject non-finite values | 22.78 ms | 26.24 ms |
| Write Plus | `write_record`, clamp non-finite values | 20.35 ms | 22.99 ms |
| Write Plus | `write_signals`, reject non-finite values | 25.59 ms | 29.25 ms |

The option sweep used the same one-hour inputs, with 20 repetitions per read setting. Each preview changes one option from the new float64 matrix baseline. The float32 check allows 0.00002 µV absolute error. The two short-read runs reuse the open reader and output storage, excluding mapping setup. Use mapping only on a finished file that stays unchanged until close.

The write policy test uses finite input only. Choose the policy for the data semantics. With `NonFinitePolicy.clamp`, NaN and negative infinity map to the physical minimum and positive infinity to the maximum. The default rejects all three. The batched call starts from contiguous per-channel arrays, while record writes start from contiguous records. Input layout conversion is outside the timer. Batching did not improve throughput on this fixture.

## Recording length and memory

[Raw observations and SHA-256 hashes](results/2026-12-13/scaling.json) · [Scaling driver](../benchmarks/scaling.py)

![First ten seconds across 64 channels versus recording duration. Both axes are logarithmic.](assets/benchmark-preview.png)

For these Python timings, each library opens the file, allocates its output, returns every requested float64 sample and closes the file. fastbdf, pyEDFlib and edfio return one array per channel. MNE returns a matrix in µV. We verified every value outside the timer. The one-hour file hashes match the native runs. Output allocation and layout differ from the preallocated native comparison.

| Workload | fastbdf | edfio 0.4.18 | pyEDFlib 0.1.42 | MNE 1.13.2 |
| --- | ---: | ---: | ---: | ---: |
| EDF · full hour (ms) | 101.71 | 283.15 | 5,924.95 | 301.10 |
| BDF · full hour (ms) | 115.29 | 938.00 | 6,844.62 | 497.37 |
| EDF · first 10 s of 8 h (ms) | 0.50 | 2.04 | 16.44 | 3.50 |
| BDF · first 10 s of 8 h (ms) | 0.74 | 5,959.00 | 19.37 | 4.47 |
| EDF · 8 h preview peak (MiB) | 43.3 | 43.3 | 42.6 | 69.4 |
| BDF · 8 h preview peak (MiB) | 43.7 | 24,340.0 | 42.7 | 71.6 |

Each peak is the whole process high-water mark from one preview in a fresh process, including Python and imports, measured before validation. The output alone is 2.5 MiB. edfio supports lazy EDF reads and eagerly loads BDF data on open. That distinction dominates the 8-hour BDF result. Full reads stop at one hour to bound memory use.

## Reproduce

Use the [development setup](../CONTRIBUTING.md) with Pixi and vcpkg. From the repository root on Windows with Visual Studio, run the following commands. On a single-configuration generator, use the executable under `build/mne-bench/benchmarks` with the platform's extension.

```powershell
pixi run --locked -e mne install-binding
pixi run --locked -e mne configure-mne-bench
pixi run --locked -e mne cmake --build build/mne-bench --config Release --target native_io
$exe = "build/mne-bench/benchmarks/Release/native_io.exe"
pixi run --locked -e mne python benchmarks/native_io.py $exe --mode read --json build/native.json
pixi run --locked -e mne python benchmarks/native_io.py $exe --mode write --json build/write.json
pixi run --locked -e mne python benchmarks/native_io.py $exe --mode options --json build/options.json
```

The optional 480-minute BDF case used **about 24 GiB of RAM** in edfio. Allow extra memory for the OS and other applications. Omit `480` on smaller machines. Temporary files need up to 2.7 GiB of space.

```powershell
pixi run --locked -e mne python benchmarks/scaling.py --minutes 1 10 60 480 --json build/scaling.json
```

To regenerate the published plots from the archived Linux and Windows measurements, run `pixi run --locked -e mne python benchmarks/plot_io.py docs/results/2026-12-13 docs/assets --overview-only`.
