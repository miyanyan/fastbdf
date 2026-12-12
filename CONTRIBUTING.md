# Contributing to fastbdf

## Reporting a problem

Use the [issue forms](https://github.com/miyanyan/fastbdf/issues/new/choose)
to describe a bug or feature request. A short script that creates a synthetic
recording makes a file-format issue easier to reproduce. EDF and BDF headers,
annotations, filenames and error logs can contain identifying information.
Keep private recordings out of public issues, tests and benchmark artifacts.

## Development

Run these commands from the repository root. Choose the suite that exercises your change.

## C++ and EDFlib

Use a C++20 compiler and standard library with chrono formatting support. Install Pixi and a native C++ toolchain. Run `init` once to prepare the vcpkg revision pinned in `vcpkg.json`, or set `VCPKG_ROOT` to use an existing checkout. The `dev` preset installs GoogleTest, EDFlib and Google Benchmark from the project's vcpkg manifest.

```sh
pixi run --locked init
pixi run --locked test
```

Add new headers to the `HEADERS` file set in `CMakeLists.txt` so CMake installs them.

For a shorter edit-and-test cycle after the first build, rebuild and filter CTest by test name. This example exercises the writer's annotation channel positions.

```sh
pixi run --locked cmake --build --preset dev --target fastbdf_tests
pixi run --locked ctest --preset dev -R AnnotationPositions
```

To compare a local EDF or BDF recording sample by sample with EDFlib, set `FASTBDF_INTEROP_FILE` to its absolute path and run `ctest --preset dev -R InteropExternal`.

On Windows, the xclang environment builds both targets. Choose the target
with CMake. To run the Windows Release tests:

```sh
pixi run --locked -e xclang init
pixi run --locked -e xclang cmake --preset xclang
pixi run --locked -e xclang cmake --build --preset xclang
pixi run --locked -e xclang ctest --preset xclang
```

To cross-compile the core tests for x86-64 Linux using xclang's bundled sysroot:

```sh
pixi run --locked -e xclang cmake --preset xclang-linux
pixi run --locked -e xclang cmake --build --preset xclang-linux
```

Copy `build/xclang-linux/tests/fastbdf_tests` to an x86-64 glibc Linux
machine and run `chmod +x fastbdf_tests && ./fastbdf_tests`.
GoogleTest and the C++ runtime are linked into this executable.
The native presets also build the EDFlib comparisons and benchmarks.

### Sanitizers on Linux

Use a C++20 compiler with AddressSanitizer and UndefinedBehaviorSanitizer,
Ninja and GoogleTest. On Ubuntu 24.04 the extra packages are `ninja-build`
and `libgtest-dev`. The preset builds the core tests in `build/sanitizers`
without EDFlib or the Python environment. It disables SIMD to exercise the
scalar codec. The regular and coverage builds keep SIMD enabled by default.

```sh
cmake --preset sanitizers
cmake --build --preset sanitizers --parallel 2
ctest --preset sanitizers
```

Sanitizer findings fail the test and CTest prints its output. To repeat a
single case, append `-R` and a test name to the CTest command.

### Linux core test coverage

Use GCC with Ninja, GoogleTest and gcovr 7 or later. Start with a fresh
`build/coverage` directory so earlier runs cannot contribute counters.
The coverage preset uses atomic updates for concurrent reads.

```sh
cmake --preset coverage
cmake --build --preset coverage --parallel 2
ctest --preset coverage
mkdir -p build/coverage/report
gcovr build/coverage --filter 'include/fastbdf/' \
  --html-details build/coverage/report/index.html \
  --json-summary build/coverage/report/summary.json --print-summary
```

Open `build/coverage/report/index.html` for per-line results. The
`fastbdf-coverage` CI artifact includes the HTML, JSON and a text summary.
The report measures library headers exercised by the native Linux core
tests. Windows-specific code and the Python extension are outside its scope.

## Python and NumPy

The locked `mne` environment includes NumPy, edfio, pyEDFlib and MNE. The binding task builds and installs fastbdf from the current checkout before running the Python tests.

```sh
pixi run --locked -e mne test-binding
pixi run --locked -e mne test-mne
```

### Distribution builds

The **Python distributions** workflow builds and tests wheels on Windows x64,
Linux x86-64 and AArch64 (manylinux_2_28), and macOS Intel and Apple Silicon
(macOS 13+). Each platform produces CPython 3.10 and 3.11 wheels and a
`cp312-abi3` wheel for standard CPython 3.12 and later.

Wheel builds use xclang. On Windows its `x86_64-pc-windows-msvc` target
links Microsoft's STL statically and uses the system UCRT. Linux and macOS
link xclang's libc++ into the extension. The wheel test checks the runtime
imports and writes and reads a BDF+ recording with Status samples and an event.
Download the wheels and source archive from the `fastbdf-distributions`
artifact after the workflow passes its strict Twine check.

### Publishing to PyPI

Before the first release, register a GitHub pending publisher in the
[PyPI account publishing settings](https://pypi.org/manage/account/publishing/).
Use project `fastbdf`, owner `miyanyan`, repository `fastbdf`, workflow
`wheels.yml` and environment `pypi`. The publish job requests a short-lived
credential through GitHub OIDC.

To release, add a `## <project.version>` section to [CHANGELOG.md](CHANGELOG.md)
with the user-facing changes in English. Push a tag named `v<project.version>` on the release commit
(for example, `v0.0.1` for version `0.0.1` in `pyproject.toml`).
CI checks the tag before starting the wheel builds. Once all builds, tests
and the Twine check pass, the publish job uploads the checked artifact to PyPI.
The next job publishes the matching changelog section as the GitHub Release notes.
PRs and manual workflow runs produce downloadable artifacts only.

## Benchmarks

The [six-library waveform benchmark](benchmarks/comparison/README.md) generates the English and Chinese README tables. With the EDFlib and BioSig development libraries installed, `pixi run --locked -e mne bench-comparison` builds the adapters, benchmarks the checkout and checks each supported result. The benchmark guide also shows how to reproduce the published wheel measurements.

The larger-file and native C++ suites can also be run from the repository root with the C++ prerequisites above. Pixi builds the Python binding and Release executables. CTest runs one benchmark process at a time.

```sh
pixi run --locked -e mne benchmark
```

The Python library comparison uses four generated EDF/BDF files by default (16 file/workload pairs). To reproduce all 24 pairs in the larger-file report, place the two public files below in one directory and set `FASTBDF_BENCHMARK_DATA` to its absolute path before running the same command.

| Filename in that directory | Input |
| --- | --- |
| `SC4001E0-PSG-complete.edf` | [Sleep-EDF PSG](https://physionet.org/files/sleep-edfx/1.0.0/sleep-cassette/SC4001E0-PSG.edf) |
| `sub-001_task-26ByBiosemi_eeg.bdf` | [BioSemi EEG](https://s3.amazonaws.com/openneuro.org/ds005284/sub-001/eeg/sub-001_task-26ByBiosemi_eeg.bdf) |

For files in `build/public-fixtures/`, use `$env:FASTBDF_BENCHMARK_DATA = (Resolve-Path build/public-fixtures).Path` in PowerShell or `export FASTBDF_BENCHMARK_DATA="$PWD/build/public-fixtures"` in a POSIX shell.

| CTest name | What it measures |
| --- | --- |
| `python_libraries_reads`, `python_libraries_repeat` | Two independent runs against edfio and pyEDFlib. Each uses nine repetitions for open and waveform reads and 240 individual requests for random-read P95. |
| `native_edflib` | Google Benchmark compares C++ and EDFlib over seven interleaved repetitions. |
| `python_mne` | Python fastbdf and MNE read EEG in volts. Reports window latency, full-read time and peak process memory. |
| `mne_bench` | C++ fastbdf and MNE read the same generated EDF+ and BDF+ files and verify every sample in volts. |

To run one comparison, append a CTest filter, for example `pixi run --locked -e mne benchmark -R '^native_edflib$'`. Each run writes a combined log to `build/mne-bench/results/benchmark.log`. The two Python library runs and Google Benchmark also save their raw JSON in that directory. Running a comparison again replaces its local output. Published measurements from these suites are linked in the [benchmark report](docs/benchmark-2026-12-08.md).

For profiling a particular implementation change, the [reader workloads](docs/reader-performance.md) cover scrolling and concurrent reads, and the [writer workloads](docs/writer-performance.md) cover batching and finalization.

## Pull requests

Run the pinned formatting and file checks with `pre-commit run --all-files`. The [project style notes](AGENTS.md) describe the include order. In your PR, describe the behavior you changed and the tests you ran. For performance changes, include the workload, input and measurement conditions so others can repeat the comparison.
