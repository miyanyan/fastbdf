# Contributing to fastbdf

## Reporting a problem

Use the [issue forms](https://github.com/miyanyan/fastbdf/issues/new/choose)
to describe a bug or feature request. A short script that creates a synthetic
recording makes a file-format issue easier to reproduce. EDF and BDF headers,
annotations, filenames and error logs can contain identifying information.
Keep private recordings out of public issues, tests and benchmark artifacts.

## Development

Run the following commands from the repository root with Pixi. They use the
locked `checks` environment, separate from the C++ and MNE environments.

```sh
pixi run --locked lint
pixi run --locked typecheck
```

`lint` runs the project's pre-commit hooks and may reformat files.
`typecheck` runs strict mypy on the development helper used by `init`.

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

### Linux core tests

On x86-64 Linux, install GCC with C++20 support, gcov and the sanitizer
runtimes. Pixi supplies CMake, Ninja, GoogleTest and gcovr. These tasks run
the core tests without EDFlib or the Python extension.

```sh
pixi run --locked sanitizers
pixi run --locked coverage
```

The sanitizer preset disables SIMD to exercise the scalar codec under ASan
and UBSan. The coverage preset keeps SIMD enabled and uses atomic counters
for concurrent reads. The report counts each source line once across
template instantiations. After reporting, gcovr removes the counter files
so the next run starts fresh.

Open `build/coverage/report/index.html` for per-line results. CI also uploads
the report, `summary.json` and `lines.txt` in the `fastbdf-coverage` artifact.
Coverage measures library headers exercised by the Linux core tests.

## Python and NumPy

The locked `mne` environment includes NumPy, edfio, pyEDFlib and MNE. The binding task builds and installs fastbdf from the current checkout before running the Python tests.

```sh
pixi run --locked -e mne test-binding
pixi run --locked -e mne test-mne
```

### Python type hints

The build runs nanobind's stub generator against the compiled extension and
installs `fastbdf-stubs/__init__.pyi` alongside it. Use the binding types or
`nb::sig` for simple signatures. For dynamic constructors and dtype-dependent
overloads, use [stubgen.patterns](python/stubgen.patterns). Anchor patterns
with `^` and `$` to match only the intended member.

To check the generated stub and sample calls, run these commands from
the repository root in a fresh Python environment.

```sh
python -m pip install . mypy==2.4.1
python -m mypy --strict -p fastbdf
python -m mypy --strict tests/typing_api.py
```

The second mypy run uses the installed package. Its negative cases rely on
strict mode reporting unused ignores when an invalid call becomes accepted.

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

The PyPI description comes from [python/README.md](python/README.md).
The source archive includes the build inputs and tests listed
under `[tool.scikit-build.sdist]` in `pyproject.toml`. Update that list when
adding files needed for a source build. CI installs the archive in a fresh
virtual environment and checks the installed types before publishing.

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

The Python library comparison uses four generated EDF/BDF files by default (16 file/workload pairs), even when public recordings are cached. To reproduce all 24 pairs in the larger-file report, run the following command from the repository root.

```sh
pixi run --locked -e mne benchmark-public
```

This task downloads about 109 MiB on first use and verifies the [pinned SHA-256 hashes](assets/datasets.toml) on every run. The library comparison adds the Sleep-EDF PSG and BioSemi EEG recordings. The Python MNE comparison adds the BioSemi recording. The Sleep-EDF hypnogram is available for annotation checks and is excluded from timings.

To fetch data without running benchmarks, use `pixi run --locked download-data` for all datasets or append one or more names, e.g. `pixi run --locked download-data sleep-edf`. Files live under `.cache/datasets/sleep-edf/` and `.cache/datasets/biosemi/`. The downloader reuses verified files and replaces missing or corrupt files only after a successful checksum check.

The [Public dataset benchmarks workflow](.github/workflows/benchmark-public.yml) runs on pushes to `main` and can also be started manually in GitHub Actions. It caches `.cache/datasets/` by the hash of `assets/datasets.toml` and runs the same `benchmark-public` task even on a cache hit. Download the log and JSON reports from the `public-benchmark-results` artifact. Pull requests keep the synthetic benchmark smoke test.

For existing local copies, set `FASTBDF_BENCHMARK_DATA` to the absolute path of the directory containing the following files and run `pixi run --locked -e mne benchmark`. This skips the download task.

| Filename in that directory | Input |
| --- | --- |
| `SC4001E0-PSG-complete.edf` | [Sleep-EDF PSG](https://physionet.org/files/sleep-edfx/1.0.0/sleep-cassette/SC4001E0-PSG.edf) |
| `sub-001_task-26ByBiosemi_eeg.bdf` | [BioSemi EEG](https://s3.amazonaws.com/openneuro.org/ds005284/sub-001/eeg/sub-001_task-26ByBiosemi_eeg.bdf) |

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
