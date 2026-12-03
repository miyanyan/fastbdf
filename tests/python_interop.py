"""Exchange fastbdf's mixed-rate probe fixtures with edfio and pyEDFlib."""

import subprocess
import sys
import tempfile
from datetime import datetime
from pathlib import Path

import edfio
import fastbdf
import numpy as np
import pyedflib

EVENTS = [(0.25, 0.125, "event α"), (1.25, None, "end")]


def signal_headers_and_codes(bdf):
    maximum = (1 << (23 if bdf else 15)) - 1
    minimum = -maximum - 1
    headers, codes = [], []
    for i, (samples, bound, unit) in enumerate([(16, 100, "uV"), (7, 0.1, "V")]):
        headers.append(
            {
                "label": f"channel{i}",
                "dimension": unit,
                "sample_frequency": samples * 2,
                "physical_min": -bound,
                "physical_max": bound,
                "digital_min": minimum,
                "digital_max": maximum,
            }
        )
        record, offset = np.divmod(np.arange(4 * samples), samples)
        codes.append(
            np.select(
                [offset % 5 == 0, offset % 5 == 1],
                [minimum, maximum],
                default=31 * record + offset - 40,
            ).astype(np.int32)
        )
    return headers, codes


def check_samples(digital, physical, header, expected):
    np.testing.assert_array_equal(digital, expected)
    fraction = (expected.astype(np.float64) - header["digital_min"]) / (
        header["digital_max"] - header["digital_min"]
    )
    values = header["physical_min"] + fraction * (
        header["physical_max"] - header["physical_min"]
    )
    np.testing.assert_allclose(physical, values, rtol=2e-12, atol=1e-13)


def read_edfio(path, headers, codes, events):
    file = (edfio.read_bdf if path.suffix == ".bdf" else edfio.read_edf)(path)
    assert file.num_data_records == 4 and file.data_record_duration == 0.5
    assert list(file.annotations) == events
    for signal, h, expected in zip(file.signals, headers, codes, strict=True):
        assert (signal.label, signal.physical_dimension, signal.sampling_frequency) == (
            h["label"],
            h["dimension"],
            h["sample_frequency"],
        )
        check_samples(signal.digital, signal.data, h, expected)


def write_edfio(path, headers, codes, events):
    bdf = path.suffix == ".bdf"
    signals = [
        (edfio.BdfSignal if bdf else edfio.EdfSignal).from_digital(
            values if bdf else values.astype(np.int16),
            h["sample_frequency"],
            label=h["label"],
            physical_dimension=h["dimension"],
            physical_range=(h["physical_min"], h["physical_max"]),
            digital_range=(h["digital_min"], h["digital_max"]),
        )
        for h, values in zip(headers, codes, strict=True)
    ]
    annotations = [edfio.EdfAnnotation(*event) for event in events] if events else None
    (edfio.Bdf if bdf else edfio.Edf)(
        signals, data_record_duration=0.5, annotations=annotations
    ).write(path)


def read_pyedflib(path, headers, codes, events):
    with pyedflib.EdfReader(str(path)) as file:
        assert file.signals_in_file == len(headers)
        assert file.datarecords_in_file == 4 and file.datarecord_duration == 0.5
        actual = [
            (onset, None if duration < 0 else duration, text)
            for onset, duration, text in zip(*file.readAnnotations(), strict=True)
        ]
        assert actual == events
        for i, (h, expected) in enumerate(zip(headers, codes, strict=True)):
            assert (
                file.getLabel(i),
                file.getPhysicalDimension(i),
                file.getSampleFrequency(i),
            ) == (h["label"], h["dimension"], h["sample_frequency"])
            check_samples(
                file.readSignal(i, digital=True), file.readSignal(i), h, expected
            )


