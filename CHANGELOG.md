# Changelog

## Unreleased

### Live waveform reading

- C++ and Python readers now provide `refresh()` for growing continuous
  EDF/BDF files using positional I/O. It exposes newly appended complete
  records, reports an incomplete tail and leaves the software annotation
  scope and original declared record count unchanged.

### Python timing and metadata

- `RecordingInfo.signals`, `Reader.signals` and `Writer.signals` now return
  tuple snapshots. Use `info.add_signal(signal)` to extend a configuration.
  Read calibration endpoints with `signal.physical_range` and `signal.digital_range`.
- Read `TimeRange.start_s` and `stop_s` in seconds. Both time range constructors
  raise `ValueError` for invalid bounds. Use `Reader.sample_time` for exact
  sample times, `sample_index_at_or_after` for elapsed nanosecond lookups and
  `record_onsets_ns` for the raw onsets of discontinuous recordings.
- Use `BDF_STATUS_LABEL` to read the full BioSemi Status words with `read_digital`.
- Catch native errors as `fastbdf.Error` (a `RuntimeError` subclass) and
  inspect `code` for the C++ `Errc` category. Access to a closed reader now
  raises `fastbdf.Error` with `Errc.invalid_state`.

### BioSemi Status masks

- Removed the public C++ and Python masks. For BioSemi recordings, use
  `word & 0xFFFF` for trigger inputs and `(word & 0xFF0000) >> 16` for device
  status. The [C++](docs/cpp-usage.md#bdf-的-status-触发通道) and
  [Python](docs/python-usage.md#bdf-status-channel) examples show how to read
  the original signed 24-bit values.

### Breaking changes to Plus annotations

| 0.1.0 | New API |
| --- | --- |
| C++ `WriteMetadata::events` | `WriteMetadata::annotations` |
| Python `fastbdf.write(..., events=...)` | `fastbdf.write(..., annotations=...)` |
| `fastbdf.Event` and `reader.events` | `fastbdf.Annotation` and `reader.annotations` |
| `writer.add_event(0.5, "mark")` | `writer.add_annotation(onset_s=0.5, text="mark")` |
| `onset, duration, text = reader.annotations[0]` | `a = reader.annotations[0]`, then `a.onset_ns`, `a.duration_ns` and `a.text_bytes` |
| `writer.add_annotation(500_000_000, "mark")` | `writer.add_annotation(onset_ns=500_000_000, text="mark")` |

Python now binds the C++ `Annotation` type directly. Pass an object to
`writer.add_annotation` or use keyword arguments with matching time units.
The constructor and writer reject forbidden control characters. Read
`onset_s` and `duration_s` for seconds and `text` for strict UTF-8 decoding.
To preserve integer times and raw bytes, pass `reader.annotations` directly
to `fastbdf.write(..., annotations=...)`. The on-disk format is unchanged.

## 0.1.0

This release changes the C++ and Python APIs for reading and writing recordings.
When upgrading from 0.0.2, update channel selection, sample ranges and writer
configuration before rebuilding your application.

### Reading

- Replace C++ `select_unique` with `Reader::select` and `read_digital_into`
  or `read_physical_into` with `read_digital` or `read_physical`. For positional
  reads, replace `read_at` with `read_digital_at` or `read_physical_at`. For a
  cursor, replace `read` with `read_digital` or `read_physical`. Check the
  sample count returned by positional and cursor reads.
- C++ and Python can read all channels into preallocated rows of different
  lengths in one call. Physical samples keep each channel's original unit.
  EDF and EDF+ support 16-bit and 32-bit digital output. BDF and BDF+ require
  32-bit digital output.
- C++ `read_digital` and `read_physical` accept a `SampleRange{start, stop}`
  in native sample indices or a `TimeRange` in elapsed time. Omit the range
  to read the entire recording. The former `SampleRange` concept for
  contiguous writer inputs is now called `SampleBuffer`.
- C++ `Reader(path, options)` takes a `ReaderOptions` aggregate in place of
  positional policy arguments. For example, `Reader(path, {.access = FileAccess::mapped})`
  keeps lazy annotation loading and strict record counts. Python now also
  defaults to `AnnotationMode.lazy`. Use `annotation_mode=fastbdf.AnnotationMode.all`
  to validate events when opening a file.
- Python `Reader.read_physical` and `Reader.read_digital` now accept a single
  channel, a sequence or all waveforms. Replace `*_window` and `*_into` calls
  with `TimeRange` or `SampleRange` and `out=`. Both ranges use an exclusive stop.
  A former `start, count` pair becomes `SampleRange(start, start + count)`.
  Digital output defaults to `int32`.
- Mapped readers decode waveform samples directly from the file mapping.
  Only map files that remain unchanged while the reader is open.

### Writing

- Set `sample_rate_hz` for each signal. Writers choose a compatible record
  duration automatically unless you specify one. They calculate
  `samples_per_record` from the rate and duration. When migrating, divide
  the old per-record sample count by the record duration in seconds to get Hz.
- Write equal-rate channels in one call with `fastbdf::write()` in C++ or
  `fastbdf.write()` in Python. The helper uses the default record duration
  and annotation capacity of `Writer` and requires whole records.
  C++ callers can pass `WriteMetadata` for labels, the shared unit, events,
  format and start time.
- C++ and Python `Writer` now accept `write_digital` and `write_physical`
  for a channel or a batch. Use `write_digital_record` or `write_physical_record`
  for one complete record. Use `write_mixed` for a batch containing both
  digital codes and physical values. These replace `write_samples`, `write_signals`
  and `write_record`. Packed writes are unchanged.
- Stream EDF+ and BDF+ annotations during recording. A successful `flush()`
  makes all added events and complete records readable before `close()`.
  If events still need space, `flush()` reports an error and keeps them
  queued for later records.
- Writers can close a waveform recording with no samples or events. Its
  header declares zero records. Annotation-only EDF+ and BDF+ files now
  default to a record duration of zero seconds.
- Replace `Writer::finish()` with `close()` in C++ and `writer.finish()` with
  `writer.close()` in Python. Use `is_open()` in C++ or `writer.closed` in Python
  to check the file state. These replace `finished()` and `writer.finished`.
  Writers also attempt to finalize during C++ stack unwinding and when a
  Python `with` block raises an exception. Call `close()` explicitly or use
  Python's `with` statement to catch finalization errors.

### Header anonymization

- Use `fastbdf::anonymize(source, destination)` in C++ or
  `fastbdf.anonymize(source, destination)` in Python to create a new copy.
  This clears patient and recording identifiers and resets the whole-second
  start to 2000-01-01 00:00:00. Subsecond timing, gaps and samples are preserved.
- To edit the original, close all readers and writers first. Use
  `fastbdf::anonymize_in_place(path)` or `fastbdf.anonymize(path, inplace=True)`.
  The edit is not atomic. Both modes leave signal metadata and event text
  unchanged, so check them for identifying information before sharing.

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
