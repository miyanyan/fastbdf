"""Python binding correctness checks: python python_binding.py <mne_probe>."""

import gc
import subprocess
import sys
import tempfile
from datetime import datetime
from pathlib import Path

import edfio
import fastbdf
import mne
import numpy as np
from fastbdf import SampleRange, TimeRange

NS_PER_SECOND = 1_000_000_000


def rejects(call, *args, **kwargs):
    try:
        call(*args, **kwargs)
    except (TypeError, ValueError, IndexError, OverflowError, RuntimeError):
        return
    raise AssertionError("invalid argument was accepted")


def check_channel_samples(reader, path, signals, minimum):
    maximum = -minimum - 1
    expected_physical = []
    for channel, (per_record, bound, rate) in enumerate([(16, 100, 32), (7, 0.1, 14)]):
        signal = signals[channel]
        assert signal.digital_min == minimum
        assert signal.digital_max == maximum
        count = 4 * per_record
        assert reader.sample_count(channel) == count
        assert reader.sample_rate(channel) == rate

        digital = np.array(
            [
                minimum
                if i % 5 == 0
                else maximum
                if i % 5 == 1
                else record * 31 + i - 40
                for record in range(4)
                for i in range(per_record)
            ],
            dtype=np.int32,
        )
        physical = (digital.astype(np.float64) - minimum) * (
            2 * bound / (maximum - minimum)
        ) - bound
        expected_physical.append(physical)
        assert reader.sample_rate(signal.label) == rate
        assert reader.sample_count(signal.label) == count
        for read, expected in (
            (reader.read_digital, digital),
            (reader.read_physical, physical),
        ):
            for selector in (channel, signal.label):
                for start, n in (
                    (0, None),
                    (per_record - 1, 3),
                    (2, None),
                    (count - 1, 100),
                    (count, 0),
                ):
                    data = read(
                        selector, SampleRange(start, None if n is None else start + n)
                    )
                    assert data.dtype == expected.dtype and data.flags.writeable
                    if expected.dtype == np.int32:
                        assert data.flags.owndata
                    end = None if n is None else start + n
                    np.testing.assert_allclose(
                        data, expected[start:end], rtol=2e-12, atol=1e-13
                    )
            for args in (
                (channel, -1),
                (channel, SampleRange(count + 1)),
                (2,),
                ("missing",),
            ):
                rejects(read, *args)

        out_codes = np.empty(per_record, dtype=np.int32)
        single = reader.read_physical(signal.label, dtype=np.float32)
        reference = reader.read_physical(channel).astype(np.float32)
        assert single.dtype == np.float32
        np.testing.assert_array_equal(single, reference)
        rejects(reader.read_physical, channel, dtype=np.int32)
        assert (
            reader.read_digital(signal.label, SampleRange(), out=out_codes) is out_codes
        )
        np.testing.assert_array_equal(out_codes, digital[:per_record])
        for method, dtype, expected in (
            (reader.read_digital, np.int32, digital),
            (reader.read_physical, np.float64, physical),
            (reader.read_physical, np.float32, reference),
        ):
            output = np.full(count, 123, dtype=dtype)
            assert method(channel, out=output) is output
            np.testing.assert_allclose(output, expected, rtol=2e-12, atol=1e-13)

            # Cross a record boundary and preserve the unwritten EOF tail.
            output = np.full(9, 123, dtype=dtype)
            assert method(channel, SampleRange(per_record - 2), out=output) is output
            np.testing.assert_allclose(
                output,
                expected[per_record - 2 : per_record + 7],
                rtol=2e-12,
                atol=1e-13,
            )

            output.fill(123)
            prefix = method(channel, SampleRange(count - 2), out=output)
            assert prefix.size == 2 and np.shares_memory(prefix, output)
            np.testing.assert_allclose(
                output[:2], expected[-2:], rtol=2e-12, atol=1e-13
            )
            np.testing.assert_array_equal(output[2:], 123)
            assert method(channel, SampleRange(count), out=output).size == 0
            np.testing.assert_array_equal(output[2:], 123)
            assert (
                method(channel, SampleRange(), out=np.empty(0, dtype=dtype)).size == 0
            )

            rejects(SampleRange, -1)
            rejects(SampleRange, 2, 1)
            rejects(method, channel, SampleRange(0, 10), out=output)
            rejects(method, 2, out=output)
            rejects(method, channel, SampleRange(), out=np.empty(8, dtype=np.uint16))
            if dtype == np.int32:
                rejects(
                    method, channel, SampleRange(), out=np.empty(8, dtype=np.float32)
                )
            rejects(method, channel, SampleRange(), out=np.empty(16, dtype=dtype)[::2])
            rejects(method, channel, SampleRange(), out=np.empty((2, 4), dtype=dtype))
            readonly = np.empty(8, dtype=dtype)
            readonly.flags.writeable = False
            rejects(method, channel, SampleRange(), out=readonly)

        read = mne.io.read_raw_bdf if path.suffix == ".bdf" else mne.io.read_raw_edf
        with read(path, include=[signal.label], preload=False, verbose="ERROR") as raw:
            assert raw.info["sfreq"] == rate
            assert raw.n_times == count
            scale = 1e-6 if signal.unit == "uV" else 1
            np.testing.assert_allclose(
                raw.get_data()[0], physical * scale, rtol=2e-12, atol=1e-15
            )

    return expected_physical


