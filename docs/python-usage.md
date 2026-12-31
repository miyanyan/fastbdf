# Python and NumPy

[简体中文](python-usage.zh-CN.md) · [Project home](../README.md)

## Write a complete array

```python
import fastbdf
import numpy as np

data = np.arange(32, dtype=np.int32).reshape(2, 16)
fastbdf.write("pair.bdf", data, sample_rate_hz=8, labels=["A", "B"],
              annotations=[(0.25, "start"), (1.0, 0.125, "stimulus")])
with fastbdf.Reader("pair.bdf") as reader:
    np.testing.assert_array_equal(reader.read_digital("B"), data[1])
```

`fastbdf.write(path, data, sample_rate_hz=...)` creates or overwrites a file and closes it before returning. Supply one channel or a `(channels, samples)` array. All channels share the rate and optional `unit`. Labels default to `Ch1`, `Ch2`, and so on. Pass `start` as a datetime or Unix nanoseconds. The default is the current UTC time.

- `.edf` and `.bdf` select EDF+ and BDF+. An explicit `format` takes precedence. Classic EDF and BDF cannot store annotations.
- `int16` and `int32` are digital codes with one unit per code. Out-of-range codes raise an error. For finite `float32` and `float64` values, the writer chooses a physical range for each row. Physical samples are quantized to the format's digital resolution.
- Supply annotations in seconds as `(onset_s, text)` or `(onset_s, duration_s, text)`. You can also pass `reader.annotations`. Plus files use the default 120-byte annotation channel per record, including timekeeping.
- Supply whole records using the default duration of `Writer`. Integer rates use one-second records. At 2.5 Hz each record holds five samples over two seconds. Incomplete records or insufficient annotation space raise an error before the file is opened.

Use `Writer` for custom record durations, more annotation space, streaming, different rates, per-channel units or a fixed calibration. For example, to write 12 samples at 8 Hz, set `record_duration_ns=500_000_000` on `RecordingInfo` for three records of four samples each.

## Read recordings and write mixed rates

`Reader(path)` defaults to `fastbdf.AnnotationMode.lazy`. It parses and caches annotations on the first access to `reader.annotations`. Malformed annotation data can raise an error at that point. Pass `annotation_mode=fastbdf.AnnotationMode.all` to parse annotations when opening the file.

`Reader(path)` and `Reader(path, mapped=False)` use positional I/O for every read. To opt in to a read-only memory mapping, use `with fastbdf.Reader(path, mapped=True) as reader:`. The reader maps the file at open and the operating system loads pages on demand. This can speed up repeated short reads from a finished recording. Keep the file unchanged until the reader closes. If the mapping cannot be created, opening raises an error.

If your code passed `mapped=None` for automatic access, omit the argument or pass `mapped=False`.

The default `fastbdf.RecordCountPolicy.strict` requires the file to end on a record boundary and checks the number of complete records against the header. A declared count of `-1` means the count is unknown, so the reader derives it from the file length.

Open `fastbdf.Reader(path, record_count_policy=fastbdf.RecordCountPolicy.infer)` to read every complete record by file length, even when the file contains more or fewer records than declared. The header snapshot exposes `declared_record_count` (the original value), `record_count` (readable records), and `ignored_tail_bytes` (bytes skipped at the end). For example, a file declaring three records but ending halfway through the third yields two readable records. Both policies open the file read-only and use the same header and annotation parsing rules.

For a growing continuous EDF/BDF file, use positional access and call
`reader.refresh()` after the writer has flushed completed records. It returns
the number of newly readable complete records (zero when none were added).
An incomplete tail remains unreadable and is reported in
`reader.header.ignored_tail_bytes`. Use the infer policy if the initial open
may encounter a partial record; strict opening is unchanged.

```python
with fastbdf.Reader(path, record_count_policy=fastbdf.RecordCountPolicy.infer) as reader:
    # The acquisition process appends records and calls writer.flush().
    first = reader.sample_count(0)
    if reader.refresh():
        samples = reader.read_digital(0, fastbdf.SampleRange(first, reader.sample_count(0)))
```

