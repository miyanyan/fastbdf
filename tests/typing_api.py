"""Static checks for the installed wheel. Run with mypy --strict."""

from datetime import datetime
from pathlib import Path

import fastbdf
import numpy as np
from numpy.typing import NDArray
from typing_extensions import assert_type


def check_anonymize(path: Path) -> None:
    assert_type(fastbdf.anonymize(path, "copy.edf"), None)
    assert_type(fastbdf.anonymize(path, inplace=True), None)


def check_error(error: fastbdf.Error) -> None:
    assert_type(error.code, fastbdf.Errc)


def check_reader(path: Path) -> None:
    assert_type(
        fastbdf.Reader(path, annotation_mode=fastbdf.AnnotationMode.all), fastbdf.Reader
    )
    with fastbdf.Reader(
        path, record_count_policy=fastbdf.RecordCountPolicy.infer
    ) as reader:
        assert_type(reader.refresh(), int)
        assert_type(reader.header, fastbdf.RecordingInfo)
        assert_type(reader.signals, tuple[fastbdf.Signal, ...])
        assert_type(reader.header.signals, tuple[fastbdf.Signal, ...])
        assert_type(reader.signals[0].physical_range, tuple[float, float])
        assert_type(reader.signals[0].digital_range, tuple[int, int] | None)
        assert_type(reader.record_onsets_ns, list[int])
        time = reader.sample_time("EEG", index=1)
        assert_type(time, fastbdf.SampleTime)
        assert_type(time.whole_nanoseconds, int)
        assert_type(time.numerator, int)
        assert_type(time.denominator, int)
        assert_type(time.seconds, float)
        assert_type(reader.sample_index_at_or_after(0, time_ns=10), int)
        assert_type(fastbdf.BDF_STATUS_LABEL, str)
        assert_type(reader.read_digital(fastbdf.BDF_STATUS_LABEL), NDArray[np.int32])
        header = reader.header
        header.patient_code = "changed"
        header.record_duration_ns = 500_000_000
        assert_type(reader.header.start, datetime)
        assert_type(reader.header.signals[0], fastbdf.Signal)
        assert_type(reader.header.record_duration_ns, int)
        assert_type(reader.signals[0].samples_per_record, int)
        assert_type(reader.signals[0].sample_rate_hz, float)
        assert_type(reader.header.ignored_tail_bytes, int)
        assert_type(reader.annotations, list[fastbdf.Annotation])
        assert_type(reader.annotations[0].onset_s, float)
        assert_type(reader.annotations[0].duration_s, float | None)
        assert_type(reader.annotations[0].text, str)
        assert_type(reader.annotations[0].onset_ns, int)
        assert_type(reader.annotations[0].duration_ns, int | None)
        assert_type(reader.annotations[0].text_bytes, bytes)
        fastbdf.write(
            "copy.edf",
            np.zeros(4, np.int16),
            sample_rate_hz=4,
            annotations=reader.annotations,
        )
        window = fastbdf.TimeRange(0, 1)
        assert_type(window.start_s, float)
        assert_type(window.stop_s, float)
        exact = fastbdf.TimeRange.from_ns(0, 100)
        samples = fastbdf.SampleRange(0, 32)
        assert_type(reader.sample_count(0, window), int)
        assert_type(reader.read_digital(0), NDArray[np.int32])
        assert_type(reader.read_digital(0, dtype=np.int16), NDArray[np.int16])
        assert_type(reader.read_digital(dtype="int32"), NDArray[np.int32])
        assert_type(reader.read_digital(dtype=np.int32), NDArray[np.int32])
        assert_type(reader.read_digital([0], samples, dtype="int16"), NDArray[np.int16])
        assert_type(
            reader.read_digital([0], window, dtype=np.dtype(np.int16), as_list=True),
            list[NDArray[np.int16]],
        )
        narrow = np.empty(32, np.int16)
        assert_type(reader.read_digital(0, out=narrow), NDArray[np.int16])
        assert_type(reader.read_digital([0], out=[narrow]), list[NDArray[np.int16]])
        assert_type(reader.read_digital([0], window), NDArray[np.int32])
        assert_type(reader.read_physical(), NDArray[np.float64])
        assert_type(reader.read_physical("EEG"), NDArray[np.float64])
        assert_type(reader.read_physical(0, dtype=np.float32), NDArray[np.float32])
        assert_type(
            reader.read_physical(0, samples, dtype=np.dtype(np.float32)),
            NDArray[np.float32],
        )
        assert_type(reader.read_physical(0, dtype="double"), NDArray[np.float64])
        assert_type(
            reader.read_physical(["EEG"], window, dtype="float32"), NDArray[np.float32]
        )
        assert_type(
            reader.read_physical([0], exact, dtype=np.dtype(np.float64), as_list=True),
            list[NDArray[np.float64]],
        )
        assert_type(
            reader.read_digital(["EEG"], exact, as_list=True), list[NDArray[np.int32]]
        )
        codes = np.empty((1, 4), dtype=np.int32)
        assert_type(reader.read_digital([0], exact, out=codes), NDArray[np.int32])
        out = np.empty((1, 4), dtype=np.float32)
        assert_type(reader.read_physical([0], window, out=out), NDArray[np.float32])
        vector = np.empty(32, dtype=np.float32)
        assert_type(
            reader.read_physical("EEG", samples, out=vector), NDArray[np.float32]
        )
        rows = [np.empty(2, np.float32), np.empty(5, np.float32)]
        assert_type(
            reader.read_physical([0, "Temp"], out=rows), list[NDArray[np.float32]]
        )


