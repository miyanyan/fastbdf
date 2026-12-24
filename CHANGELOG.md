# Changelog

## Unreleased

- C++ `read_digital` and `read_physical` accept a `SampleRange{start, stop}`
  in native sample indices or a `TimeRange` in elapsed time. Omit the range
  to read through the entire recording. The former `SampleRange` concept
  for contiguous writer inputs is now called `SampleBuffer`.

- Stream EDF+ and BDF+ annotations during recording in C++ and Python.
  A successful `flush()` makes all added events and complete records readable
  before `close()`. If events still need space, `flush()` reports an error
  and keeps them queued for later records.

- C++ `Reader(path, options)` takes a `ReaderOptions` aggregate in place of
  positional policy arguments. For example, `Reader(path, {.access = FileAccess::mapped})`
  keeps lazy annotation loading and strict record counts. Python now also
  defaults to `AnnotationMode.lazy`. Use `annotation_mode=fastbdf.AnnotationMode.all`
  to validate events when opening a file.

- Write equal-rate channels in one call with `fastbdf::write()` in C++ or
  `fastbdf.write()` in Python. The helper uses the default record duration
  and annotation capacity of `Writer` and requires whole records.
  C++ callers can pass `WriteMetadata` (formerly `WriteOptions`) for
  labels, the shared unit, events, format and start time.

- C++ and Python writers can close a waveform recording with no samples or
  events. Its header declares zero records. Annotation-only EDF+ and BDF+
  files now default to a record duration of zero seconds.

- C++ and Python `Writer` now accept `write_digital` and `write_physical`
  for a channel or a batch. Use `write_digital_record` or `write_physical_record`
  for one complete record. Use `write_mixed` for a batch containing both
  digital codes and physical values. These replace `write_samples`, `write_signals`
  and `write_record`. Packed writes and the one-shot `write` helper are unchanged.

- Replace `Writer::finish()` with `close()` in C++ and `writer.finish()` with
  `writer.close()` in Python. Use `is_open()` in C++ or `writer.closed` in Python
  to check the file state. These replace `finished()` and `writer.finished`.
  Writers also attempt to finalize during C++ stack unwinding and when a
  Python `with` block raises an exception. Call `close()`
  explicitly or use Python's `with` statement to catch finalization errors.

- Python `Reader.read_physical` and `Reader.read_digital` now accept a single
  channel, a sequence or all waveforms. Replace `*_window` and `*_into` calls
  with `TimeRange` or `SampleRange` and `out=`. Both ranges use an exclusive stop.
  A former `start, count` pair becomes `SampleRange(start, start + count)`.
  EDF and EDF+ support `read_digital(dtype=np.int16)` or an `int16` output
  array. The default remains `int32` for all formats.

## 0.0.2

- Reading short time windows and writing physical samples are faster
  for both EDF and BDF files.
- Recover complete records from interrupted recordings with
  `RecordCountPolicy::infer` in C++ or `record_count_policy=RecordCountPolicy.infer`
  in Python. Strict checking remains the default. Readers report the declared
  record count, the number of complete records and any ignored trailing bytes.
- C++ and Python writers now accept a `NonFinitePolicy` enum for the `non_finite`
  option. The default `reject` still raises an error. Use `clamp` to map NaN
  and negative infinity to the lower physical endpoint and positive infinity
  to the upper endpoint.
- Python wheels include type hints for readers, writers, metadata and NumPy
  sample arrays. Type checkers infer the output precision from `dtype`.
- The Python source distribution keeps the build inputs and tests
  while omitting historical benchmark data and plots.
- Compare read and write performance on Windows and Linux in the
  [interactive benchmarks](https://blog.miyan.site/fastbdf/benchmarks/?lang=en).
  Explore fastbdf options on synthetic files and compare readers on
  Sleep-EDF and BioSemi recordings.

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