Refresh uses the opened file handle. Mapped or discontinuous readers and
file truncation are not supported, and the waveform layout must stay unchanged.
The fractional Plus start time is updated when the first complete record appears.
The annotation record scope and original declared count remain unchanged;
open a new reader for updated software annotations or a finalized header.
Previously returned header snapshots are unaffected. Do not call refresh
concurrently with another operation on the same reader.

Run `python -m pip install .` from the source directory with Python 3.10+ and a C++20 compiler. This example writes two complete channel arrays at different sampling rates and reads back samples and an annotation. Physical values use the units in the file header. The example writes an integer nanosecond offset and reads it back in both nanoseconds and seconds.

```python
import fastbdf
import numpy as np

signals = [fastbdf.Signal("Fp1", sample_rate_hz=4, unit="uV"), fastbdf.Signal("Temp", sample_rate_hz=1, unit="C")]
info = fastbdf.RecordingInfo(signals, format=fastbdf.Format.bdf_plus)
fp1_codes = np.array([-200, 0, 200, 400, 300, 100, 0, -100], dtype=np.int32)
temp_codes = np.array([20, 21], dtype=np.int16)
with fastbdf.Writer("python-example.bdf", info) as writer:
    writer.write_digital([fp1_codes, temp_codes])
    writer.add_annotation(onset_ns=250_000_000, text=b"stimulus")

with fastbdf.Reader("python-example.bdf") as reader:
    fp1, temp = reader.read_physical(["Fp1", "Temp"], fastbdf.TimeRange(0, 1), as_list=True)
    codes = reader.read_digital("Fp1", fastbdf.SampleRange(0, 4))
    np.testing.assert_array_equal(codes, [-200, 0, 200, 400])
    assert (len(fp1), len(temp)) == (4, 1)
    (annotation,) = reader.annotations

assert annotation.onset_ns == 250_000_000
assert annotation.onset_s == 0.25
assert annotation.text_bytes == b"stimulus"
assert annotation.text == "stimulus"
```

`write_digital([fp1_codes, temp_codes])` takes one aligned, C-contiguous 1-D NumPy array per channel in file order. Each record here takes four Fp1 samples and one Temp sample, so arrays of length eight and two supply two records. Use `write_digital` for `int16` or `int32` codes and `write_physical` for `float32` or `float64` values. To combine calibrated EEG with digital status codes, call `writer.write_mixed([eeg, status])`. Each array keeps its own sample type. It checks every channel before writing. A partial record or unequal record counts raise an error before any record in the batch is written. Call it again at a record boundary to append more data. A multi-record call encodes and submits bounded chunks to the output stream, including the final partial chunk before returning. Use `flush()` when you need to flush the stream.

When all channels share a sample rate and dtype, pass an aligned, C-contiguous NumPy matrix directly to `writer.write_digital(matrix)` or `writer.write_physical(matrix)`. Its shape is `(channels, samples_per_channel)`, with one row per waveform channel in file order. Each row can span multiple whole records. For example, a `(64, 512)` matrix writes two records if each channel has 256 samples per record.

**Writing physical values.** For a device with a ±100 µV range, supply floating-point samples in µV and set `physical_range` explicitly. The default range is `(-1, 1)`. Values outside the range saturate at its endpoints. This example checks the round trip to within one EDF digital step.

```python
import fastbdf
import numpy as np

samples_uv = np.array([-50.0, -12.5, 0.0, 37.5], dtype=np.float64)
signal = fastbdf.Signal("EEG", sample_rate_hz=4, unit="uV", physical_range=(-100, 100))
info = fastbdf.RecordingInfo([signal], format=fastbdf.Format.edf_plus)
with fastbdf.Writer("physical.edf", info) as writer:
    writer.write_physical_record(samples_uv)

with fastbdf.Reader("physical.edf") as reader:
    result_uv = reader.read_physical("EEG")
    np.testing.assert_allclose(result_uv, samples_uv, rtol=0, atol=200 / 65535)
```

`read_physical` returns calibrated values in each channel's file unit. Its default is `float64`. Pass `dtype=np.float32` for single-precision output after double-precision calibration. `read_digital` returns `int32` codes by default. For EDF and EDF+, use `reader.read_digital(dtype=np.int16)` to store each code in two bytes. BDF and BDF+ require `int32` even for an empty read.