def check_digital_windows(reader, ids):
    labels = ["channel1", "channel0", "channel1"]
    codes = reader.read_digital(labels, TimeRange(0.5, 1.5), as_list=True)
    for row, channel in zip(codes, ids, strict=True):
        rate = int(reader.sample_rate(channel))
        np.testing.assert_array_equal(
            row, reader.read_digital(channel, SampleRange(rate // 2, rate // 2 + rate))
        )
        assert row.dtype == np.int32
    assert not np.shares_memory(codes[0], codes[2])

    window = TimeRange.from_ns(500_000_000, 1_500_000_000)
    assert (window.start_ns, window.stop_ns) == (500_000_000, 1_500_000_000)
    matrix = np.empty((2, 14), dtype=np.int32)
    assert reader.read_digital([1, 1], window, out=matrix) is matrix
    np.testing.assert_array_equal(matrix, [codes[0], codes[2]])
    rejects(reader.read_digital, [1, 1], window, out=matrix.astype(np.float64))
    matrix.flags.writeable = False
    rejects(reader.read_digital, [1, 1], window, out=matrix)
    assert reader.read_digital([], TimeRange(0, 1)).shape == (0, 0)
    assert reader.sample_count(1, window) == 14
    assert reader.sample_count(1, SampleRange(27, 30)) == 1
    assert reader.read_digital(1, window).shape == (14,)
    out = [np.empty_like(row) for row in codes]
    assert reader.read_digital(ids, window, out=out) is out
    for row, expected in zip(out, codes, strict=True):
        np.testing.assert_array_equal(row, expected)
    np.testing.assert_array_equal(
        reader.read_digital([1, "channel1"], SampleRange(7, 21)), matrix
    )
    np.testing.assert_array_equal(reader.read_digital(1, window), matrix[0])


def check_physical_windows(reader, ids, expected_physical):
    for start, stop in [
        (0, 2000000000),
        (250000000, 1250000000),
        (1, 500000000),
        (500000000, 500000000),
        (2000000000, 3000000000),
        (1900000000, 3000000000),
    ]:
        result = reader.read_physical(ids, TimeRange.from_ns(start, stop), as_list=True)
        assert isinstance(result, list) and len(result) == len(ids)
        for channel, output in zip(ids, result):
            rate = [32, 14][channel]
            first = (start * rate + NS_PER_SECOND - 1) // NS_PER_SECOND
            last = (stop * rate + NS_PER_SECOND - 1) // NS_PER_SECOND
            assert isinstance(output, np.ndarray)
            assert output.dtype == np.float64 and output.ndim == 1
            assert output.flags.writeable
            np.testing.assert_allclose(
                output, expected_physical[channel][first:last], rtol=2e-12, atol=1e-13
            )
    assert (
        reader.read_physical([], TimeRange.from_ns(0, 2000000000), as_list=True) == []
    )

    named = reader.read_physical(
        ["channel1", "channel0", "channel1"],
        TimeRange(0.25, 1.25),
        as_list=True,
    )
    for actual, expected in zip(
        named,
        reader.read_physical(
            ids, TimeRange.from_ns(250000000, 1250000000), as_list=True
        ),
        strict=True,
    ):
        np.testing.assert_array_equal(actual, expected)
    assert not np.shares_memory(named[0], named[2])

    for start_s, stop_s, start_ns, stop_ns in [
        (0.4e-9, 0.6e-9, 0, 1),
        (0.5, 0.5, 500000000, 500000000),
        (1.75, 3, 1750000000, 3000000000),
    ]:
        expected = reader.read_physical([1], TimeRange.from_ns(start_ns, stop_ns))[0]
        for selection in ([1], ["channel1"]):
            for interval in (
                TimeRange.from_ns(start_ns, stop_ns),
                TimeRange(start_s, stop_s),
            ):
                actual = reader.read_physical(selection, interval)
                np.testing.assert_array_equal(actual[0], expected)
                out = np.empty((1, len(expected)))
                assert reader.read_physical(selection, interval, out=out) is out
                np.testing.assert_array_equal(out[0], expected)
                single = reader.read_physical(selection, interval, dtype="float32")[0]
                assert single.dtype == np.float32
                np.testing.assert_array_equal(single, expected.astype(np.float32))
                out32 = np.empty((1, len(expected)), dtype=np.float32)
                reader.read_physical(selection, interval, out=out32)
                np.testing.assert_array_equal(out32[0], single)
    assert reader.read_physical([], TimeRange(0, 1)).shape == (0, 0)

    full = reader.read_physical(as_list=True)
    assert len(full) == len(expected_physical)
    for actual, expected in zip(full, expected_physical, strict=True):
        np.testing.assert_allclose(actual, expected, rtol=2e-12, atol=1e-13)
    targets = [np.empty(row.size, np.float32) for row in full]
    assert reader.read_physical(out=targets) is targets
    for target, row in zip(targets, full, strict=True):
        np.testing.assert_array_equal(target, row.astype(np.float32))
    np.testing.assert_array_equal(
        reader.read_physical(0, TimeRange(0, 1)), full[0][:32]
    )
    rejects(reader.read_physical, 0, as_list=True)
    rejects(reader.read_physical, 0, out=targets[0][:1])
    rejects(reader.read_physical, out=[targets[0]])
    rejects(reader.read_physical, out=[targets[0], full[1]])
    rejects(reader.read_physical, out=targets, dtype=np.float64)
    for interval in (None, TimeRange(0, 2), SampleRange(0, 64)):
        buf = np.full(64, 123, np.float64)
        rejects(reader.read_physical, [0, 0], interval, out=[buf, buf])
        rejects(reader.read_physical, [0, 0], interval, out=[buf, buf[:-1]])
        np.testing.assert_array_equal(buf, 123)
    views = [np.empty(4), np.empty(4)]
    assert reader.read_physical([1, 0], SampleRange(1, 5), out=views) is views
    np.testing.assert_array_equal(views[0], full[1][1:5])

    for start, stop in [
        (-1, 0),
        (1e-10, 0),
        (float("nan"), 1),
        (0, float("inf")),
        (0, 1e10),
    ]:
        rejects(TimeRange, start, stop)
    for ctor in (TimeRange, TimeRange.from_ns):
        for bounds in ((-1, 0), (3, 2)):
            with np.testing.assert_raises(ValueError):
                ctor(*bounds)
    rejects(reader.read_physical, ["channel1"], 0, 1)
    with np.testing.assert_raises_regex(RuntimeError, "not found.*no-such-channel"):
        reader.read_physical(["channel1", "no-such-channel"], TimeRange(0, 1))

    # Public keyword arguments carry explicit nanosecond units.
    keyword_window = reader.read_physical(
        channels=[0], range=TimeRange.from_ns(1, 31250001)
    )
    np.testing.assert_allclose(
        keyword_window[0], expected_physical[0][1:2], rtol=2e-12, atol=1e-13
    )
    for channel in [-1, 2]:
        rejects(reader.sample_rate, channel)
        rejects(reader.sample_count, channel)
        rejects(reader.read_physical, [channel], TimeRange(0, 1))


def check_window_buffers(reader, expected_physical):
    # Repeated channels retain selection order on a common sample grid.
    for channel in [0, 1]:
        rate = [32, 14][channel]
        rectangular = np.empty((2, rate), dtype=np.float64)
        assert (
            reader.read_physical([channel, channel], TimeRange(0, 1), out=rectangular)
            is rectangular
        )
        np.testing.assert_allclose(
            rectangular,
            np.tile(expected_physical[channel][:rate], (2, 1)),
            rtol=2e-12,
            atol=1e-13,
        )
    empty = np.empty((0, 0), dtype=np.float64)
    assert reader.read_physical([], TimeRange(0, 1), out=empty) is empty

    valid = np.empty((1, 32), dtype=np.float64)
    readonly = valid.copy()
    readonly.flags.writeable = False
    unaligned = np.ndarray(
        (1, 32), dtype=np.float64, buffer=bytearray(32 * 8 + 1), offset=1
    )
    for channels, start, stop, output in [
        ([0, 1], 0, NS_PER_SECOND, np.empty((2, 32))),
        ([0], 0, NS_PER_SECOND, np.empty((2, 32))),
        ([0], 0, NS_PER_SECOND, np.empty((1, 31))),
        ([0], 0, NS_PER_SECOND, np.empty(32)),
        ([0], 0, NS_PER_SECOND, np.empty((1, 32), dtype=np.int32)),
        ([0], 0, NS_PER_SECOND, np.empty((1, 64))[:, ::2]),
        ([0], 0, NS_PER_SECOND, readonly),
        ([0], 0, NS_PER_SECOND, unaligned),
        ([2], 0, NS_PER_SECOND, valid),
        ([-1], 0, NS_PER_SECOND, valid),
    ]:
        rejects(
            reader.read_physical, channels, TimeRange.from_ns(start, stop), out=output
        )


def check_window_matrix(reader):
    for read, dtype in (
        (reader.read_digital, np.int32),
        (reader.read_physical, np.float64),
    ):
        rows = read([1, 1], TimeRange(0, 1), as_list=True)
        assert isinstance(rows, list) and not np.shares_memory(*rows)
        matrix = read([1, 1], TimeRange(0, 1))
        assert isinstance(matrix, np.ndarray) and matrix.shape == (2, 14)
        assert (
            matrix.dtype == dtype
            and matrix.flags.c_contiguous
            and matrix.flags.writeable
        )
        np.testing.assert_array_equal(matrix, rows)

        invalid = len(reader.signals)
        error = "^Signal index out of range$"
        for ids in ([invalid, 1], [1, invalid], [0, 1, invalid]):
            out = np.empty((len(ids), 1), dtype=dtype)
            for kwargs in ({}, {"as_list": True}, {"out": out}):
                with np.testing.assert_raises_regex(RuntimeError, error):
                    read(ids, TimeRange.from_ns(0, 1), **kwargs)

        out = np.empty_like(matrix)
        assert read(["channel1", "channel1"], TimeRange(0, 1), out=out) is out
        np.testing.assert_array_equal(out, rows)
        assert read([1], TimeRange(0, 0)).shape == (1, 0)
        assert read([], TimeRange(0, 0)).shape == (0, 0)
        assert read([], TimeRange(0, 0), as_list=True) == []
        # Even windows containing one sample per channel require a common grid.
        with np.testing.assert_raises_regex(ValueError, "as_list=True"):
            read([0, 1], TimeRange.from_ns(0, 1))
        for stop, columns in [(1, 1), (0, 0)]:
            mixed = np.full((3, columns), 42, dtype=dtype)
            rejects(read, [1, 0, 1], TimeRange.from_ns(0, stop), out=mixed)
            np.testing.assert_array_equal(mixed, 42)
        rejects(read, [1, 1], TimeRange(0, 1), as_list=True, out=out)
        rejects(read, [1, 1], TimeRange(0, 1), out=out[:, :-1])
        rejects(read, [1, 1], TimeRange(0, 1), out=out[:1])
        rejects(read, [1, 1], TimeRange(0, 1), out=out.astype(np.uint16))
        out.flags.writeable = False
        rejects(read, [1, 1], TimeRange(0, 1), out=out)

    out = np.empty((1, 14), dtype=np.float32)
    assert reader.read_physical([1], TimeRange(0, 1), out=out) is out
    np.testing.assert_array_equal(
        out, reader.read_physical([1], TimeRange(0, 1), dtype="float32")
    )
    rejects(reader.read_physical, [1], TimeRange(0, 1), dtype="float64", out=out)


def check_digital_dtype(reader, is_edf):
    read = reader.read_digital
    for unsupported in (
        np.float32,
        np.uint16,
        np.int64,
        np.dtype("i2").newbyteorder("S"),
    ):
        rejects(read, 0, dtype=unsupported)
    target = np.full(4, 123, dtype=np.int16)
    if not is_edf:
        for channels, window in (
            (0, None),
            ([0], TimeRange(0, 0)),
            ([], SampleRange()),
        ):
            with np.testing.assert_raises_regex(RuntimeError, "BDF.*int32"):
                read(channels, window, dtype=np.int16)
        rejects(read, 0, SampleRange(), out=target)
        rejects(read, [0], SampleRange(0, 4), out=[target])
        np.testing.assert_array_equal(target, 123)
        return

    reference = read(0)
    assert reference.dtype == np.int32
    values = read("channel0", dtype=np.int16)
    assert values.dtype == np.int16 and values.flags.owndata
    np.testing.assert_array_equal(values, reference)
    np.testing.assert_array_equal(read(0, dtype=np.int32), reference)
    narrow = read([0, 0], SampleRange(15, 19), dtype=np.dtype("int16"))
    assert narrow.dtype == np.int16
    np.testing.assert_array_equal(narrow, np.tile(reference[15:19], (2, 1)))
    matrix = np.empty_like(narrow)
    assert read([0, 0], SampleRange(15, 19), out=matrix) is matrix
    np.testing.assert_array_equal(matrix, narrow)
    for interval in (None, TimeRange(0, 1), SampleRange(26, 40)):
        rows = read(range=interval, dtype="int16", as_list=True)
        assert all(row.dtype == np.int16 for row in rows)
        targets = [np.empty_like(row) for row in rows]
        assert read(range=interval, out=targets) is targets
        for i, row in enumerate(rows):
            np.testing.assert_array_equal(row, read(i, interval))
            np.testing.assert_array_equal(row, targets[i])
    rejects(read, 0, SampleRange(), dtype=np.int32, out=target)
    rejects(read, [0, 1], SampleRange(0, 4), out=[target, np.empty(4, np.int32)])
    rejects(read, [0, 0], SampleRange(0, 4), out=[target, target])
    np.testing.assert_array_equal(target, 123)
    prefix = read(0, SampleRange(len(reference) - 2), out=target)
    assert np.shares_memory(prefix, target)
    np.testing.assert_array_equal(prefix, reference[-2:])
    np.testing.assert_array_equal(target[2:], 123)


def raw_annotations(annotations):
    return [(a.onset_ns, a.duration_ns, a.text_bytes) for a in annotations]


def check_file(path, **reader_options):
    reader = fastbdf.Reader(str(path), **reader_options)
    header = reader.header
    assert header.format == getattr(fastbdf.Format, path.stem)
    assert header.start == datetime(2000, 1, 1)
    assert header.subsecond_ns == 0
    assert (header.record_duration_ns, header.record_count) == (500_000_000, 4)
    assert not header.discontinuous

    with path.open("rb") as stream:
        stream.seek(8)
        assert header.patient == stream.read(80).decode("ascii").strip()
        assert header.recording == stream.read(80).decode("ascii").strip()

    signals = reader.signals
    assert isinstance(signals, tuple)
    assert [s.label for s in signals] == ["channel0", "channel1"]
    assert [s.unit for s in signals] == ["uV", "V"]

    annotations = reader.annotations
    assert raw_annotations(annotations) == (
        [(250000000, 125000000, "event α".encode()), (1250000000, None, b"end")]
        if "plus" in path.stem
        else []
    )

    minimum = -8388608 if path.suffix == ".bdf" else -32768
    expected_physical = check_channel_samples(reader, path, signals, minimum)

    ids = [1, 0, 1]
    check_digital_windows(reader, ids)
    check_physical_windows(reader, ids, expected_physical)
    check_window_buffers(reader, expected_physical)
    check_window_matrix(reader)
    check_digital_dtype(reader, path.suffix == ".edf")

    retained = reader.read_physical(ids, TimeRange.from_ns(0, 2000000000), as_list=True)
    digital_view = reader.read_digital([0], TimeRange.from_ns(0, NS_PER_SECOND))[0][::2]
    digital_samples = reader.read_digital(0, SampleRange(0, 2))[::2]
    expected_digital_samples = digital_samples.copy()
    float_view = reader.read_physical(
        [0], TimeRange.from_ns(0, NS_PER_SECOND), dtype=np.float32
    )[0][::2]
    retained_signal = reader.read_physical("channel1")
    reader.close()
    reader.close()  # Closing twice is harmless.

    rejects(reader.sample_count, 0)
    rejects(reader.sample_rate, 0)
    rejects(reader.read_digital, "channel0")
    rejects(reader.read_physical, 0)
    rejects(getattr, reader, "signals")
    rejects(getattr, reader, "header")
    rejects(getattr, reader, "annotations")
    rejects(reader.read_physical, 0, out=np.empty(1))
    rejects(reader.read_physical, [0], TimeRange(0, 1))
    rejects(reader.read_physical, ["channel0"], TimeRange(0, 1))
    rejects(reader.read_physical, [0], TimeRange(0, 1), out=np.empty((1, 32)))

    del reader
    gc.collect()
    np.testing.assert_array_equal(digital_samples, expected_digital_samples)
    np.testing.assert_allclose(
        retained_signal, expected_physical[1], rtol=2e-12, atol=1e-13
    )

    assert [s.label for s in header.signals] == ["channel0", "channel1"]
    header.patient_name = "changed"
    assert header.patient_name == "changed"
    with np.testing.assert_raises(AttributeError):
        header.record_count = 0
    assert [s.label for s in signals] == ["channel0", "channel1"]
    assert signals[0].digital_min == minimum
    assert raw_annotations(annotations) == (
        [(250000000, 125000000, "event α".encode()), (1250000000, None, b"end")]
        if "plus" in path.stem
        else []
    )

    for channel, output in zip(ids, retained):
        np.testing.assert_allclose(
            output, expected_physical[channel], rtol=2e-12, atol=1e-13
        )
    assert not np.shares_memory(retained[0], retained[2])
    retained[0][0] = 999
    assert retained[2][0] == expected_physical[1][0]
    for view, dtype in (
        (digital_view, np.int32),
        (digital_samples, np.int32),
        (float_view, np.float32),
    ):
        assert view.dtype == dtype and view.flags.aligned and view.flags.writeable
        view[0] = 42
        assert view[0] == 42
    print(f"PASS Python binding: {path.name}")


def check_write(root):
    start = datetime(2024, 1, 2, 3, 4, 5, 125000)
    codes = np.arange(32, dtype=np.int32).reshape(16, 2).T
    codes.flags.writeable = False
    annotations = [
        (0.125, "开始" * 5),
        fastbdf.Annotation(onset_s=0.5, text="middle", duration_s=0.25),
        (1, 0, "end"),
    ]
    for ext, fmt in [
        ("EDF", fastbdf.Format.edf_plus),
        ("bdf", fastbdf.Format.bdf_plus),
    ]:
        path = root / f"one-shot.{ext}"
        fastbdf.write(
            path, codes, sample_rate_hz=8, annotations=annotations, start=start
        )
        with fastbdf.Reader(path) as reader:
            assert reader.header.format == fmt and reader.header.start == start
            assert reader.header.record_duration_ns == NS_PER_SECOND
            assert reader.header.record_count == 2
            assert reader.sample_rate(0) == 8
            assert reader.annotations == [
                fastbdf.Annotation(onset_s=0.125, text="开始" * 5),
                annotations[1],
                fastbdf.Annotation(onset_s=1, text="end", duration_s=0),
            ]
            for i, name in enumerate(["Ch1", "Ch2"]):
                np.testing.assert_array_equal(reader.read_digital(name), codes[i])

            copy = path.with_stem("copy")
            fastbdf.write(copy, codes, sample_rate_hz=8, annotations=reader.annotations)
            with fastbdf.Reader(copy) as copied:
                assert copied.annotations == reader.annotations

        fastbdf.write(path, np.arange(10, dtype=np.int16), sample_rate_hz=2.5)
        with fastbdf.Reader(path) as reader:
            assert reader.header.record_duration_ns == 2 * NS_PER_SECOND
            assert reader.header.record_count == 2
            assert reader.sample_rate(0) == 2.5

        for dtype in (np.float32, np.float64):
            values = np.array(
                [
                    [-123.123456, 0.0, 1.25, 100.100001],
                    [-2.1e-6, 1.8e-6, 1e-6, 0.0],
                    [0.0] * 4,
                    [3.5] * 4,
                    [-3.5] * 4,
                ],
                dtype=dtype,
            )
            labels = ["A", "B", "C", "D", "E"]
            fastbdf.write(path, values, labels=labels, unit="uV", sample_rate_hz=4)
            with fastbdf.Reader(path) as reader:
                assert reader.header.record_duration_ns == NS_PER_SECOND
                for label, signal, row in zip(
                    labels, reader.signals, values, strict=True
                ):
                    assert signal.unit == "uV"
                    assert (
                        signal.physical_min
                        <= float(row.min())
                        <= float(row.max())
                        <= signal.physical_max
                    )
                    step = (signal.physical_max - signal.physical_min) / (
                        signal.digital_max - signal.digital_min
                    )
                    np.testing.assert_allclose(
                        reader.read_physical(label), row, rtol=0, atol=step * 1.001
                    )

    for fmt in (fastbdf.Format.edf, fastbdf.Format.bdf):
        path = root / "explicit.dat"
        fastbdf.write(path, codes[0], sample_rate_hz=4, format=fmt)
        with fastbdf.Reader(path) as reader:
            assert reader.header.format == fmt
            np.testing.assert_array_equal(reader.read_digital(0), codes[0])


def check_write_validation(path):
    path.write_bytes(b"existing data")
    data = np.arange(4, dtype=np.int32)

    def invalid(values=data, hz=4, **kwargs):
        rejects(fastbdf.write, path, values, sample_rate_hz=hz, **kwargs)
        assert path.read_bytes() == b"existing data"

    for hz in (0, -1, 1e80, float("nan"), float("inf")):
        invalid(hz=hz)
    # The helper follows Writer's defaults even when a shorter record would fit.
    invalid(data, hz=8)
    invalid(data, hz=2.5)
    invalid(annotations=[(0, "x" * 120)])
    invalid(annotations=[(0, "x" * 60), (0.5, "y" * 60)])
    for values in (
        data[:0],
        data.reshape(1, 1, 4),
        np.empty((0, 4)),
        np.empty((4, 0)),
        np.zeros((9999, 1), dtype=np.int16),
        data.astype(np.uint32),
        np.array([0, 0, 0, np.nan]),
        np.array([0, np.inf]),
        np.array([32768], dtype=np.int32),
    ):
        invalid(values)
    invalid(events=[(0, "old keyword")])
    invalid(annotations=[(500_000_000, None, b"wrong units")])
    invalid(labels=[])
    invalid(labels=["this label is longer than sixteen bytes"])
    invalid(start=datetime(1984, 1, 1))
    invalid(format=fastbdf.Format.edf, annotations=[(0, "unsupported")])
    invalid(annotations=[(0, "bad\x00text")])
    invalid(annotations=[(1, -0.1, "bad duration")])
    invalid(annotations=[(float("nan"), "bad onset")])
    invalid(
        annotations=[(9_223_372_036.8, "overflow")],
        start=datetime(2024, 1, 1, 0, 0, 0, 500000),
    )
    unknown = path.with_suffix(".unknown")
    rejects(fastbdf.write, unknown, data, sample_rate_hz=4)
    assert not unknown.exists()


def check_anonymize(path, metadata):
    destination = path.with_name("匿名.edf")
    original = path.read_bytes()
    rejects(fastbdf.anonymize, path)
    rejects(fastbdf.anonymize, path, True)
    rejects(fastbdf.anonymize, path, inplace=False)
    rejects(fastbdf.anonymize, path, inplace=1)
    rejects(fastbdf.anonymize, path, destination, inplace=True)
    assert not destination.exists()
    assert fastbdf.anonymize(str(path), destination) is None
    assert path.read_bytes() == original
    result = destination.read_bytes()
    assert result[:8] == original[:8] and result[184:] == original[184:]
    assert result[8:88] == b"X X X X".ljust(80)
    assert result[88:168] == b"Startdate 01-JAN-2000 X X X".ljust(80)
    assert result[168:184] == b"01.01.0000.00.00"
    with fastbdf.Reader(destination) as reader:
        header = reader.header
        assert all(getattr(header, field) == "" for field in metadata)
        assert header.start == datetime(2000, 1, 1, microsecond=123456)
        assert header.subsecond_ns == 123456789
        assert raw_annotations(reader.annotations) == [(0, 0, b"zero")]
    assert fastbdf.anonymize(path, inplace=True) is None
    assert path.read_bytes() == result
    path.write_bytes(b"not a recording")
    rejects(fastbdf.anonymize, path, inplace=True)
    assert path.read_bytes() == b"not a recording"


def check_writer(path):
    default = fastbdf.Signal("default", sample_rate_hz=2)
    assert default.digital_min is None and default.digital_max is None
    signals = [
        fastbdf.Signal(
            name,
            sample_rate_hz=2,
            physical_range=(-100, 100),
            digital_range=(-100, 100),
            transducer="AgAgCl",
            prefilter="HP:0.1Hz",
        )
        for name in ("left", "right")
    ]
    start = datetime(2004, 3, 2, 12, 34, 56, 123456)
    info = fastbdf.RecordingInfo(signals, format=fastbdf.Format.edf_plus, start=start)
    assert info.subsecond_ns == 123456000
    info.subsecond_ns += 789
    metadata = {
        "patient_code": "P1",
        "patient_name": "Test Patient",
        "sex": "F",
        "birthdate": "1980-07-15",
        "patient_additional": "test patient info",
        "admin_code": "session",
        "technician": "Test Operator",
        "equipment": "EEG",
        "recording_additional": "test recording info",
    }
    for field, value in metadata.items():
        setattr(info, field, value)
    matrix = np.array([[-100, 10], [15, 100]], dtype=np.int16)
    matrix.flags.writeable = False
    with fastbdf.Writer(path, info) as writer:
        for invalid in (
            matrix.reshape(4, 1),
            matrix.reshape(1, 2, 2),
            matrix.T,
            matrix.astype(np.int64),
            matrix.astype(">i2"),
            np.ndarray((2, 2), dtype=np.float32, buffer=bytearray(17), offset=1),
        ):
            rejects(writer.write_digital_record, invalid)
        rejects(writer.write_digital, matrix[0], channel=1)
        writer.write_digital_record(matrix)
        writer.write_physical_record(matrix.astype(np.float32))
        writer.write_physical(matrix[0].astype(np.float64))
        writer.write_digital(matrix[1].astype(np.int32))
        writer.write_packed_record(
            np.frombuffer(matrix.astype("<i2").tobytes(), np.uint8)
        )
        writer.add_annotation(onset_ns=0, text=b"zero", duration_ns=0)
        writer.flush()
        assert writer.records_written == 4 and not writer.closed
    assert writer.closed and writer.records_written == 4
    writer.close()
    rejects(writer.__enter__)
    rejects(writer.write_digital_record, matrix)
    with path.open("rb") as stream:
        stream.seek(168)
        assert stream.read(16) == b"02.03.0412.34.56"
    with fastbdf.Reader(path) as reader:
        header = reader.header
        assert header.start == start and header.subsecond_ns == 123456789
        for signal in (header.signals[0], reader.signals[1]):
            assert (signal.transducer, signal.prefilter) == ("AgAgCl", "HP:0.1Hz")
            with np.testing.assert_raises(AttributeError):
                signal.prefilter = "new value"
        assert all(getattr(header, field) == value for field, value in metadata.items())
        assert raw_annotations(reader.annotations) == [(0, 0, b"zero")]
        output = np.empty(8, dtype=np.int32)
        for channel, values in enumerate(matrix):
            assert reader.read_digital(channel, out=output) is output
            np.testing.assert_array_equal(output, np.tile(values, 4))
    check_anonymize(path, metadata)
    with (
        np.testing.assert_raises_regex(RuntimeError, "partially written"),
        fastbdf.Writer(path, info) as partial,
    ):
        partial.write_digital(matrix[0])
    assert partial.closed
    assert path.read_bytes()[236:244] == b"-1      "
    explicit = fastbdf.Writer(path, info)
    explicit.write_digital(matrix[0])
    with np.testing.assert_raises_regex(RuntimeError, "partially written"):
        explicit.close()
    assert not explicit.closed
    explicit.write_digital(matrix[1])
    explicit.close()
    assert explicit.closed
    assert path.read_bytes()[236:244] == b"1       "
    with (
        np.testing.assert_raises_regex(KeyError, "body error"),
        fastbdf.Writer(path, info) as interrupted,
    ):
        interrupted.write_digital_record(matrix)
        interrupted.add_annotation(onset_ns=0, text=b"pending event")
        raise KeyError("body error")
    assert interrupted.closed
    interrupted.close()
    with fastbdf.Reader(path) as reader:
        assert reader.header.declared_record_count == 1
        assert raw_annotations(reader.annotations) == [(0, None, b"pending event")]
    rejects(interrupted.write_digital, matrix[1])
    with (
        np.testing.assert_raises_regex(KeyError, "body error"),
        fastbdf.Writer(path, info) as incomplete,
    ):
        incomplete.write_digital(matrix[0])
        raise KeyError("body error")
    assert incomplete.closed
    assert path.read_bytes()[236:244] == b"-1      "
    path.unlink()


def check_empty_recording(path, file_format):
    info = fastbdf.RecordingInfo(
        [fastbdf.Signal("EEG", sample_rate_hz=4)], format=file_format
    )
    with fastbdf.Writer(path, info) as writer:
        assert writer.info.declared_record_count == -1
        writer.write_digital([np.empty(0, dtype=np.int16)])
    assert writer.closed and writer.records_written == 0
    assert writer.info.declared_record_count == 0
    writer.close()
    with fastbdf.Reader(path) as reader:
        assert reader.header.record_count == reader.header.declared_record_count == 0
        assert reader.header.record_duration_ns == NS_PER_SECOND
        assert reader.read_digital(0).size == 0
        assert reader.annotations == []


def check_live_annotations(path, file_format):
    info = fastbdf.RecordingInfo(
        [fastbdf.Signal("EEG", sample_rate_hz=2)],
        format=file_format,
        start=datetime(2024, 1, 1, microsecond=125000),
    )
    with fastbdf.Writer(path, info) as writer:
        writer.add_annotation(onset_ns=1, text=b"early", duration_ns=0)
        with np.testing.assert_raises_regex(RuntimeError, "complete waveform record"):
            writer.flush()
        writer.write_digital_record(np.array([1, 2], dtype=np.int16))
        writer.flush()
        with fastbdf.Reader(path) as reader:
            assert reader.header.declared_record_count == -1
            assert raw_annotations(reader.annotations) == [(1, 0, b"early")]

        writer.add_annotation(onset_s=0.5, text="刺激", duration_s=0.25)
        writer.flush()
        expected = [(1, 0, b"early"), (500_000_000, 250_000_000, "刺激".encode())]
        with fastbdf.Reader(path) as reader:
            assert raw_annotations(reader.annotations) == expected
        writer.write_digital_record(np.array([3, 4], dtype=np.int32))
        writer.flush()
        writer.flush()
        with fastbdf.Reader(path) as reader:
            assert raw_annotations(reader.annotations) == expected
            np.testing.assert_array_equal(reader.read_digital(0), [1, 2, 3, 4])
    with fastbdf.Reader(path) as reader:
        assert reader.header.declared_record_count == 2
        assert raw_annotations(reader.annotations) == expected


def check_live_refresh(path):
    # The writer exits without finalizing the header, like an interrupted acquisition.
    script = """
import os
import sys
import fastbdf
import numpy as np

info = fastbdf.RecordingInfo(
    [fastbdf.Signal("EEG", sample_rate_hz=250),
     fastbdf.Signal(fastbdf.BDF_STATUS_LABEL, sample_rate_hz=250),
     fastbdf.Signal("Temp", sample_rate_hz=50)],
    format=fastbdf.Format.bdf_plus,
    record_duration_ns=100_000_000,
    start=1_704_067_200_375_000_000,
)
writer = fastbdf.Writer(sys.argv[1], info)
writer.flush()
print("ready", flush=True)
sys.stdin.readline()
for value in (11, 12):
    writer.write_digital([
        np.full(25, value, np.int32),
        np.full(25, -8388544, np.int32),
        np.full(5, value + 10, np.int32),
    ])
    writer.flush()
os._exit(0)
"""
    with subprocess.Popen(
        [sys.executable, "-c", script, str(path)],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        text=True,
    ) as writer:
        try:
            assert writer.stdout.readline().strip() == "ready"
            with fastbdf.Reader(path) as reader:
                snapshot = reader.header
                assert snapshot.record_count == 0 and snapshot.subsecond_ns == 0
                assert reader.refresh() == 0
                writer.communicate(input="write\n", timeout=30)
                assert writer.returncode == 0
                assert reader.sample_count("EEG") == 0
                assert reader.refresh() == 2
                assert reader.refresh() == 0
                assert reader.header.record_count == 2
                assert reader.header.declared_record_count == -1
                assert reader.header.subsecond_ns == 375_000_000
                assert snapshot.record_count == 0 and snapshot.subsecond_ns == 0
                assert reader.header.ignored_tail_bytes == 0
                window = TimeRange(0.1, 0.2)
                eeg, status, temp = reader.read_digital(
                    ["EEG", fastbdf.BDF_STATUS_LABEL, "Temp"], window, as_list=True
                )
                np.testing.assert_array_equal(eeg, np.full(25, 12))
                np.testing.assert_array_equal(status, np.full(25, -8388544))
                np.testing.assert_array_equal(status & 0xFFFF, np.full(25, 64))
                np.testing.assert_array_equal(temp, np.full(5, 22))
                with fastbdf.Reader(path) as reopened:
                    assert reopened.header.start_ns == reader.header.start_ns
            with np.testing.assert_raises_regex(RuntimeError, "Reader is closed"):
                reader.refresh()
        finally:
            if writer.poll() is None:
                writer.kill()
                writer.wait()

    # A fresh mapped reader cannot refresh.
    with fastbdf.Reader(path, mapped=True) as mapped:
        try:
            mapped.refresh()
        except fastbdf.Error as error:
            assert error.code == fastbdf.Errc.invalid_state
        else:
            raise AssertionError("mapped refresh was accepted")


def check_annotation_only(path, file_format):
    info = fastbdf.RecordingInfo([], format=file_format)
    with fastbdf.Writer(path, info) as writer:
        assert writer.record_duration_ns == 0
        writer.add_annotation(onset_ns=NS_PER_SECOND, text=b"mark")
        writer.flush()
        with fastbdf.Reader(path) as reader:
            assert raw_annotations(reader.annotations) == [
                (NS_PER_SECOND, None, b"mark")
            ]
    assert info.record_duration_ns == fastbdf.AUTO_RECORD_DURATION
    with fastbdf.Reader(path) as reader:
        assert reader.header.record_duration_ns == 0
        assert reader.header.record_count == 1
        assert raw_annotations(reader.annotations) == [(NS_PER_SECOND, None, b"mark")]

    info.record_duration_ns = NS_PER_SECOND
    with fastbdf.Writer(path, info) as writer:
        assert writer.record_duration_ns == NS_PER_SECOND
    assert writer.records_written == 1


def check_gap(path, file_format):
    info = fastbdf.RecordingInfo(
        [fastbdf.Signal("EEG", sample_rate_hz=2)],
        format=file_format,
        start=datetime(2024, 1, 1, microsecond=125000),
    )
    with fastbdf.Writer(path, info) as writer:
        writer.write_digital_record(np.array([1, 2], dtype=np.int32))
        writer.write_digital_record(np.array([3, 4], dtype=np.int32))
    # Mark the file discontinuous and move its second record from 1 s to 3 s.
    raw = path.read_bytes()
    assert (
        raw[192:197] in (b"EDF+C", b"BDF+C") and raw.count(b"+1.125\x14\x14\x00") == 1
    )
    path.write_bytes(
        raw[:196]
        + b"D"
        + raw[197:].replace(b"+1.125\x14\x14\x00", b"+3.125\x14\x14\x00")
    )
    copy = path.with_stem("anonymous-gap")
    fastbdf.anonymize(path, copy)
    assert copy.read_bytes()[184:] == path.read_bytes()[184:]
    with fastbdf.Reader(copy) as reader:
        assert reader.header.discontinuous
        assert reader.header.start == datetime(2000, 1, 1, microsecond=125000)
        # Raw TAL times include the subsecond offset. Sample queries start at zero.
        assert reader.record_onsets_ns == [125_000_000, 3_125_000_000]
        assert reader.sample_time(0, 0).seconds == 0
        assert reader.sample_time("EEG", 2).seconds == 3
        assert reader.sample_index_at_or_after("EEG", time_ns=1_000_000_000) == 2
        assert reader.sample_index_at_or_after(0, 3_000_000_000) == 2
        assert reader.sample_index_at_or_after(0, 3_000_000_001) == 3
        assert reader.sample_index_at_or_after(0, 4_000_000_000) == 4
        assert [
            reader.record_start_ns(i) for i in range(reader.header.record_count)
        ] == [0, 3_000_000_000]
        rejects(reader.record_start_ns, 2)
        assert reader.read_digital(["EEG"], TimeRange(1, 3))[0].size == 0
        np.testing.assert_array_equal(
            reader.read_digital(["EEG"], TimeRange(0.5, 3.5))[0], [2, 3]
        )


def check_write_signals(path, file_format):
    # Each half-second record has three fast samples and two slow samples.
    info = fastbdf.RecordingInfo(
        [
            fastbdf.Signal("fast", sample_rate_hz=6),
            fastbdf.Signal(
                "slow", sample_rate_hz=4, physical_range=(0, 1), digital_range=(0, 100)
            ),
        ],
        format=file_format,
        record_duration_ns=500_000_000,
    )
    fast = np.arange(9, dtype=np.int16)
    fast.flags.writeable = False
    slow = np.array([0, 1, 1, 0, 1, 1], dtype=np.float64)
    with fastbdf.Writer(path, info) as writer:
        writer.write_mixed(signals=[fast, slow])
        assert writer.records_written == 3

        invalid_batches = (
            [],
            np.zeros(
                (2, 6), dtype=np.float32
            ),  # Different record counts at the two rates.
            [fast],
            [fast, slow, slow],
            [fast, slow[:-1]],  # Incomplete last record.
            [fast, slow[:-2]],  # Complete records, different counts.
            [fast, slow.reshape(2, 3)],
            [fast, slow.astype(np.int64)],
            [fast.astype(np.uint32), slow.astype(np.uint32)],
            [fast.astype(np.float16), slow.astype(np.float16)],
            [fast.astype(np.float32), slow.astype(np.uint32)],
            [fast, slow.astype(">f8")],
            [fast, np.zeros(12)[::2]],
            [fast, np.ndarray((6,), dtype=np.float64, buffer=bytearray(49), offset=1)],
            [fast, np.ndarray((6,), dtype=np.int16, buffer=bytearray(13), offset=1)],
            [fast, np.array([0, 1, 0, 1, 0, np.nan])],
            [fast[:0], slow],
        )
        for batch in invalid_batches:
            rejects(writer.write_mixed, batch)
            assert writer.records_written == 3
        writer.write_mixed([fast[:0], slow[:0]])
        assert writer.records_written == 3

        writer.write_digital(fast[:3])
        rejects(writer.write_mixed, [fast, slow])
        rejects(writer.write_mixed, [fast[:0], slow[:0]])
        writer.write_physical(slow[:2])
        writer.write_mixed((fast.astype(np.int32), slow.astype(np.float32)))
        assert writer.records_written == 7
    rejects(writer.write_mixed, [fast[:0], slow[:0]])

    with fastbdf.Reader(path) as reader:
        plus = file_format in (fastbdf.Format.edf_plus, fastbdf.Format.bdf_plus)
        assert reader.header.subsecond_ns == (info.subsecond_ns if plus else 0)
        for i, expected in enumerate(
            (
                np.concatenate((fast, fast[:3], fast)),
                100 * np.concatenate((slow, slow[:2], slow)),
            )
        ):
            actual = np.empty(reader.sample_count(i), dtype=np.int32)
            assert reader.read_digital(i, out=actual) is actual
            np.testing.assert_array_equal(actual, expected)


def check_homogeneous_signals(path, file_format):
    info = fastbdf.RecordingInfo(
        [
            fastbdf.Signal("fast", sample_rate_hz=3),
            fastbdf.Signal("slow", sample_rate_hz=1),
        ],
        format=file_format,
    )
    reference = path.with_suffix(".reference")
    with (
        fastbdf.Writer(path, info) as writer,
        fastbdf.Writer(reference, info) as single,
    ):
        for dtype in (np.int16, np.int32, np.float32, np.float64):
            fast = np.array([-1, 0, 1, 0, -1, 1], dtype=dtype)
            slow = np.array([1, -1], dtype=dtype)
            digital = np.issubdtype(dtype, np.integer)
            write = writer.write_digital if digital else writer.write_physical
            write_row = single.write_digital if digital else single.write_physical
            fast.flags.writeable = False
            rejects(write, [fast, slow[:1]])
            assert writer.records_written == single.records_written
            write([fast, slow])
            for i in range(2):
                write_row(fast[3 * i : 3 * (i + 1)])
                write_row(slow[i : i + 1])
        assert writer.records_written == 8
    assert path.read_bytes() == reference.read_bytes()


def check_signal_matrix(path, file_format):
    info = fastbdf.RecordingInfo(
        [
            fastbdf.Signal("left", sample_rate_hz=3),
            fastbdf.Signal("right", sample_rate_hz=3),
        ],
        format=file_format,
    )
    reference = path.with_suffix(".reference")
    with (
        fastbdf.Writer(path, info) as writer,
        fastbdf.Writer(reference, info) as by_row,
    ):
        codes = np.zeros((2, 3), dtype=np.int16)
        physical = codes.astype(np.float32)
        rejects(writer.write_physical, codes)
        rejects(writer.write_digital, codes, channel=0)
        rejects(writer.write_digital, physical)
        rejects(writer.write_digital, [codes[0], physical[1]])
        rejects(writer.write_physical, [physical[0], codes[1]])
        rejects(writer.write_physical_record, codes)
        rejects(writer.write_digital_record, physical)
        rejects(writer.write_digital, physical[0])
        rejects(writer.write_physical, codes[0])
        assert writer.records_written == 0
        writer.write_physical(np.empty((2, 0), dtype=np.float32))
        for invalid in (
            np.zeros((1, 6), dtype=np.float32),
            np.zeros((2, 5), dtype=np.float32),
            np.zeros((2, 6), dtype=np.uint32),
            np.zeros((2, 12), dtype=np.float32)[:, ::2],
            np.ndarray((2, 6), dtype=np.float32, buffer=bytearray(49), offset=1),
            np.array([[0, 1, 0, 1, 0, 1], [0, 1, 0, 1, 0, np.nan]]),
        ):
            rejects(writer.write_physical, invalid)
            assert writer.records_written == 0

        for dtype in (np.int16, np.int32, np.float32, np.float64):
            matrix = np.array([[-1, 0, 1, 0, -1, 1], [1, 0, -1, 1, 0, 0]], dtype=dtype)
            matrix.flags.writeable = False
            digital = np.issubdtype(dtype, np.integer)
            write = writer.write_digital if digital else writer.write_physical
            write_row = by_row.write_digital if digital else by_row.write_physical
            write(matrix)
            write_row(list(matrix))
        assert writer.records_written == 8
    assert path.read_bytes() == reference.read_bytes()


def check_non_finite_policy(path, file_format):
    # Five samples exercise a SIMD block and a scalar tail. The reversed,
    # oversized range also exercises the fallback calibration path.
    for physical_range in [(-100, 100), (1e308, -1e308)]:
        signal = fastbdf.Signal(
            "x",
            sample_rate_hz=5,
            physical_range=physical_range,
            digital_range=(-100, 100),
        )
        info = fastbdf.RecordingInfo([signal], format=file_format)
        data = np.array([np.nan, np.inf, 0, -np.inf, np.nan])
        with fastbdf.Writer(path, info) as writer:
            rejects(writer.write_physical, data)
            rejects(writer.write_physical_record, data)
            rejects(writer.write_physical, [data])
            assert writer.records_written == 0
            writer.write_physical_record(np.zeros_like(data))
        with fastbdf.Writer(
            path, info, non_finite=fastbdf.NonFinitePolicy.reject
        ) as writer:
            rejects(writer.write_physical_record, data)
            writer.write_physical_record(np.zeros_like(data))
        original = path.read_bytes()
        rejects(fastbdf.Writer, path, info, non_finite="clamp")
        rejects(fastbdf.Writer, path, info, non_finite=fastbdf.AnnotationPosition.end)
        assert path.read_bytes() == original
        with fastbdf.Writer(
            path, info, non_finite=fastbdf.NonFinitePolicy.clamp
        ) as writer:
            rejects(writer.write_physical_record, data[:-1])
            writer.write_physical(data.astype(np.float32))
            writer.write_physical_record(data)
            writer.write_physical([data])
        with fastbdf.Reader(path) as reader:
            expected = np.array([-100, 100, 0, -100, -100])
            if physical_range[0] > physical_range[1]:
                expected = -expected
            np.testing.assert_array_equal(reader.read_digital(0), np.tile(expected, 3))


def check_default_annotation_mode(path, file_format):
    fastbdf.write(
        path,
        np.array([42], np.int32),
        sample_rate_hz=1,
        format=file_format,
        start=1_704_067_200_000_000_000,
        annotations=[(0, "marker")],
    )
    # Corrupt just the event onset, preserving the record's timekeeping TAL.
    data = path.read_bytes()
    onset = data.index(b"+0\x14marker")
    path.write_bytes(data[:onset] + b"?" + data[onset + 1 :])
    with fastbdf.Reader(path) as reader:
        assert reader.read_digital(0).item() == 42
        with np.testing.assert_raises_regex(RuntimeError, "annotation onset"):
            _ = reader.annotations
    with np.testing.assert_raises_regex(RuntimeError, "annotation onset"):
        fastbdf.Reader(path, annotation_mode=fastbdf.AnnotationMode.all)


def check_long_annotation(path, file_format):
    # The timekeeping TAL and event framing use five bytes each.
    info = fastbdf.RecordingInfo(
        [fastbdf.Signal("EEG", sample_rate_hz=1)],
        format=file_format,
        start=1_704_067_200_000_000_000,
    )
    record = np.zeros(1, dtype=np.int32)
    text = "开始" * 18 + "\n!"
    assert len(text.encode()) == 110
    with fastbdf.Writer(path, info) as writer:
        writer.write_digital_record(record)
        writer.add_annotation(onset_s=0, text=text)
    with fastbdf.Reader(path) as reader:
        assert reader.annotations == [fastbdf.Annotation(onset_s=0, text=text)]

    # One extra byte exhausts the record. A larger event exceeds the channel on its own.
    for extra in ("!", "中文注释"):
        with (
            np.testing.assert_raises_regex(
                RuntimeError, "increase annotation_bytes_per_signal.*120 bytes"
            ),
            fastbdf.Writer(path, info) as writer,
        ):
            writer.write_digital_record(record)
            writer.add_annotation(onset_s=0, text=text + extra)
    with fastbdf.Writer(path, info, annotation_bytes_per_signal=240) as writer:
        writer.write_digital_record(record)
        writer.add_annotation(onset_s=0, text=text + "中文注释")
    with fastbdf.Reader(path) as reader:
        assert reader.annotations == [
            fastbdf.Annotation(onset_s=0, text=text + "中文注释")
        ]

    text = "开始" * 88 + "\n!"
    encoded = text.encode("utf-8")
    assert len(encoded) == 530
    with fastbdf.Writer(path, info, annotation_bytes_per_signal=540) as writer:
        writer.write_digital_record(record)
        writer.add_annotation(onset_ns=0, text=text)
    with fastbdf.Reader(path) as reader:
        assert raw_annotations(reader.annotations) == [(0, None, encoded)]
    with (
        np.testing.assert_raises_regex(RuntimeError, "capacity"),
        fastbdf.Writer(path, info, annotation_bytes_per_signal=540) as writer,
    ):
        writer.write_digital_record(record)
        writer.add_annotation(onset_ns=0, text=text + "!")


def check_rates_and_annotations(path, file_format):
    rate = fastbdf.Signal(
        "EEG", sample_rate_hz=2.5, unit="uV", physical_range=(-80, 80)
    )
    temp = fastbdf.Signal("Temp", sample_rate_hz=1)
    assert rate.sample_rate_hz == 2.5
    assert rate.samples_per_record == 0
    with np.testing.assert_raises(AttributeError):
        rate.samples_per_record = 5
    info = fastbdf.RecordingInfo([rate, temp], format=file_format)
    assert info.record_duration_ns == fastbdf.AUTO_RECORD_DURATION
    for duration, expected_samples in ((2, 5), (4, 10)):
        if duration == 4:
            info.record_duration_ns = 4 * NS_PER_SECOND
        text = "刺激开始" * 6
        with fastbdf.Writer(path, info, annotation_bytes_per_signal=240) as writer:
            layout = writer.info
            assert type(layout) is fastbdf.RecordingInfo
            assert layout.record_duration_ns == writer.record_duration_ns
            assert layout.signals[0].samples_per_record == expected_samples
            assert info.signals[0].samples_per_record == 0
            assert writer.record_duration_ns == duration * NS_PER_SECOND
            assert [s.samples_per_record for s in writer.signals] == [
                expected_samples,
                duration,
            ]
            assert [s.sample_rate_hz for s in writer.signals] == [2.5, 1]
            writer.write_digital_record(
                np.arange(expected_samples + duration, dtype=np.int32)
            )
            for invalid in (float("inf"), float("-inf"), float("nan"), 1e10, -1e10):
                rejects(writer.add_annotation, onset_s=invalid, text="bad onset")
                rejects(
                    writer.add_annotation,
                    onset_s=0,
                    text="bad duration",
                    duration_s=invalid,
                )
            rejects(
                writer.add_annotation,
                onset_s=0,
                text="bad duration",
                duration_s=-0.1e-9,
            )
            rejects(writer.add_annotation, onset_s=0, text=b"bytes")
            rejects(writer.add_annotation, onset_s=0, text="invalid\x00text")
            # A positional onset in 0.1.0 was measured in nanoseconds.
            with np.testing.assert_raises(TypeError):
                writer.add_annotation(500_000_000, "old units")
            writer.add_annotation(onset_s=-0.125, text=text, duration_s=0.25)
            writer.add_annotation(onset_s=0.6e-9, text="instant", duration_s=0)
            writer.add_annotation(onset_ns=500_000_000, text=b"legacy")
        with fastbdf.Reader(path, fastbdf.AnnotationMode.lazy) as reader:
            header = reader.header
            assert type(header) is fastbdf.RecordingInfo
            sig = reader.signals[0]
            assert type(sig) is fastbdf.Signal
            assert sig.sample_rate_hz == 2.5
            assert reader.header.record_duration_ns == duration * NS_PER_SECOND
            assert (
                sig.samples_per_record,
                sig.unit,
                sig.physical_min,
                sig.physical_max,
            ) == (expected_samples, "uV", -80, 80)
            assert reader.sample_rate(0) == 2.5 and reader.sample_rate(1) == 1
            annotations = reader.annotations
        assert isinstance(annotations[0], fastbdf.Annotation)
        assert raw_annotations(annotations) == [
            (-125_000_000, 250_000_000, text.encode()),
            (1, 0, b"instant"),
            (500_000_000, None, b"legacy"),
        ]
        assert [(a.onset_s, a.duration_s, a.text) for a in annotations] == [
            (-0.125, 0.25, text),
            (1e-9, 0.0, "instant"),
            (0.5, None, "legacy"),
        ]
        rejects(getattr, reader, "annotations")
        assert (layout.record_count, layout.declared_record_count) == (0, -1)
        assert (writer.info.record_count, writer.info.declared_record_count) == (1, 1)
        with fastbdf.Writer(path.with_stem("copy"), header) as copy:
            assert copy.info.record_count == 0
            assert copy.info.start_ns == header.start_ns
            assert copy.signals[0].samples_per_record == expected_samples
            copy.write_digital_record(
                np.zeros(expected_samples + duration, dtype=np.int32)
            )
    # Reusing the last file's signals with a different duration must ignore its old counts.
    changed = fastbdf.RecordingInfo(header.signals, format=file_format)
    with fastbdf.Writer(path.with_stem("changed"), changed) as writer:
        assert [s.samples_per_record for s in writer.signals] == [5, 2]
        assert [s.samples_per_record for s in header.signals] == [10, 4]
        writer.write_digital_record(np.zeros(7, dtype=np.int32))
    for hz in (0, -1, float("nan"), float("inf")):
        rejects(fastbdf.Signal, "bad", sample_rate_hz=hz)
    rejects(fastbdf.Signal, "missing")
    rejects(fastbdf.Signal, "old", 2)
    rejects(fastbdf.Signal, "old", samples_per_record=2)
    rejects(fastbdf.Signal.bdf_status, 2)
    rejects(fastbdf.Signal.bdf_status, samples_per_record=2)
    rejects(fastbdf.Signal.bdf_status, sample_rate_hz=0)
    original = path.read_bytes()
    for duration_ns in (0, -NS_PER_SECOND, NS_PER_SECOND, 1):
        info.record_duration_ns = duration_ns
        rejects(fastbdf.Writer, path, info)
        assert path.read_bytes() == original
    info.record_duration_ns = fastbdf.AUTO_RECORD_DURATION
    with fastbdf.Writer(path, info) as writer:
        assert writer.record_duration_ns == 2 * NS_PER_SECOND
        writer.write_digital_record(np.zeros(7, dtype=np.int32))
    assert info.record_duration_ns == fastbdf.AUTO_RECORD_DURATION
    huge = fastbdf.RecordingInfo(
        [fastbdf.Signal("huge", sample_rate_hz=1e80)], format=file_format
    )
    rejects(fastbdf.Writer, path, huge)
    decimal = fastbdf.Signal("slow", sample_rate_hz=0.07)
    info = fastbdf.RecordingInfo(
        [decimal], format=file_format, record_duration_ns=fastbdf.AUTO_RECORD_DURATION
    )
    with fastbdf.Writer(path, info) as writer:
        assert writer.record_duration_ns == 100 * NS_PER_SECOND
        writer.write_digital_record(np.zeros(7, dtype=np.int32))
    with fastbdf.Reader(path) as reader:
        assert reader.signals[0].samples_per_record == 7


def check_annotation_objects(path, file_format):
    # These offsets differ by one nanosecond but round to the same float.
    ns = 2**53
    marker = fastbdf.Annotation(onset_ns=ns + 1, text=b"\xff", duration_ns=0)
    assert marker.onset_s == fastbdf.Annotation(onset_ns=ns, text="x").onset_s
    assert marker != fastbdf.Annotation(onset_ns=ns, text=b"\xff", duration_ns=0)
    assert marker != fastbdf.Annotation(onset_ns=ns + 1, text=b"\xff")
    assert marker.onset_ns == ns + 1
    with np.testing.assert_raises(AttributeError):
        marker.onset_ns = 0

    info = fastbdf.RecordingInfo(
        [fastbdf.Signal("EEG", sample_rate_hz=1)], format=file_format
    )
    samples = np.array([42], dtype=np.int16)
    with fastbdf.Writer(path, info) as writer:
        for factory in (fastbdf.Annotation, writer.add_annotation):
            rejects(factory, text="missing onset")
            rejects(factory, onset_ns=1, onset_s=1, text="two onsets")
            rejects(factory, onset_s=1, text="mixed", duration_ns=0)
            rejects(factory, onset_ns=1, text="mixed", duration_s=0)
            rejects(factory, onset_ns=1, text="negative", duration_ns=-1)
            rejects(factory, onset_ns=2**63, text="overflow")
            rejects(factory, onset_ns=1, text=123)
            rejects(factory, onset_ns=1, text=b"bad\x14text")
        writer.write_digital_record(samples)
        writer.add_annotation(marker)
    with fastbdf.Reader(path, mapped=True) as reader:
        annotations = reader.annotations
        assert annotations == [marker]
        assert reader.annotations == annotations
    del reader
    (annotation,) = annotations
    assert annotation.onset_ns == ns + 1
    assert annotation.duration_ns == 0
    assert annotation.text_bytes == b"\xff"
    with np.testing.assert_raises(UnicodeDecodeError):
        _ = annotation.text

    fastbdf.write(path, samples, sample_rate_hz=1, annotations=annotations)
    assert annotation.text_bytes == b"\xff"
    with fastbdf.Reader(path) as reader:
        assert reader.annotations == [marker]
    with fastbdf.Writer(path, info) as writer:
        writer.add_annotation(annotation)
        writer.write_digital_record(samples)
    with fastbdf.Reader(path) as reader:
        assert reader.annotations == [marker]


def check_rate_tolerance(path):
    noisy = 200.0000000000002
    info = fastbdf.RecordingInfo(
        [fastbdf.Signal("EEG", sample_rate_hz=noisy)],
        format=fastbdf.Format.edf_plus,
    )
    with fastbdf.Writer(path, info) as writer:
        assert writer.record_duration_ns == NS_PER_SECOND
        assert writer.signals[0].sample_rate_hz == 200
        assert writer.signals[0].samples_per_record == 200
        writer.write_digital_record(np.zeros(200, dtype=np.int32))
    assert info.signals[0].sample_rate_hz == noisy
    info.record_duration_ns = NS_PER_SECOND
    rejects(fastbdf.Writer, path, info)
    with fastbdf.Reader(path) as reader:
        assert reader.sample_rate(0) == 200

    info = fastbdf.RecordingInfo(
        [
            fastbdf.Signal("EEG", sample_rate_hz=30000),
            fastbdf.Signal("Temp", sample_rate_hz=2.5000000000002),
        ],
        format=fastbdf.Format.edf_plus,
    )
    with fastbdf.Writer(path, info) as writer:
        assert writer.record_duration_ns == 2 * NS_PER_SECOND
        assert [s.samples_per_record for s in writer.signals] == [60000, 5]
        writer.write_digital_record(np.zeros(60005, dtype=np.int32))
    info.record_duration_ns = 2 * NS_PER_SECOND
    rejects(fastbdf.Writer, path, info)
    with fastbdf.Reader(path) as reader:
        assert reader.sample_rate(1) == 2.5


def check_large_layout(path):
    info = fastbdf.RecordingInfo(
        [fastbdf.Signal("EEG", sample_rate_hz=6_000_000)],
        format=fastbdf.Format.bdf_plus,
    )
    with fastbdf.Writer(path, info) as writer:
        assert writer.record_duration_ns == NS_PER_SECOND
        samples = np.zeros(6_000_000, dtype=np.int16)
        samples[-1] = 42
        writer.write_digital_record(samples)
    with fastbdf.Reader(path) as reader:
        assert reader.read_digital(0, SampleRange(5_999_999, 6_000_000)).item() == 42
    # The final sample falls in a partial copy block.
    copy = path.with_stem("anonymous-large")
    fastbdf.anonymize(path, copy)
    with fastbdf.Reader(copy) as reader:
        assert reader.read_digital(0, SampleRange(5_999_999, 6_000_000)).item() == 42


def check_signal_config_and_timing(path):
    eeg = fastbdf.Signal("EEG", sample_rate_hz=3, physical_range=(-120, 80))
    assert eeg.physical_range == (-120.0, 80.0)
    assert eeg.digital_range is None
    info = fastbdf.RecordingInfo([eeg], format=fastbdf.Format.edf_plus)
    original = info.signals
    with np.testing.assert_raises(AttributeError):
        original.append(eeg)
    info.add_signal(fastbdf.Signal("TEMP", sample_rate_hz=1, digital_range=(-10, 10)))
    assert len(original) == 1 and original[0].label == "EEG"
    assert [s.label for s in info.signals] == ["EEG", "TEMP"]
    with fastbdf.Writer(path, info) as writer:
        layout = writer.signals
        assert isinstance(layout, tuple)
        assert layout[0].digital_range == (-32768, 32767)
        assert layout[1].digital_range == (-10, 10)
        writer.write_digital_record(np.array([0, 1, 2, 3], dtype=np.int16))
    assert info.signals[0].digital_range is None

    for window in (TimeRange(0.25, 0.5), TimeRange.from_ns(250_000_000, 500_000_000)):
        assert (window.start_s, window.stop_s) == (0.25, 0.5)
        assert (window.start_ns, window.stop_ns) == (250_000_000, 500_000_000)
    with fastbdf.Reader(path) as reader:
        assert reader.record_onsets_ns == []
        assert reader.signals[0].physical_range == eeg.physical_range
        assert reader.header.signals[1].digital_range == (-10, 10)
        t = reader.sample_time("EEG", index=1)
        assert reader.sample_time(1, 0).seconds == 0
        assert reader.sample_index_at_or_after(0, 333_333_333) == 1
        assert reader.sample_index_at_or_after("EEG", 333_333_334) == 2
        assert reader.sample_index_at_or_after("TEMP", 1) == 1
        rejects(reader.sample_index_at_or_after, 0, -1)
        rejects(reader.sample_time, 0, 3)
    assert isinstance(t, fastbdf.SampleTime)
    assert (t.whole_nanoseconds, t.numerator, t.denominator) == (333_333_333, 1, 3)
    assert abs(t.seconds - 1 / 3) < 1e-15


def check_error_codes(path):
    assert issubclass(fastbdf.Error, RuntimeError)
    with np.testing.assert_raises(fastbdf.Error) as missing:
        fastbdf.Reader(path)
    assert missing.exception.code == fastbdf.Errc.io
    path.write_bytes(b"truncated")
    with np.testing.assert_raises(fastbdf.Error) as malformed:
        fastbdf.Reader(path)
    assert malformed.exception.code == fastbdf.Errc.invalid_file
    fastbdf.write(path, np.arange(3, dtype=np.int16), sample_rate_hz=3)
    with fastbdf.Reader(path) as reader:
        with np.testing.assert_raises(fastbdf.Error) as bad_channel:
            reader.sample_time("missing", 0)
        assert bad_channel.exception.code == fastbdf.Errc.invalid_argument
    with np.testing.assert_raises(fastbdf.Error) as closed:
        reader.sample_count(0)
    assert closed.exception.code == fastbdf.Errc.invalid_state


def check_editable_snapshots(path):
    info = fastbdf.RecordingInfo(
        [fastbdf.Signal("EEG", sample_rate_hz=4)],
        format=fastbdf.Format.edf_plus,
        start=datetime(2025, 1, 1),
    )
    info.patient_code = "original"
    with fastbdf.Writer(path, info) as writer:
        layout = writer.info
        layout.patient_code = "from-writer"
        layout.record_duration_ns = NS_PER_SECOND // 2
        assert writer.info.patient_code == info.patient_code == "original"
        assert writer.record_duration_ns == NS_PER_SECOND
        writer.write_digital_record(np.arange(4, dtype=np.int32))

    original = path.read_bytes()
    with fastbdf.Reader(path) as reader:
        header = reader.header
        header.patient_code = "from-reader"
        header.record_duration_ns = NS_PER_SECOND // 2
        assert reader.header.patient_code == "original"
        assert reader.header.record_duration_ns == NS_PER_SECOND
        np.testing.assert_array_equal(reader.read_digital(0), np.arange(4))

    for snapshot in (layout, header):
        snapshot.subsecond_ns = 123_000_000
        with np.testing.assert_raises(AttributeError):
            snapshot.record_count = 0
        with np.testing.assert_raises(AttributeError):
            snapshot.signals[0].samples_per_record = 2
        target = path.with_stem(snapshot.patient_code)
        with fastbdf.Writer(target, snapshot) as copy:
            assert copy.signals[0].samples_per_record == 2
            copy.write_digital_record(np.arange(2, dtype=np.int32))
        with fastbdf.Reader(target) as result:
            assert result.header.patient_code == snapshot.patient_code
            assert result.header.subsecond_ns == 123_000_000
            assert result.header.record_duration_ns == NS_PER_SECOND // 2
    assert path.read_bytes() == original


def check_bdf_status(path, fmt):
    eeg = fastbdf.Signal("Cz", sample_rate_hz=1000, unit="uV")
    status = fastbdf.Signal.bdf_status(sample_rate_hz=1000)
    start_ns = (
        1_704_067_199_999_999_999  # One nanosecond before midnight on 2024-01-01.
    )
    info = fastbdf.RecordingInfo(
        [eeg, status], format=fmt, record_duration_ns=500_000_000, start=start_ns
    )
    samples = np.zeros(1000, dtype=np.int32)
    samples[500:] = -(1 << 23)  # System status bit 23 is set.
    indices = np.arange(5, 1000, 10)
    codes = np.tile([1, 65535], 50)
    samples[indices] |= codes.astype(np.int32)
    with fastbdf.Writer(path, info) as writer:
        writer.write_digital([np.zeros_like(samples), samples])
        if fmt == fastbdf.Format.bdf_plus:
            writer.add_annotation(onset_s=0.5, text="note")

    with fastbdf.Reader(path) as reader:
        expected_start = (
            start_ns if fmt == fastbdf.Format.bdf_plus else start_ns - 999_999_999
        )
        assert reader.header.start_ns == expected_start
        assert fastbdf.BDF_STATUS_LABEL == status.label == "Status"
        assert reader.sample_rate(fastbdf.BDF_STATUS_LABEL) == 1000
        words = reader.read_digital(fastbdf.BDF_STATUS_LABEL)
        np.testing.assert_array_equal(words, samples)
        np.testing.assert_array_equal(words[indices] & 0xFFFF, codes)
        np.testing.assert_array_equal((words[500:] & 0xFF0000) >> 16, 128)
        assert [a.text for a in reader.annotations] == (
            ["note"] if fmt == fastbdf.Format.bdf_plus else []
        )

    with mne.io.read_raw_bdf(path, preload=True, verbose=False) as raw:
        assert raw.get_channel_types(picks=["Status"]) == ["stim"]
        events = mne.find_events(
            raw, stim_channel="Status", mask=0xFFFF, shortest_event=1, verbose=False
        )
        np.testing.assert_array_equal(events[:, 0], indices)
        np.testing.assert_array_equal(events[:, 2], codes)


def check_record_count_policy(path):
    with fastbdf.Reader(path) as reader:
        header = reader.header
        count = header.record_count
        assert header.declared_record_count == count and header.ignored_tail_bytes == 0
        samples = reader.read_digital(0)
        per_record = reader.signals[0].samples_per_record

    for invalid in ("strict", "infer", fastbdf.AnnotationMode.lazy):
        with np.testing.assert_raises(TypeError):
            fastbdf.Reader(path, record_count_policy=invalid)

    original = path.read_bytes()
    record_bytes = (len(original) - int(original[184:192])) // count
    copy = path.with_stem(path.stem + "-record-count")
    for trimmed, actual, tail in ((0, count, 0), (1, count - 1, record_bytes - 1)):
        for declared in (-1, actual - 1, actual, actual + 1):
            raw = bytearray(original[: len(original) - trimmed])
            raw[236:244] = f"{declared:<8}".encode("ascii")
            copy.write_bytes(raw)
            if trimmed or declared not in (-1, actual):
                with np.testing.assert_raises(RuntimeError):
                    fastbdf.Reader(copy)
                with np.testing.assert_raises(RuntimeError):
                    fastbdf.Reader(
                        copy, record_count_policy=fastbdf.RecordCountPolicy.strict
                    )
            else:
                with fastbdf.Reader(
                    copy, record_count_policy=fastbdf.RecordCountPolicy.strict
                ) as reader:
                    assert reader.header.record_count == actual
                    assert reader.header.declared_record_count == declared
            for mapped in (False, True):
                with fastbdf.Reader(
                    copy,
                    record_count_policy=fastbdf.RecordCountPolicy.infer,
                    mapped=mapped,
                ) as reader:
                    inferred = reader.header
                    np.testing.assert_array_equal(
                        reader.read_digital(0), samples[: actual * per_record]
                    )
                assert inferred.declared_record_count == declared
                assert inferred.record_count == actual
                assert inferred.ignored_tail_bytes == tail
            assert copy.read_bytes() == raw


def main():
    executable = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory(prefix="fastbdf-python-") as directory:
        check_write(Path(directory))
        check_write_validation(Path(directory) / "existing.edf")
        check_writer(Path(directory) / "python.edf")
        check_signal_config_and_timing(Path(directory) / "timing.edf")
        check_error_codes(Path(directory) / "errors.edf")
        check_editable_snapshots(Path(directory) / "snapshots.edf")
        check_rate_tolerance(Path(directory) / "rate-tolerance.edf")
        check_large_layout(Path(directory) / "large.bdf")
        check_live_refresh(Path(directory) / "refresh.bdf")
        for fmt in (fastbdf.Format.bdf, fastbdf.Format.bdf_plus):
            check_bdf_status(Path(directory) / "status.bdf", fmt)
        for fmt in (
            fastbdf.Format.edf,
            fastbdf.Format.bdf,
            fastbdf.Format.edf_plus,
            fastbdf.Format.bdf_plus,
        ):
            check_empty_recording(Path(directory) / "empty", fmt)
            check_write_signals(Path(directory) / "signals", fmt)
            check_homogeneous_signals(Path(directory) / "homogeneous", fmt)
            check_signal_matrix(Path(directory) / "matrix", fmt)
            check_non_finite_policy(Path(directory) / "finite-samples", fmt)
        for suffix, file_format in (
            ("edf", fastbdf.Format.edf_plus),
            ("bdf", fastbdf.Format.bdf_plus),
        ):
            check_gap(Path(directory) / f"gap.{suffix}", file_format)
            check_live_annotations(Path(directory) / f"live.{suffix}", file_format)
            check_annotation_objects(Path(directory) / f"objects.{suffix}", file_format)
            check_annotation_only(Path(directory) / f"events.{suffix}", file_format)
            check_default_annotation_mode(
                Path(directory) / f"lazy.{suffix}", file_format
            )
            check_long_annotation(Path(directory) / f"long.{suffix}", file_format)
            check_rates_and_annotations(
                Path(directory) / f"rates.{suffix}", file_format
            )
        subprocess.run([str(executable), "generate", directory], check=True)
        for stem in ["edf", "bdf", "edf_plus", "bdf_plus"]:
            suffix = ".bdf" if stem.startswith("bdf") else ".edf"
            path = Path(directory) / (stem + suffix)
            check_file(path)
            check_file(path, mapped=False)
            check_file(path, mapped=True)
            check_record_count_policy(path)
        with np.testing.assert_raises(TypeError):
            fastbdf.Reader(path, mapped=None)
        duplicate = Path(directory) / "duplicate.edf"
        edfio.Edf(
            [
                edfio.EdfSignal(np.array([0.0, peak]), 2, label="EEG")
                for peak in (1.0, 2.0)
            ]
        ).write(duplicate)
        with fastbdf.Reader(duplicate) as reader:
            with np.testing.assert_raises_regex(RuntimeError, "ambiguous.*EEG.*index"):
                reader.read_digital("EEG")
            assert reader.read_physical(1)[1] > reader.read_physical(0)[1]
            with np.testing.assert_raises_regex(RuntimeError, "ambiguous.*EEG.*index"):
                reader.read_physical(["EEG"], TimeRange(0, 1))
            rows = reader.read_physical([1, 0], TimeRange.from_ns(0, NS_PER_SECOND))
            assert rows[0][1] > rows[1][1]

        # Also consume an independently produced EDF+ fixture (edfio via MNE).
        exported = Path(directory) / "mne_export.edf"
        data = np.array([20e-6 * np.sin(np.arange(64) / 32 * 2 * np.pi)])
        raw = mne.io.RawArray(
            data, mne.create_info(["EEG"], 32, "eeg"), verbose="ERROR"
        )
        mne.export.export_raw(
            exported, raw, fmt="edf", physical_range=(-100, 100), verbose="ERROR"
        )
        reader = fastbdf.Reader(str(exported))
        output = np.empty(64, dtype=np.float64)
        assert reader.read_physical(0, out=output) is output
        np.testing.assert_allclose(
            output * 1e-6, data[0], rtol=0, atol=100e-6 / 32767 + 1e-12
        )
        print("PASS Python binding: MNE/edfio export")
        rejects(fastbdf.Reader, str(Path(directory) / "missing.edf"))


if __name__ == "__main__":
    main()
