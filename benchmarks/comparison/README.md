# EDF and BDF waveform comparison

From the repository root, run the [README comparison](../../README.md#benchmarks) with a C++20 toolchain and Pixi.

```sh
pixi run --locked bench-comparison
```

Pixi selects the environment, installs the current Python binding, prepares vcpkg and builds the Release executable. The manifest supplies Google Benchmark and EDFlib. Set `VCPKG_ROOT` to reuse a bootstrapped checkout. With `CMAKE_PREFIX_PATH` set, the comparison uses the supplied native installation instead. BioSig is optional. Install `libbiosig-dev` on Ubuntu for all seven interfaces. Without its header and library the command reports six interfaces and leaves BioSig out of the charts.

The task writes to `build/comparison/`. It leaves the published files unchanged. Append `--repeats 1 --windows 8` for a quick correctness check.

| Output | Contents |
| --- | --- |
| `benchmark.html` | Interactive, self-contained report with selectable baselines, playback and CSV export |
| `cpp.json` | Google Benchmark repetitions, request counters and build information |
| `python.json` | pyperf suite with worker metadata and timing values |
| `comparison.json` | 10-minute suite with input hashes, versions, measurements in ns, summaries in ms and unsupported cases |
| `curves.json` | Full reads, writes and fastbdf options at 15, 30, 60, 120 and 300 seconds |
| `15s/` through `300s/` | Raw `cpp.json` and `python.json` for each additional duration |
| `table-en.md`, `table-zh.md` | Full results for the [English](../../docs/results/2026-12-13/table-en.md) and [Chinese](../../docs/results/2026-12-13/table-zh.md) reports |
| `benchmark-{edf,bdf}-{read,write}-{light,dark}.png` | One elapsed-time chart per format and operation |
| `benchmark-speed-{read,write}-{light,dark}.png` | fastbdf speed relative to native EDFlib |
| `benchmark-{edf,bdf}-{read,write}-{cpp,python}-{light,dark}.png` | Separate option charts for each language |

## Interactive report

[Open the interactive benchmarks](https://blog.miyan.site/fastbdf/benchmarks/) on GitHub Pages. For offline use, extract the [report archive](https://github.com/miyanyan/fastbdf/archive/refs/heads/benchmark-report.zip) and open `benchmarks/index.html` in a browser. Local runs produce a self-contained `build/comparison/benchmark.html`.

GitHub Pages serves `benchmarks/index.html` from the `benchmark-report` branch. To refresh the live results, publish the verified [archived HTML](../../docs/assets/benchmark.html) at that path. Running the benchmark or updating the README does not publish a report.

Choose [Linux (WSL2)](https://blog.miyan.site/fastbdf/benchmarks/?platform=linux&lang=en) or [Windows 11](https://blog.miyan.site/fastbdf/benchmarks/?platform=windows&lang=en) to see that platform’s measurements. Changing platforms keeps the dataset, workload, duration and options. A BioSig baseline falls back to EDFlib on Windows. The URL preserves the platform and dataset. CSV exports include the selected platform in the filename and in each row. Single-platform local reports omit the switch.

Choose a format, operation and baseline. Hover over the chart or select a duration to inspect the medians. Select a row to toggle its curve, or use **fastbdf + baseline** to zoom in on the comparison. Switching to C++ or Python options changes the baseline to the default configuration. **Export CSV** includes all series and durations for the selected format, operation and comparison, even if some curves are hidden.

[The plotting script](../plot_io.py) computes the same synthetic medians for the PNGs and HTML from `comparison.json` and `curves.json`. When present, `public.json` supplies the two additional tabs. The archived HTML doubles as the template. Edit its markup, style or script directly. The plotter replaces only the JSON inside `script#data` when regenerating the report.

## Public recordings

Run `pixi run --locked -e mne benchmark-public` to verify the [pinned downloads](../../assets/datasets.toml) and generate `build/mne-bench/results/benchmark.html` and `public.json`. The synthetic suite requires no downloads.

| Recording | Original layout | Coverage |
| --- | --- | --- |
| [Sleep-EDF Expanded 1.0.0](https://physionet.org/content/sleep-edfx/1.0.0/) · [results](https://blog.miyan.site/fastbdf/benchmarks/?lang=en&dataset=sleep-edf) | `SC4001E0-PSG.edf` · 22 h 5 min · 7 channels at 1 and 100 Hz | Long recording with mixed rates. Sleep-stage labels are excluded. |
| [OpenNeuro ds005284 v1.0.0](https://doi.org/10.18112/openneuro.ds005284.v1.0.0) · [results](https://blog.miyan.site/fastbdf/benchmarks/?lang=en&dataset=biosemi) | `sub-001_task-26ByBiosemi_eeg.bdf` · 5 min 28 s · 65 channels at 1024 Hz | BioSemi 24-bit samples including the Status channel. |

Each dataset contributes one original file. Full read covers the entire recording. The first 10 seconds and random 64-sample requests are separate workloads, so each dataset has just one full-read duration.

Each bar shows one reader’s elapsed time on the same file. Bars are ordered from fastest to slowest on a linear scale starting at zero. Full read, first 10 seconds and open use median times. Random reads use P95 latency. Select a baseline, hide readers or export all individual observations to CSV. The [Linux results](../../docs/results/2026-12-13/public.json) cover nine reader configurations. The [Windows results](../../docs/results/2026-12-13/windows/public.json) cover eight, with BioSig unavailable. Both runs use the same Ryzen 7 9700X, recordings and request seed. The [earlier Windows runs](../../docs/results/2026-12-13/public-windows.json) remain separate. The write button in the combined report opens the synthetic comparison for the corresponding format. No recording is rewritten.

[Google Benchmark](../bench.cpp) runs EDFlib, fastbdf C++ and BioSig directly. Install `libbiosig-dev` on Ubuntu before configuring to include BioSig. [The Python driver](../library_reads.py) times fastbdf Python, edfio, pyEDFlib and MNE with `perf_counter_ns`. Both fastbdf interfaces also run with memory mapping. Readers return a fresh float64 row for each channel at its original rate and in its original units.

- MNE opens a separate Raw object for each sampling rate, including during the open benchmark. This preserves the 1 Hz and 100 Hz channels in Sleep-EDF. Unit conversion back to the original scale is timed. The separate EEG-only MNE suite uses a different channel selection.
- BioSig explicitly enables the BioSemi Status channel. On Sleep-EDF, its adapter retains one sample per original time step from BioSig’s common sample grid. The timed preview decodes the complete records covering the first 10 seconds.

One warm-up precedes nine timed repetitions per case. Medians for open, preview and full read include close. P95 uses the same 240 seeded single-channel requests for 64 consecutive digital codes on an open reader. Each native request uses `steady_clock`. Outputs are checked outside the timer. Random-read P95 reflects different access paths. BioSig 3.0.2 failed on nonsequential record reads in Sleep-EDF, so both files use the synthetic benchmark’s cached approach. BioSig decodes the entire recording before timing requests. edfio loads BDF on open. MNE returns physical values, so its timed adapter inverts the file calibration and rounds to int32. The driver verifies all 64 digital codes per request exactly.

To refresh the combined report, copy the verified `public.json` to the corresponding results directory before regenerating the overview. Keep the EDF and BDF files in the ignored cache.

## Synthetic timing and validation

[The driver](run.py) generates six files per format (15 s, 30 s, 1 min, 2 min, 5 min and 10 min), with a write matrix and reference outputs for each length. Every point on a curve represents one whole file. It runs two suites sequentially on the same inputs.

- [Google Benchmark](comparison.cpp) calls fastbdf C++ and the [EDFlib and BioSig C APIs](peers.c) in a native executable. Each repetition measures one operation using `UseRealTime()`. After a write, the executable waits outside the timed loop while the driver checks and removes the output.
- [pyperf](python_runner.py) launches one worker per Python library, format and workload. Each `bench_time_func` value covers a single operation using `perf_counter_ns`. The warm-up absorbs imports and first-use costs. Both suites reopen writes with edfio and use the same tolerances.

Each case discards one warm-up and keeps seven wall times. The aggregator excludes Google Benchmark aggregates and checks sample counts. The 10-minute suite also measures open, preview, random access and annotations. The P95 uses all 448 individual requests per format and interface, measured with `steady_clock` in C++ and `perf_counter_ns` in Python. Session times include the per-request clocks and retaining the arrays.

The charts combine the [five shorter recordings](../../docs/results/2026-12-13/curves.json) with the [10-minute suite](../../docs/results/2026-12-13/comparison.json). Each marker represents one measured duration. The vertical axes are linear and start at zero. The legend ranks the 10-minute results with the fastest time first.

- **Elapsed time.** Both axes are linear. Lower is faster. The two figures above the legend compare fastbdf C++ and Python with native EDFlib at 10 minutes.
- **Speedup.** Divide native EDFlib's median by fastbdf's median for the same format, operation and duration. Only these charts use a logarithmic duration axis to separate the shorter recordings. The dotted line marks parity at 1×. At 2×, fastbdf takes half as long.
- **Options.** Median milliseconds on a linear vertical axis. The C++ and Python charts share a scale for each operation within a format.

The December 13 Linux run used fastbdf headers and bindings from `8bd63b4`, a Ryzen 7 9700X and Ubuntu 24.04 under WSL2. Temporary files lived on the Linux filesystem. We used GCC 13.3, Google Benchmark 1.9.5, pyperf 2.11.0, EDFlib 1.27 and Ubuntu libbiosig-dev 2.6.0-1ubuntu1 (runtime 3.0.2).

The [Windows run](../../docs/results/2026-12-13/windows/table-en.md) used Windows 11 build 26300, MSVC 19.51 Release and the default Windows allocator on the same machine. The same Pixi tasks generated both reports. The compiler, filesystem, OS and memory allocation policy differ across platforms. Compare libraries within a platform when interpreting speedups.

### Comparing fastbdf options

The driver records the extra cases in `files.<format>.options` separately from the cross-library workloads. Both languages use the same input files and waveform matrix as the cross-library charts. The float64 and Signals · reject curves reuse those measurements at each duration.

| Variant | What changes |
| --- | --- |
| Mapped input | Open the finished file with `FileAccess::mapped` or `mapped=True`. Include mapping setup and close. |
| Float32 output | Allocate a fresh matrix at half the size (75 MiB at 10 minutes). Check every result within 0.00001 µV. |
| Preallocated float64 | Allocate and touch the matrix before the timer. Both languages still open, fill and close. |
| `write_signals` | Submit 64 contiguous channel arrays together. |
| `write_record` | Submit one contiguous record per second. Both languages prepare the record layout before timing. |
| `reject` or `clamp` | Compare both policies for each writer API. All values are finite. The default rejects non-finite input. Clamping changes how the writer handles invalid data. |

### C++ and Python read paths

An earlier run of the 10-minute BDF showed 15.65 ms in C++ and 14.97 ms in Python. In four follow-up batches of seven reads, alternating which process went first, Python had the lower median in all four. Pre-touching the output reduced both times and preserved the ordering. For EDF writes each interface had the lower median in two batches.

Both interfaces use `Reader::read_physical_into`. For a separate diagnostic, we rebuilt the extension with the same GCC Release settings and verified that the shared object matched the installed binary by SHA-256. The two object files had identical machine code for both double-precision BDF `decode_linear<3>` specializations. GCC emitted different code for the surrounding `read_window_data` function.

We linked the two compiled window paths into one diagnostic executable, renaming the relevant symbols with `objcopy`. We pinned it to logical CPU 4, rotated call order, shared one open reader and one pre-touched 150 MiB output, and checked the decoded data during three warm-ups. Each row below summarizes 30 timed calls. This measures compiled C++ code only. It excludes the Python interpreter, file open and output allocation.

| Object providing `window_into` | Object providing `read_window_data` | Median (ms) | Median user instructions (millions) |
| --- | --- | ---: | ---: |
| comparison | comparison | 9.147 | 139.463 |
| bindings | bindings | 9.203 | 139.461 |
| comparison | bindings | 9.103 | 139.461 |

[Raw timings and hardware counters](../../docs/results/2026-12-13/decoder.csv) were collected with the original benchmark objects before adding the option sweep. The two complete native paths differed by 0.6% in this test, with the order reversed. The larger process-level gap did not carry over. This experiment changes several conditions together, so it cannot attribute the gap to one allocator, cache effect or CPU frequency.

With the shared glibc settings, the 10-minute BDF read took 17.65 ms in C++ and 16.71 ms in Python. Preparing the output before timing saved 5.99 ms and 6.43 ms respectively. C++ took the lead with float32 output (9.34 ms vs 10.09 ms). For BDF writes, Python was faster with the default settings and C++ was faster with `write_record` and `clamp` (21.85 ms vs 22.27 ms).

### Output allocation on Linux

Both Pixi entry points use [the same environment](benchmark_env.py) for benchmark children on Linux. Every library gets `MALLOC_MMAP_THRESHOLD_=134217728` (128 MiB) and `MALLOC_TRIM_THRESHOLD_=536870912` (512 MiB) before process startup. pyperf explicitly forwards and checks both settings. The JSON records them under `allocator_env`. This controls glibc's policy for reusing heap memory across repetitions. It can increase retained memory. Results describe a warm workload with these settings. Windows retains its default allocator, and the changes are confined to the benchmark harness.

Public comparisons launch a fresh process per file and reader configuration. Each process keeps its warm-up and all repetitions together. Python prepares reference samples outside timing and compares every sample in blocks of up to 262,144. This limits temporary arrays during validation. In a Sleep-EDF diagnostic, checking an entire channel at once left the next fastbdf Python read with 49,215 minor faults. Checking in blocks reduced that count to zero in all three timed reads.

Linux reports minor and major page faults for each timed full read under `full_page_faults`. Counters are sampled around the timed region and include all threads in the process. Synthetic runs isolate each native library per duration and each pyperf case in its own worker.

NumPy requested transparent huge pages on this host. The synthetic native harness issues the same `MADV_HUGEPAGE` hint for the output matrix of **every** native reader. This is a benchmark allocation choice. Applications provide their own buffers to fastbdf C++. The hint does not guarantee that the kernel will use large pages. The driver also records unhinted `new[]` controls under `native_full_new_ns` on Linux.

| Median full read (ms) | EDF with hint | EDF plain | BDF with hint | BDF plain |
| --- | ---: | ---: | ---: | ---: |
| fastbdf C++ | 13.87 | 44.36 | 17.65 | 49.01 |
| EDFlib | 98.12 | 139.31 | 124.59 | 164.44 |
| BioSig | 40.22 | 72.33 | 38.48 | 70.91 |

For measurements with preallocated buffers, see the [separate Windows experiment](../../docs/benchmark-2026-12-13.md#native-and-python-reads).

### Regenerate the overview and interactive report

For a dual-platform report, place the Linux `comparison.json`, `curves.json` and `public.json` in the results directory. Put their Windows counterparts under `windows/` in that directory. The plotter checks that the workloads and recording hashes match, then embeds both runs in the standalone HTML. A results directory without `windows/` produces a single-platform report.

The README highlights the full Sleep-EDF read on Linux (WSL2). The chart uses the median of nine warm-cache reads per default reader and excludes the two additional mapped configurations. The caption reports the corresponding Windows timings. The archived figures also include synthetic BDF read curves in [light](../../docs/assets/benchmark-bdf-read-light.png) and [dark](../../docs/assets/benchmark-bdf-read-dark.png) themes and the Windows preview. Omit `--overview-only` to render the other comparisons locally. The loop prints the full data tables for both languages.

```sh
results=docs/results/2026-12-13
pixi run --locked -e mne python benchmarks/plot_io.py "$results" docs/assets --overview-only
for lang in en zh; do
    pixi run --locked -e mne python benchmarks/comparison/table.py "$results/comparison.json" --language "$lang"
done
```

The [December 9 comparison](../../docs/results/2026-12-09/quantization/comparison.json) used six implementations and smaller inputs. Its results are archived separately.

### Compare fastbdf builds

The [paired observations](../../docs/results/2026-12-09/quantization/write-pairs.json) compare `5ffbd97` (batched writes) with `f38c255` (optimized quantization). Linux used GCC 13.3 and Windows x64 used xclang 23.1.5 targeting MSVC. On each platform, install the respective source revisions and the comparison dependencies in two separate Python environments. Run the existing write workload in alternating order, discarding one warm-up per format and build:

```sh
python benchmarks/comparison/paired_writes.py --before-python /path/to/before/python --after-python /path/to/after/python --json paired.json
```

The paired test retains its original 16-channel, 256 Hz, 120-second input. Each worker writes and closes a fresh recording, then reopens and checks it outside the timer. The [native C++ timings](../../docs/results/2026-12-09/quantization/native-write.json) use the existing `fastbdf_writer_bench edf-physical` and `bdf-physical` cases, built with GCC 13.3 at `-O3`. Each case writes 1,024 records through `write_record`.

The [archived plotting script](plot.py) renders the older read and paired-write figures. For the separate Python scaling experiment and the option sweep, see [recording length and memory](../../docs/benchmark-2026-12-13.md#recording-length-and-memory).

## Workloads

Each input contains 64 EEG channels at 512 Hz with one-second records. For each duration the driver generates a float64 matrix from seed 2026. edfio encodes each input once before timing. Every implementation reads identical bytes for a given format. Runs use warm filesystem caches.

| Workload | Timed work | Output check outside the timer |
| --- | --- | --- |
| Open | Open the file with each library's normal waveform reader and close it. | The same input is decoded in the read workloads. |
| First 10 s / full | Open, return one owned channel-major float64 matrix in µV, then close. | Compare every sample against the decoded fixture, absolute tolerance 1e-10 µV. |
| Random digital P95 | On an open reader, request 64 consecutive digital codes from a seeded random channel and offset. Pool 64 request timings per repetition. | Compare every returned int32 code exactly. |
| Random session | Open, run those same 64 requests, retain the returned arrays, then close. Includes setup and the first request. | Same sample check as the per-request metric. |
| Plus annotations | Open the EDF+C or BDF+C variant, materialize its 600 event labels, onsets and durations, then close. | Compare every event tuple. The fixture cycles through 120 distinct labels to stay within BioSig's 256-label limit. |
| Write | Starting with a float64 matrix in µV, declare channels and calibration, encode all waveforms, and finalize the file. Each repetition writes to a fresh path. | Reopen the file and check its format, sample counts, labels, units, sampling rates and every physical sample within one quantization step (plus 1% numerical tolerance). |

The waveform fixtures use classic EDF and BDF. The event fixtures contain the same signals with one timed annotation per second. The write comparison allows either classic or continuous Plus output of the requested bit depth and measures waveform encoding only. EDFlib writes Plus files. The write checks cover waveforms and channel metadata. They do not certify full Plus compliance. In a separate check, BioSig 3.0.2 emitted an EDF+C header with a mixed-case start month and no annotation signal. edfio read the waveforms but fastbdf rejected that header. MNE 1.13.2 uses edfio for EDF and BDF export. The timer includes any layout or unit conversion and closes the file without requesting a disk flush to stable storage.

MNE's public waveform reader exposes calibrated data, so its digital-code cells are unavailable. BioSig's digital adapter decodes the entire file into its per-reader buffer at the first request, then copies the requested codes. edfio loads BDF sample data when opening. Read the session median alongside the per-request P95 to see those setup costs. [MNE Raw API](https://mne.tools/1.13/generated/mne.io.Raw.html)