```python
with fastbdf.Reader("python-example.bdf") as reader:
    rows = reader.read_physical(as_list=True)  # All waveforms at their native rates
    codes = reader.read_digital("Fp1", fastbdf.SampleRange(1, 3))
    window = fastbdf.TimeRange(0, 1)
    ids = ["Fp1", "Temp"]
    buffers = [np.empty(reader.sample_count(ch, window), np.float32) for ch in ids]
    reader.read_physical(ids, window, out=buffers)
```

Omit channels to read all waveforms. A single index or unique label gives a vector. A sequence gives a `(channels, samples)` matrix in request order, including repeated channels. An empty selection gives `(0, 0)`. Matrices require equal sampling rates. Pass `as_list=True` or supply a list of output arrays for mixed rates. Select duplicate labels by index.

Omit the range for a full read. Both ranges include the start and exclude the stop. `TimeRange(start_s, stop_s)` uses seconds from the first record, rounded to nanoseconds. Use `TimeRange.from_ns(start_ns, stop_ns)` for integer nanoseconds. Windows skip gaps. `reader.record_start_ns(i)` includes gaps in the elapsed time. `SampleRange(start, stop)` uses native sample indices on each selected channel. Omit `stop` to read through EOF. Reads clip the stop at EOF. Starting at EOF returns an empty array and starting beyond it raises an error.

Pass a writable, aligned, C-contiguous array or a list of non-overlapping arrays as `out`. Rows must share a dtype and match the actual sample counts. Both read methods infer the dtype from `out`. An explicit `dtype` must match. A full fill returns the same object. For a single channel, `SampleRange(start)` reads up to the buffer capacity. A short read returns a view of the filled prefix and leaves the tail untouched. Arrays remain usable after closing the reader.

`TimeRange` exposes `start_s` and `stop_s` alongside the exact integer `start_ns` and `stop_ns`. Both constructors raise `ValueError` for a negative start or a stop before the start.

`reader.sample_time(channel, index)` returns a `SampleTime` relative to the first record, including gaps. `t.seconds` is a floating-point approximation. The exact time is `t.whole_nanoseconds + t.numerator / t.denominator` nanoseconds. For example, sample index 1 at 3 Hz falls at 333,333,333 and 1/3 nanoseconds.

`reader.sample_index_at_or_after(channel, time_ns)` takes elapsed integer nanoseconds. A time in a gap maps to the next sample. After the last sample it returns the channel sample count. Both queries accept a channel index or a unique label. For EDF+D and BDF+D, `reader.record_onsets_ns` gives the raw record onsets including the initial subsecond offset. This list is empty for continuous files.

`header = reader.header` saves an independent copy of the metadata that remains available after closing the reader. `RecordingInfo` defaults to the current UTC time. Pass a `datetime` for its displayed date and time, or pass integer nanoseconds since 1970-01-01 as `start` for full precision. `header.start_ns` returns the full timestamp on that same scale. `header.start` returns the calendar fields in the file as a naive `datetime` truncated to microseconds. `header.subsecond_ns` gives the fractional part of the same timestamp in nanoseconds. EDF+/BDF+ preserve this fraction. Classic EDF/BDF store whole seconds. Inspect `format`, `record_duration_ns`, `record_count` and `discontinuous` for the recording layout. `patient` and `recording` contain the original identification text. Plus files also expose structured fields such as `patient_name` and `technician`.

`Writer` creates or overwrites the given path. A successful `with` block calls `close()` to check for pending annotations and write the record count. If the block raises an exception, the writer still attempts to finalize the file and preserves the original exception. A partial record can prevent finalization. Outside a `with` block, call `close()` explicitly to catch errors. You can repeat a successful `close()`. The read-only `writer.closed` property reports whether the file is closed, even after an interrupted write.

`add_annotation()` fills available space in complete records in insertion order. Remaining annotations are written with subsequent records. Call `writer.flush()` to make complete records and annotations readable. If annotations are still queued, `flush()` raises `RuntimeError` and retains them. If you just need more records, write them and retry. After a successful flush, pause writing and open a fresh `Reader` to see the annotations. The header count stays at `-1` until `close()`.

If you configure waveform channels and write no samples or annotations, closing leaves just the header with zero records and a whole-second start time. fastbdf can read these files, but some other readers reject them. If you queue annotations, write at least one complete waveform record to store them.