def check_writer(path: Path) -> None:
    assert_type(fastbdf.write(path, np.zeros(4, np.int16), sample_rate_hz=4), None)
    fastbdf.write(
        path,
        np.zeros((2, 8), np.float32),
        sample_rate_hz=4,
        labels=["A", "B"],
        unit="uV",
        annotations=[
            (0, "start"),
            fastbdf.Annotation(onset_s=1, text="stimulus", duration_s=0.25),
        ],
        format=fastbdf.Format.edf_plus,
        start=datetime(2024, 1, 1),
    )
    eeg = fastbdf.Signal("EEG", sample_rate_hz=4)
    assert_type(eeg.sample_rate_hz, float)
    assert_type(eeg.samples_per_record, int)
    status = fastbdf.Signal.bdf_status(sample_rate_hz=4)
    assert_type(status.sample_rate_hz, float)
    info = fastbdf.RecordingInfo(
        [eeg],
        format=fastbdf.Format.bdf_plus,
        record_duration_ns=fastbdf.AUTO_RECORD_DURATION,
    )
    assert_type(info.record_duration_ns, int)
    assert_type(info.add_signal(status), None)
    info.patient_code = "X"
    with fastbdf.Writer(path, info, non_finite=fastbdf.NonFinitePolicy.clamp) as writer:
        assert_type(writer.record_duration_ns, int)
        assert_type(writer.info, fastbdf.RecordingInfo)
        assert_type(writer.signals, tuple[fastbdf.Signal, ...])
        snapshot = writer.info
        snapshot.patient_code = "changed"
        snapshot.subsecond_ns = 123_000_000
        assert_type(writer.info.signals[0], fastbdf.Signal)
        assert_type(writer.signals[0], fastbdf.Signal)
        assert_type(writer.signals[0].samples_per_record, int)
        channels = [np.zeros(4, np.float32), np.ones(4, np.float32)]
        assert_type(writer.write_physical(samples=channels), None)
        assert_type(writer.write_physical(samples=np.zeros((2, 8), np.float32)), None)
        assert_type(writer.write_digital(np.zeros((2, 8), np.int32)), None)
        writer.write_mixed([np.zeros(4, np.float32), np.zeros(4, np.int32)])
        writer.write_physical_record(np.zeros(8, np.float64))
        writer.write_digital(np.zeros(4, np.int16), channel=0)
        codes: NDArray[np.int32] = np.zeros(4, np.int32)
        values: NDArray[np.float32] = np.zeros(4, np.float32)
        writer.write_physical(codes)  # type: ignore[arg-type]
        writer.write_digital(values)  # type: ignore[arg-type]
        annotation = fastbdf.Annotation(onset_ns=1, text=b"start", duration_ns=0)
        assert_type(writer.add_annotation(annotation), None)
        writer.add_annotation(onset_ns=0, text=b"start")
        writer.add_annotation(onset_s=0.25, text="stimulus", duration_s=0.5)
        assert_type(writer.records_written, int)
        assert_type(writer.closed, bool)
    assert_type(writer.close(), None)


