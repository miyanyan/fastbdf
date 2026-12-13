# Changelog

## Unreleased

- C++ and Python writers now accept a `NonFinitePolicy` enum for the `non_finite`
  option. The default `reject` still raises an error. Use `clamp` to map NaN
  and negative infinity to the lower physical endpoint and positive infinity
  to the upper endpoint.
- Python wheels include type hints for readers, writers, metadata and NumPy
  sample arrays. Type checkers infer the output precision from `dtype`.
- The Python source distribution keeps the build inputs and tests
  while omitting historical benchmark data and plots.
- Python readers now take a `RecordCountPolicy` enum for `record_count_policy`.
  The default is `RecordCountPolicy.strict`. Use `RecordCountPolicy.infer` to
  recover complete records from interrupted recordings.

## 0.0.1

Initial release of fastbdf for reading and writing EDF, EDF+, BDF and BDF+
recordings in C++20 and Python.

- Read digital samples or scaled physical values by time window. Each channel
  keeps its own sampling rate, and the Python API returns NumPy arrays.
- Read and write EDF+ and BDF+ annotations with onset, optional duration and
  UTF-8 text. Use a BioSemi Status channel in BDF recordings for sample-aligned
  trigger codes.
- Use the header-only C++ library through CMake, or install Python wheels for
  Windows x64, Linux x86-64 and AArch64, and macOS 13+ on Intel and Apple
  Silicon. The wheels support standard CPython 3.10 and later.