For annotation-only EDF+ and BDF+ files, the writer defaults to zero for `record_duration_ns` and creates records as you add annotations. Closing an empty file generates one timekeeping record.

Pass `write_physical_record` or `write_digital_record` a flat array in channel order or, when every channel has the same sample count per record, a `(channels, samples_per_channel)` matrix. Inputs must be aligned and C-contiguous. Use `int16` or `int32` for digital codes and `float32` or `float64` for physical values in the file’s units. To write channel by channel, call `write_physical(samples)` or `write_digital(samples)` in file order with one channel’s full record of samples each time.

By default, `fastbdf.NonFinitePolicy.reject` checks floating-point samples before encoding. If any sample is NaN or infinite, the writer raises an exception without writing any samples from that call.

To keep recording despite non-finite samples, use `fastbdf.Writer(path, info, non_finite=fastbdf.NonFinitePolicy.clamp)`. This skips the pre-scan and maps NaN and negative infinity to the lower physical endpoint and positive infinity to the upper endpoint. These replacements are indistinguishable from saturated samples on readback. If your device uses NaN for missing data, record the affected intervals separately.

Use `enumerate(reader.signals)` to see waveform channel IDs and properties in file order. When reading a few channels across several records, requesting physically adjacent channels in ascending ID order can reduce I/O calls. Output rows always follow the requested order.

`info.signals`, `reader.signals` and `writer.signals` return tuple snapshots. Call `info.add_signal(signal)` before opening a writer. Existing snapshots stay unchanged. `signal.physical_range` and `signal.digital_range` return endpoint tuples matching the constructor arguments. An omitted digital range is `None` on the input signal. Inspect `writer.signals` for the range resolved from the file format.

A native library error raises `fastbdf.Error`, a subclass of `RuntimeError`. Check `exc.code` against `fastbdf.Errc.invalid_argument`, `invalid_file`, `io` or `invalid_state`. Python argument checks can still raise `TypeError` or `ValueError`.

## Specify rates in Hz and annotations in seconds

Use the required keyword `sample_rate_hz` for each channel, including `Signal.bdf_status`. To migrate from a sample count, divide the old count by the record duration in seconds. For example, 128 samples every half second means 256 Hz.

Each access to `reader.header` or `writer.info` returns a new `RecordingInfo` copy. Save it to a variable before editing it. For example, set `info = reader.header`, change `info.patient_code` or `info.record_duration_ns`, then pass `info` to a new `Writer`. Changes affect only that copy. The source file and any open readers or writers stay unchanged.

`record_count` and `Signal.samples_per_record` are read-only results. Editing the duration leaves the previous sample counts on the copy. A new writer recalculates them from the rates and final duration. Reusing metadata does not copy samples, annotations or record counts.

Omit `record_duration_ns` or use `fastbdf.AUTO_RECORD_DURATION` for the shortest whole number of seconds that gives each channel an integer sample count. Inspect `writer.record_duration_ns` and `writer.signals[i].samples_per_record` for the resolved layout.

The writer approximates each rate as a fraction with an error below `1e-12 Hz` and takes the least common multiple of the denominators. For example, `2.5000000000002 Hz` becomes `2.5 Hz` in `writer.signals[i].sample_rate_hz`. The input `RecordingInfo` stays unchanged.

