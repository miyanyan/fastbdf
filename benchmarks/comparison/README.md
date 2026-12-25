# EDF and BDF benchmarks

[Explore the charts](https://blog.miyan.site/fastbdf/benchmarks/) · [Linux results](../../docs/results/linux/) · [Windows results](../../docs/results/windows/) · [Offline report](../../docs/assets/benchmark.html)

Run these commands from the repository root with Pixi and a C++20 toolchain. The first suite is self-contained. The second verifies the [pinned recordings](../../assets/datasets.toml) and downloads any missing files.

```sh
pixi run --locked bench-comparison
pixi run --locked -e mne benchmark-public --suite libraries
```

Pixi builds the Release executables and installs the Python binding from the checkout. Set `VCPKG_ROOT` to reuse an existing installation. Install `libbiosig-dev` on Ubuntu before configuring to include BioSig. Without it, the report omits BioSig. For a quick synthetic smoke test append `--repeats 1 --windows 8` to the first command.

## What the timer includes

| Workload | Timed work |
| --- | --- |
| Open + close | Open a file, parse its header and close it immediately. No waveform request is made. Eager loading counts here, including edfio’s BDF sample loading. |
| First 10 s / full read | Open, decode samples in their original units, and close. Mapping setup and teardown count for mapped readers. |
| Write | Create a recording, declare channels and calibration, encode all samples, finalize the header and close. No forced disk flush. |
| Random 64 | Read 64 digital codes from a seeded channel and offset on an open reader. Report P95 latency. |
| Random session | Open, process the full set of random requests and close. Includes the first request and any lazy loading. |
| Plus annotations | Open, materialize event labels, onsets and durations, then close. |

Each case prepares and touches its caller-provided sample buffers before the warm-up, then reuses them for every measurement. fastbdf, EDFlib, BioSig and pyEDFlib can write directly into those buffers. MNE and edfio allocate waveform arrays internally. Library allocations, required copies and unit conversions count toward elapsed time. The benchmark uses the system allocator and a warm filesystem cache.

The charts show median wall time after one warm-up. Whiskers span the 25th to 75th percentiles of individual timings, using linear interpolation. They describe run-to-run spread. Speedup is the selected baseline’s median divided by the measured median. Neither the speedup view nor the random-request P95 shows quartile bars.

## Synthetic files

[Google Benchmark](comparison.cpp) calls fastbdf C++, EDFlib and BioSig directly. Each repetition times one operation. [pyperf](python_runner.py) runs one worker per Python library, format and workload, with one operation per value. The [driver](run.py) merges the observations after checking counts and units. It reopens every output with edfio and validates format, labels, sample counts, units, rates and waveform values outside timing. Each sample must fall within 1.01 quantization steps of the input.

The driver saves each synthetic float64 input in two layouts, one contiguous row per channel and one contiguous block per one-second record. The native executable and Python workers map the same files with copy-on-write protection and scan the samples before timing. Both fastbdf drivers build their channel or record views once and reuse them. This excludes sample allocation, record packing and view construction. The timer still includes the Python binding's argument conversion, writer initialization, encoding, output I/O and close. The extra record layout uses 150 MiB of temporary disk space for the longest input.

Each format has six files of 15, 30, 60, 120, 300 and 600 seconds. Every file contains 64 EEG channels at 512 Hz with one-second records and a deterministic float64 input (seed 2026). Each point represents seven complete operations on one file. The 10-minute suite also includes open, preview, 64 random requests per repetition and 600 Plus annotations. Each format contributes 448 requests per supported interface. BioSig decodes the file on its first digital request. MNE has no direct digital-code reader and is omitted from the synthetic random workloads.

| fastbdf option | Comparison |
| --- | --- |
| Default, mapped, float32 | Read into float64 using positional or mapped I/O, or into float32 using positional I/O. The tolerance is 1e-10 µV for float64 and 1e-5 µV for float32. |
| Signals, record | Submit whole contiguous channels with `write_signals` or contiguous one-second records with `write_record`. Both layouts are ready before timing. |
| Reject, clamp | Apply each non-finite policy to the same finite inputs for both writer APIs. |

The Linux 600-second BDF result for C++ `write_signals` with `clamp` was unusually slow. The full run recorded a 41.63 ms median. Three follow-up batches of seven writes with the same input gave a pooled median of 24.79 ms for C++ and 24.08 ms for Python. The charts retain the original run. The default `reject` policy was measured separately.

MNE exports through edfio. The waveform checks accept classic or continuous Plus files of the requested bit depth. They do not certify Plus conformance. The separate [interoperability tests](../../docs/library-comparison.md) check metadata, annotations and cross-library reading.

## Public recordings

| File | Recording |
| --- | --- |
| [Sleep-EDF Expanded 1.0.0](https://physionet.org/content/sleep-edfx/1.0.0/) · `SC4001E0-PSG.edf` | 22 h 5 min, 7 channels at 1 and 100 Hz. The hypnogram is excluded. |
| [OpenNeuro ds005284 v1.0.0](https://doi.org/10.18112/openneuro.ds005284.v1.0.0) · `sub-001_task-26ByBiosemi_eeg.bdf` | 5 min 28 s, 65 channels at 1024 Hz including BioSemi Status. |

The [native driver](../bench.cpp) uses Google Benchmark and the [Python driver](../library_reads.py) uses `perf_counter_ns`. Each file and reader configuration runs in a separate process. Open, preview and full-read bars use nine measurements after one warm-up. Random access uses the same 240 requests per file. All samples are checked outside timing. The original files are read only. The write link opens synthetic results for the matching format.

- For `full`, fastbdf C++ and Python each read all channels in one call. Python supplies a preallocated matrix for equal lengths and a list of row views for mixed lengths. The 10-second Python preview still uses one window per group of equal lengths.
- MNE opens one Raw object per rate, converts physical units back to the original scale and recovers digital codes from file calibration for random reads.
- BioSig enables the Status channel explicitly. It reads whole records on a common grid and extracts native sample positions. Its random reads use a fully decoded cache because BioSig 3.0.2 failed on nonsequential Sleep-EDF reads.
- pyEDFlib fills preallocated arrays with `readsignal` and `read_digital_signal`.

### Reusing Python buffers at different sample rates

Run `pixi run --locked -e mne benchmark-public --suite libraries` to measure both Python approaches on Sleep-EDF. In `build/mne-bench/results/public.json`, compare `files.sleep-edf.summary_ms.full` with `full_grouped` for the same reader (`fastbdf` or `fastbdf-mapped`). Individual timings are in `observations_ms`. The grouped control calls the window API once per distinct sample count. Both variants reuse the same arrays. The driver reverses their order each round, fills the arrays with NaNs before each read and checks every channel afterwards. Only open, read and close are timed. BioSemi has one sample count, so it has no grouped control. The CSV uses the selected full-read baseline for both approaches.

The [archived public results](../../docs/results/) used grouped reads for Python. The README's separate version comparison used the same preallocated `float64` layout on both versions. With v0.0.2, the driver calls `read_physical_window_into` once per matrix. With [9135235](https://github.com/miyanyan/fastbdf/commit/913523555c278c8baa93e2ab2fb673080d2d3a28), it passes all seven row views to one `reader.read_physical(out=rows)` call. This preserves each channel's sample rate.

We used `physical_buffers` from the [Python driver](../library_reads.py) and timed open, full read and close with the default positional reader and a warm file cache. On a Ryzen 7 9700X we reversed the run order between batches. Each of four batches included one warm-up and nine timed reads per configuration. We verified that all three configurations returned identical samples.

| Median of 36 reads | v0.0.2, grouped | 9135235, grouped | 9135235, one call |
| --- | ---: | ---: | ---: |
| Windows 11 | 35.12 ms | 35.46 ms | 18.00 ms |
| Linux (WSL2) | 12.84 ms | 12.94 ms | 11.94 ms |

## Regenerate the charts

The latest results were collected on December 15–16, 2026 on one Ryzen 7 9700X under Windows 11 and Ubuntu 24.04 (WSL2). Each platform uses its own filesystem. Compare times within a platform. The reports include versions, recording hashes and individual observations.

For each platform, replace the files in `docs/results/linux/` or `docs/results/windows/` with the matching run.

- `build/comparison/` supplies `comparison.json`, `curves.json`, `table-en.md` and `table-zh.md`. The local directory also contains raw Google Benchmark and pyperf output.
- `build/mne-bench/results/` supplies `public.json`. Keep recordings in the ignored cache.

```sh
pixi run --locked -e mne python benchmarks/plot_io.py docs/results docs/assets --overview-only
```

The plotter checks matching workloads and hashes across platforms. For the README, it compares the two default fastbdf interfaces against the quickest third-party reader for each full recording and platform. It selects the largest ratio of the peer median to the quicker fastbdf median. The figure shows every default reader. The interactive report also includes both mapped configurations.

The writer figure uses the longest synthetic recording on Linux when both platforms are available. It shows every default writer, ordered by BDF time. Both formats share a linear scale. Each ratio divides that writer’s median by the fastbdf C++ median for the same format.

The [standalone HTML](../../docs/assets/benchmark.html) doubles as the template. The plotter replaces only the embedded data. Local runs produce their own HTML without updating GitHub Pages. To publish, copy that HTML to `benchmarks/index.html` on the `benchmark-report` branch.
