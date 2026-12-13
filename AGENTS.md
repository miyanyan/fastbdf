# Development guidelines

## Environments and CI

- Manage development environments and dependencies with Pixi. Update
  `pixi.lock` when changing Pixi dependencies in `pyproject.toml`.
- Reuse the same Pixi tasks locally and in CI. Run them with
  `pixi run --locked` from the repository root. See [CONTRIBUTING.md](CONTRIBUTING.md)
  for setup and test commands.
- Use dedicated tools where needed for distribution builds, isolated
  installation tests, and system dependencies.

## Test and benchmark data

- Keep small regression fixtures and their provenance under `assets/`.
  Register larger public recordings in `assets/datasets.toml` with their
  source, version and SHA-256. Keep downloaded files out of Git.
- Use `pixi run --locked download-data [dataset ...]` to populate
  `.cache/datasets/<dataset>/`. Verify the checksum before reusing a file.
- Keep regular tests and benchmarks independent of dataset downloads.
  Use `pixi run --locked -e mne benchmark-public` locally and in CI for
  public recordings. Cache `.cache/datasets/` by the hash of
  `assets/datasets.toml` in CI and let the task verify restored files.

## Python bindings

- Let nanobind infer types from the bindings whenever possible. Use
  `nb::typed` or `nb::sig` for simple signature corrections.
- Reserve `python/stubgen.patterns` for types and overloads the bindings
  cannot express accurately, such as return types that depend on `dtype`.
- When changing the public Python API, check the generated stubs and update
  the relevant runtime and typing tests.

## C++ includes

- Include project headers from the `include` root using `<fastbdf/...>`.
- Put standard library and system headers first, followed by third-party
  headers and then project headers. Separate groups with a blank line.

## Making changes

- Reuse existing tools and conventions. Avoid unnecessary dependencies,
  abstractions, and configuration.
- Run the tests relevant to your changes.