The header allows up to 9,999 channels including annotations and 99,999,999 samples per channel per record. The writer can buffer a whole record, so larger records may require more memory. Readers such as EDFlib may reject large records or high channel counts. To meet the [EDF+ limit of 61,440 bytes](https://www.edfplus.info/specs/guidelines.html), check the size including annotations. For example, 64 channels at 1000 Hz default to one second. Setting 250 ms reduces the waveform data to 32,000 bytes per record.

An explicit duration must give each original rate a whole sample count. Only annotation-only files can use zero. This example sets half-second records with 128 EEG samples and one temperature sample.

```python
import fastbdf
import numpy as np

signals = [
    fastbdf.Signal("EEG", sample_rate_hz=256, unit="uV"),
    fastbdf.Signal("Temp", sample_rate_hz=2, unit="C"),
]
info = fastbdf.RecordingInfo(signals, format=fastbdf.Format.edf_plus, record_duration_ns=500_000_000)
marker = fastbdf.Annotation(onset_s=0.125, text="刺激开始", duration_s=0.25)
with fastbdf.Writer("annotations.edf", info) as writer:
    writer.write_digital(np.zeros(128, dtype=np.int32))
    writer.write_digital(np.array([20], dtype=np.int16))
    writer.add_annotation(marker)

with fastbdf.Reader("annotations.edf") as reader:
    (annotation,) = reader.annotations
    assert annotation == marker
    assert annotation.duration_ns == 250_000_000
```

For 2.5 Hz, automatic selection gives five samples in two seconds. Explicitly requesting one second fails before the destination is opened because each channel needs a positive whole number of samples per record.

`reader.annotations` returns a list of read-only `fastbdf.Annotation` objects. They remain usable after the reader closes. Each object stores integer nanoseconds and the original text bytes.

| Properties | Values |
| --- | --- |
| `onset_s`, `duration_s` | Floating-point seconds with onset relative to recording start |
| `onset_ns`, `duration_ns` | Integer nanoseconds |
| `text` | A string decoded on access using strict UTF-8. Invalid bytes raise `UnicodeDecodeError`. |
| `text_bytes` | Original bytes without decoding |

`fastbdf.Annotation` and `writer.add_annotation` accept the same keyword arguments. Use `onset_s` and `duration_s` with a string for times in seconds, rounded to the nearest nanosecond. Use `onset_ns` and `duration_ns` with a string or bytes for integer nanoseconds. Use the same unit for both times. Omit the duration if unknown (`None`) or pass `0` for an explicit zero duration.

To copy annotations with their exact times and original bytes, call `writer.add_annotation(annotation)` or pass the list to `fastbdf.write(..., annotations=annotations)`.

EDF+ and BDF+ reserve 120 bytes per annotation channel in each record by default, including annotation text, timing and separators. Each annotation must fit in one channel of one record. For longer annotations, increase the capacity when creating the file, for example with `fastbdf.Writer(path, info, annotation_bytes_per_signal=240)`. If annotations do not fit, `flush()`, `close()` or normal exit from `with` raises an error.

## Anonymize a recording header

```python
import fastbdf

fastbdf.anonymize("input.edf", "copy.edf")
```

The destination must be new. To edit the original instead, close all readers and writers and call `fastbdf.anonymize("input.edf", inplace=True)`. The in-place write is not atomic. An interrupted write can leave a partially edited header.

Both forms validate the header and record count first. They clear the patient and recording fields, including free text, and set the start date and time to `2000-01-01 00:00:00` at whole-second precision. Plus files use `X` for unknown identifiers. The subsecond offset, acquisition gaps, waveforms and annotations are preserved byte for byte, including in EDF+D and BDF+D.

**Check remaining metadata before sharing.** Only bytes 8 through 183 change. Signal labels, other signal metadata and annotation text can still identify a person.

## BDF Status channel

For sample-aligned triggers, append a `Status` signal to the waveform channels in a BDF or BDF+ recording. Write one signed 24-bit word per sample using an `int32` array. Under the BioSemi convention, the low 16 bits hold trigger codes and the high 8 bits hold system status.

```python
import fastbdf
import numpy as np

eeg = fastbdf.Signal("Cz", sample_rate_hz=1000)
info = fastbdf.RecordingInfo([eeg], format=fastbdf.Format.bdf_plus)
info.add_signal(fastbdf.Signal.bdf_status(sample_rate_hz=1000))
status = np.zeros(1000, dtype=np.int32)
status[5::10] = 7  # 100 one-sample pulses in the first second
with fastbdf.Writer("triggers.bdf", info) as writer:
    writer.write_digital([np.zeros_like(status), status])
    writer.add_annotation(onset_s=0.5, text="note")  # optional BDF+ text annotation
with fastbdf.Reader("triggers.bdf") as reader:
    words = reader.read_digital(fastbdf.BDF_STATUS_LABEL)
    codes = words & 0xFFFF
    system = (words & 0xFF0000) >> 16
```

`read_digital` sign-extends each 24-bit sample to `int32`. For the [BioSemi status bits](https://www.biosemi.com/faq/trigger_signals.htm), masking bits 16–23 before shifting keeps the result between 0 and 255 even when bit 23 is set. Use `words` directly to keep the original values.