def write_pyedflib(path, headers, codes, events):
    if path.suffix == ".bdf":
        kind = pyedflib.FILETYPE_BDFPLUS if events else pyedflib.FILETYPE_BDF
    else:
        kind = pyedflib.FILETYPE_EDFPLUS if events else pyedflib.FILETYPE_EDF
    with pyedflib.EdfWriter(str(path), len(headers), file_type=kind) as file:
        file.setDatarecordDuration(0.5)
        file.setSignalHeaders(headers)
        file.writeSamples(codes, digital=True)
        for onset, duration, text in events:
            assert (
                file.writeAnnotation(onset, -1 if duration is None else duration, text)
                == 0
            )


def read_fastbdf(path, headers, codes, events):
    with path.open("rb") as stream:
        fixed = stream.read(256)
    bdf = path.suffix == ".bdf"
    assert fixed[:8] == (b"\xffBIOSEMI" if bdf else b"0       ")
    marker = fixed[192:197]
    if events:
        assert marker == (b"BDF+C" if bdf else b"EDF+C")
    else:
        assert not marker.startswith((b"BDF+", b"EDF+"))
    with fastbdf.Reader(path) as file:
        assert file.annotations == [
            (round(t * 1e9), None if d is None else round(d * 1e9), s.encode())
            for t, d, s in events
        ]
        for i, (signal, h, expected) in enumerate(
            zip(file.signals, headers, codes, strict=True)
        ):
            assert (
                signal.label,
                signal.unit,
                file.sample_rate(i),
                signal.samples_per_record,
            ) == (
                h["label"],
                h["dimension"],
                h["sample_frequency"],
                h["sample_frequency"] // 2,
            )
            assert file.sample_count(i) == expected.size
            digital = np.empty(expected.size, dtype=np.int32)
            physical = np.empty(expected.size, dtype=np.float64)
            assert file.read_digital_into(i, 0, digital) == expected.size
            assert file.read_physical_into(i, 0, physical) == expected.size
            check_samples(digital, physical, h, expected)


def write_fastbdf(path, kind, headers, codes, events):
    signals = [
        fastbdf.Signal(
            h["label"],
            h["sample_frequency"] // 2,
            unit=h["dimension"],
            physical_range=(h["physical_min"], h["physical_max"]),
        )
        for h in headers
    ]
    info = fastbdf.RecordingInfo(
        signals, format=kind, record_duration_ns=500_000_000, start=datetime(2000, 1, 1)
    )
    with fastbdf.Writer(path, info) as writer:
        records = [channel.reshape(4, -1) for channel in codes]
        for channel, values in enumerate(records):
            writer.write_samples(values[0], channel=channel)
        writer.write_record(np.concatenate([values[1] for values in records]))
        width = 3 if path.suffix == ".bdf" else 2
        packed = b"".join(
            int(value).to_bytes(width, "little", signed=True)
            for record in range(2, 4)
            for channel in records
            for value in channel[record]
        )
        writer.write_packed_records(packed)
        for onset, duration, text in events:
            writer.add_annotation(
                round(onset * 1e9),
                text,
                duration_ns=None if duration is None else round(duration * 1e9),
            )
        assert writer.records_written == 4
    assert writer.finished


def main():
    with tempfile.TemporaryDirectory(prefix="fastbdf-interop-") as tmp:
        root = Path(tmp)
        subprocess.run([sys.argv[1], "generate", tmp], check=True)
        for source in sorted(root.iterdir()):
            headers, codes = signal_headers_and_codes(source.suffix == ".bdf")
            events = EVENTS if source.stem.endswith("_plus") else []
            python_file = root / f"python-{source.name}"
            write_fastbdf(
                python_file,
                getattr(fastbdf.Format, source.stem),
                headers,
                codes,
                events,
            )
            read_fastbdf(python_file, headers, codes, events)
            for name, read, write in [
                ("edfio", read_edfio, write_edfio),
                ("pyedflib", read_pyedflib, write_pyedflib),
            ]:
                read(source, headers, codes, events)
                read(python_file, headers, codes, events)
                target = root / f"{name}-{source.name}"
                write(target, headers, codes, events)
                read_fastbdf(target, headers, codes, events)
                print(f"PASS fastbdf <-> {name}: {source.name}")


if __name__ == "__main__":
    main()
