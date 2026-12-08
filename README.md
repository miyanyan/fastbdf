# Modern C++ Starter

A C++20 project template for Windows, Linux, and macOS. Build with CMake and
Ninja, manage C++ libraries with vcpkg, and format and lint with clice. Pixi
locks the development tools used locally and in CI.

## Quick start

[Create a repository from this template](https://github.com/miyanyan/modern-cpp-starter/generate)
and clone it. Install [Pixi](https://pixi.sh) and the tools for your platform.

| Platform | Requirements |
| --- | --- |
| Windows x64 | Visual Studio Build Tools with the **Desktop development with C++** workload and Windows SDK |
| Linux (glibc) | GCC or Clang, development headers, `curl`, `zip`, `unzip`, `tar`, and `pkg-config` |
| macOS | Xcode Command Line Tools (`xcode-select --install`) |

Set the project name and run its tests from the repository root.

```sh
pixi run init my-app
pixi run --locked test
```

On a new checkout, `pixi run init` uses the directory name by default. It sets the
Pixi workspace name and updates the matching literal `project(...)` name in CMake.
The first native build uses the `dev` preset. Run the sample from `build/dev/bin/my-app.exe`
on Windows or `./build/dev/bin/my-app` on Linux and macOS.

## Development

Edit the `configure`, `build` and `test` tasks in [pixi.toml](pixi.toml) to suit
your project. Configure prepares vcpkg at the `builtin-baseline` in `vcpkg.json`.
On Windows the native Pixi environment activates MSVC, including in `pixi shell`.
Use `pixi run config <preset>` to configure and select a preset for the current
Pixi environment. Later `build`, `test` and `lint` tasks use that selection.
An unsuccessful configure keeps the previous selection. To switch back, run
`pixi run config dev` in the default environment. Run `pixi run doctor` to
see the selected preset.

For native development, define configure, build and test presets with the same name in
[CMakePresets.json](CMakePresets.json) or your local `CMakeUserPresets.json`.
Set the build directory, targets and test filters there. For example,
`pixi run build --target example` builds one target and `pixi run test -R my-app`
runs tests matching the initialized name. If your preset uses a build directory
outside `build/<preset>`, point the active configuration in `clice.toml` at its
compilation database for lint.

| Command | Purpose |
| --- | --- |
| `pixi run config <preset>` | Prepare dependencies, configure and remember a preset locally |
| `pixi run configure` | Reconfigure using the selected preset |
| `pixi run setup` | Generate the compilation database and install the Git pre-commit hook |
| `pixi run build` | Build the project |
| `pixi run test` | Build and run the tests |
| `pixi run fmt` | Format C++ sources and headers |
| `pixi run fmt --check` | Check formatting |
| `pixi run lint` | Generate the compilation database and run clang-tidy checks with clice |
| `pixi run check` | Check formatting and run static analysis |

On pushes and pull requests, GitHub Actions runs the configured pre-commit hooks
on all tracked files on Ubuntu and shows the diff if a hook changes files.
Lint, builds, and tests run on Windows, Ubuntu, and macOS. See the [workflows](.github/workflows).

## Make it your own

| To change | Where |
| --- | --- |
| Targets, sources, or C++ standard | Edit [CMakeLists.txt](CMakeLists.txt) using `add_executable()`, `add_library()`, and `target_compile_features()`. |
| C++ dependencies | Add the port to [vcpkg.json](vcpkg.json) and link its imported target with `target_link_libraries()`. |
| Tests | Register them with `add_test()` or add a test directory with `add_subdirectory(tests)`. |
| Project name, development tools, or commands | Use `pixi run init` for the name. Edit dependencies and tasks in [pixi.toml](pixi.toml). |

For an existing project, keep its CMake targets, vcpkg manifest and Pixi workspace.
The three basic tasks can use its own `dev` configure, build and test presets.
With a `pyproject.toml`, place the Pixi settings under `[tool.pixi.*]`. Keep the
project's own `pixi.lock` and run `pixi lock` if you change tool dependencies.

## Optional toolchains

- Set `VCPKG_ROOT` to use an existing vcpkg installation whose ports support the project's `builtin-baseline`. If that checkout lacks a required port version, unset `VCPKG_ROOT` and rerun configure to use the project-managed `.tools/vcpkg`.
- On Windows, try `pixi run -e xclang test` for a native xclang build.
- To test Windows DLLs, run `pixi run config msvc-dll` followed by `pixi run test`. For xclang use `pixi run -e xclang config xclang-dll` followed by `pixi run -e xclang test`.

### Build on Windows and run on Linux

Run `pixi run -e xclang-linux build` on Windows. The first configure builds the
shared C++ runtime. Subsequent builds reuse it. The preset produces binaries
for x86-64 Linux with glibc. Run tests on the target machine.
Once vcpkg is available, you can also enter `pixi shell -e xclang-linux`
and run `cmake --preset xclang-linux` and `cmake --build --preset xclang-linux` directly.

To transfer the sample, copy the executable from `build/xclang-linux/bin/` into
`bin/` on the target. Copy the following libraries into a sibling `lib/` directory,
preserving their versioned filenames and any symlinks:

- The `libc++.so*`, `libc++abi.so*` and `libunwind.so*` files from `.tools/linux-runtime/lib/`.
- The program's vcpkg `.so*` dependencies from `build/xclang-linux/vcpkg_installed/x64-linux-xclang-dynamic/debug/lib/`
  for Debug (the default), or `lib/` under the same triplet for Release.

From the transfer directory on Linux, run the executable or test binary:

```sh
chmod +x bin/my-app
LD_LIBRARY_PATH="$PWD/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" ./bin/my-app
```