def check_rejections(
    reader: fastbdf.Reader, writer: fastbdf.Writer, info: fastbdf.RecordingInfo
) -> None:
    # Strict mode reports unused ignores if the stubs start accepting these calls.
    fastbdf.anonymize("input.edf")  # type: ignore[call-overload]
    fastbdf.anonymize("input.edf", inplace=False)  # type: ignore[call-overload]
    fastbdf.anonymize("input.edf", "out.edf", inplace=True)  # type: ignore[call-overload]
    fastbdf.Signal("EEG", 4)  # type: ignore[call-arg]
    fastbdf.Signal("EEG", samples_per_record=4)  # type: ignore[call-arg]
    fastbdf.Signal.bdf_status(4)  # type: ignore[call-arg]
    info.signals.append(reader.signals[0])  # type: ignore[attr-defined]
    info.add_signal("EEG")  # type: ignore[arg-type]
    reader.sample_index_at_or_after("EEG", 0.1)  # type: ignore[arg-type]
    reader.sample_time(0, 1).numerator = 1  # type: ignore[misc]
    info.record_duration_ns = None  # type: ignore[assignment]
    writer.record_duration_ns = 100  # type: ignore[misc]
    fastbdf.Reader("input.edf", record_count_policy="infer")  # type: ignore[arg-type]
    fastbdf.Reader("input.edf", record_count_policy="guess")  # type: ignore[arg-type]
    fastbdf.Writer("output.edf", info, non_finite="clamp")  # type: ignore[arg-type]
    reader.header.record_count = 1  # type: ignore[misc]
    writer.info.record_count = 1  # type: ignore[misc]
    reader.header.signals[0].samples_per_record = 4  # type: ignore[misc]
    writer.info = info  # type: ignore[misc]
    writer.signals[0].samples_per_record = 4  # type: ignore[misc]
    writer.closed = True  # type: ignore[misc]
    reader.read_physical(0, dtype=np.int32)  # type: ignore[arg-type]
    reader.read_digital(0, dtype=np.float32)  # type: ignore[arg-type]
    wide: NDArray[np.int32] = np.empty(4, np.int32)
    reader.read_digital(0, dtype=np.int16, out=wide)  # type: ignore[arg-type]
    reader.read_digital(["EEG"], 0, 100)  # type: ignore[call-overload]
    codes = np.empty((1, 4), dtype=np.int32)
    reader.read_digital([0], as_list=True, out=codes)  # type: ignore[call-overload]
    physical = np.empty(8, np.float32)
    reader.read_digital(0, out=physical)  # type: ignore[arg-type]
    fastbdf.Annotation(onset_s=0, text="start", duration_ns=0)  # type: ignore[call-overload]
    fastbdf.Annotation(onset_ns=0, onset_s=0, text="start")  # type: ignore[call-overload]
    reader.annotations[0].text = "changed"  # type: ignore[misc]
    writer.add_annotation(onset_s=0, text=b"start")  # type: ignore[call-overload]
    writer.add_annotation(0, "start")  # type: ignore[call-overload]
    writer.add_annotation(onset_ns=0.25, text="start")  # type: ignore[call-overload]
    writer.add_annotation(onset_ns=1, text="start", duration_s=1)  # type: ignore[call-overload]
    unsupported: NDArray[np.uint32] = np.zeros(4, np.uint32)
    fastbdf.write("bad.edf", unsupported, sample_rate_hz=4)  # type: ignore[arg-type]
    fastbdf.write("bad.edf", codes)  # type: ignore[call-arg]
    fastbdf.write("bad.edf", codes, sample_rate_hz=4, annotations=[(0, b"x")])  # type: ignore[list-item]
    writer.write_digital([unsupported])  # type: ignore[list-item]
    writer.write_digital(unsupported.reshape(2, 2))  # type: ignore[arg-type]
