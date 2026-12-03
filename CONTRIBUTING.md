# Contributing to fastbdf

Run these commands from the repository root. Choose the suite that exercises your change.

## C++ and EDFlib

Use a C++20 compiler and standard library with chrono time-zone and formatting support. Install Pixi, bootstrap vcpkg and set `VCPKG_ROOT` to the vcpkg checkout. The `dev` preset installs GoogleTest, EDFlib and Google Benchmark from the project's vcpkg manifest.

```sh
pixi run --locked test
```

For a shorter edit-and-test cycle after the first build, rebuild and filter CTest by test name. This example exercises the writer's annotation channel positions.

```sh
cmake --build --preset dev --target fastbdf_tests
ctest --preset dev -R AnnotationPositions
```

To compare a local EDF or BDF recording sample by sample with EDFlib, set `FASTBDF_INTEROP_FILE` to its absolute path and run `ctest --preset dev -R InteropExternal`.

## Python and NumPy

The locked `mne` environment includes NumPy, edfio, pyEDFlib and MNE. The binding task builds and installs fastbdf from the current checkout before running the Python tests.

```sh
pixi run --locked -e mne test-binding
pixi run --locked -e mne test-mne
```

## Pull requests

Run the pinned formatting and file checks with `pre-commit run --all-files`. The [project style notes](AGENTS.md) describe the include order. In your PR, describe the behavior you changed and the tests you ran. For performance changes, include the workload, input and measurement conditions so others can repeat the comparison.
