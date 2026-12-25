"""pyperf workers for the four Python APIs. Run through run.py."""

import json
from contextlib import contextmanager
from functools import lru_cache
from pathlib import Path
from time import perf_counter_ns

import edfio
import fastbdf
import numpy as np
import pyedflib

RATE = 512
CHANNELS = 64
SECONDS = 600
LABELS = [f"EEG {i:02d}" for i in range(CHANNELS)]

PYTHON = ("fastbdf Python", "edfio", "pyEDFlib", "MNE")
WORK = ("open", "first10s", "full", "digital_session", "annotations", "write")
OPTIONS = (
    "full_mapped",
    "full_float32",
    "write_record",
    "write_clamp",
    "write_record_clamp",
)
EVENTS = [(i + 0.25, 0.125, f"trial {i % 120:03d}") for i in range(SECONDS)]


@contextmanager
def opened(name, path, full=False, mapped=False):
    bdf = path.suffix == ".bdf"
    if name == "edfio":
        yield (
            edfio.read_bdf(path)
            if bdf
            else edfio.read_edf(path, lazy_load_data=not full)
        )
    elif name == "MNE":
        import mne

        read = mne.io.read_raw_bdf if bdf else mne.io.read_raw_edf
        with read(path, preload=False, stim_channel=None, verbose="ERROR") as raw:
            yield raw
    elif name == "fastbdf Python":
        with fastbdf.Reader(path, mapped=mapped) as reader:
            yield reader
    else:
        with pyedflib.EdfReader(str(path)) as reader:
            yield reader


def physical(name, reader, seconds, out, full):
    n = seconds * RATE
    if name == "MNE":
        return reader.get_data(start=0, stop=n, units="uV")
    if name == "fastbdf Python":
        if full:
            reader.read_physical(out=out)
        else:
            reader.read_physical(
                list(range(CHANNELS)),
                fastbdf.TimeRange.from_ns(0, seconds * 10**9),
                out=out,
            )
    elif name == "edfio":
        for row, signal in zip(out, reader.signals, strict=True):
            row[:] = signal.data if full else signal.get_data_slice(0, seconds)
    else:
        for ch, row in enumerate(out):
            reader.readsignal(ch, 0, n, row)
    return out


def digital64(name, reader, channel, start, out):
    if name == "fastbdf Python":
        if reader.read_digital(
            channel, fastbdf.SampleRange(start), out=out
        ).size != len(out):
            raise ValueError("short fastbdf read")
    elif name == "edfio":
        out[:] = reader.signals[channel].get_digital_slice(
            start / RATE, (start + 64) / RATE
        )
    else:
        reader.read_digital_signal(channel, start, len(out), out)


def events(name, reader):
    if name == "fastbdf Python":
        return [(a.onset_s, a.duration_s, a.text) for a in reader.annotations]
    if name == "edfio":
        return list(reader.annotations)
    if name == "MNE":
        a = reader.annotations
        return list(zip(a.onset, a.duration, a.description, strict=True))
    return list(zip(*reader.readAnnotations(), strict=True))


def write(name, path, data, *, rate=RATE, labels=LABELS, work="write", volts=None):
    bdf = path.suffix == ".bdf"
    if name == "fastbdf Python":
        signals = [
            fastbdf.Signal(
                label, sample_rate_hz=rate, unit="uV", physical_range=(-100, 100)
            )
            for label in labels
        ]
        info = fastbdf.RecordingInfo(
            signals,
            format=fastbdf.Format.bdf if bdf else fastbdf.Format.edf,
            record_duration_ns=1_000_000_000,
        )
        policy = (
            fastbdf.NonFinitePolicy.clamp
            if work.endswith("_clamp")
            else fastbdf.NonFinitePolicy.reject
        )
        with fastbdf.Writer(path, info, non_finite=policy) as writer:
            if work.startswith("write_record"):
                for record in data:
                    writer.write_physical_record(record)
            else:
                writer.write_physical(data)
    elif name == "edfio":
        signal, file = (
            (edfio.BdfSignal, edfio.Bdf) if bdf else (edfio.EdfSignal, edfio.Edf)
        )
        signals = [
            signal(
                row,
                rate,
                label=label,
                physical_dimension="uV",
                physical_range=(-100, 100),
            )
            for label, row in zip(labels, data, strict=True)
        ]
        file(signals, data_record_duration=1).write(path)
    elif name == "pyEDFlib":
        limit = 8388608 if bdf else 32768
        with pyedflib.EdfWriter(
            str(path),
            len(labels),
            pyedflib.FILETYPE_BDF if bdf else pyedflib.FILETYPE_EDF,
        ) as w:
            w.setSignalHeaders(
                [
                    {
                        "label": label,
                        "dimension": "uV",
                        "sample_frequency": rate,
                        "physical_min": -100,
                        "physical_max": 100,
                        "digital_min": -limit,
                        "digital_max": limit - 1,
                        "transducer": "",
                        "prefilter": "",
                    }
                    for label in labels
                ]
            )
            w.writeSamples(data)
    else:
        import mne

        info = mne.create_info(labels, rate, "eeg", verbose="ERROR")
        with mne.io.RawArray(
            np.multiply(data, 1e-6, out=volts), info, verbose="ERROR"
        ) as raw:
            raw.export(
                path,
                fmt=path.suffix[1:],
                physical_range=(-100, 100),
                overwrite=True,
                verbose="ERROR",
            )


def check_written(path, expected, *, rate=RATE, labels=LABELS):
    bdf = path.suffix == ".bdf"
    with path.open("rb") as stream:
        assert stream.read(8) == (b"\xffBIOSEMI" if bdf else b"0       ")
    file = edfio.read_bdf(path) if bdf else edfio.read_edf(path)
    assert [s.label for s in file.signals] == labels
    # Writers can use different rounding and reserve one digital endpoint.
    lsb = 200 / ((1 << (24 if bdf else 16)) - 2)
    for row, signal in zip(expected, file.signals, strict=True):
        assert signal.sampling_frequency == rate and signal.physical_dimension in (
            "uV",
            "µV",
            "μV",
        )
        np.testing.assert_allclose(signal.data, row, rtol=0, atol=lsb * 1.01)


def map_samples(path, shape):
    # Use the same file-backed input pages as the native driver. Some peers
    # require writable buffers, so keep any writes private to this process.
    data = np.asarray(np.memmap(path, mode="c", dtype=np.float64))
    if not np.isfinite(data).all():
        raise ValueError(f"non-finite input in {path}")
    return data.reshape(shape)


# pyperf runs one case per worker. Prepare its arrays on the warmup call.
@lru_cache(maxsize=1)
def write_buffers(work, name, duration):
    data = map_samples("input.f64", (CHANNELS, duration * RATE))
    source = data
    if work.startswith("write_record"):
        source = map_samples("records.f64", (duration, CHANNELS, RATE))
    if name == "fastbdf Python":
        source = list(source)
    volts = np.full_like(source, np.nan) if name == "MNE" else None
    return data, source, volts


@lru_cache(maxsize=1)
def digital_buffers(count):
    return [np.full(64, -(2**31), np.int32) for _ in range(count)], [0] * count


@lru_cache(maxsize=1)
def physical_buffer(seconds, dtype):
    return np.full((CHANNELS, seconds * RATE), np.nan, dtype=dtype)


def measure(loops, fmt, work, name, requests, duration):
    if loops != 1:
        raise ValueError("each value must cover exactly one operation")
    path = Path(f"{'annotated' if work == 'annotations' else 'waves'}.{fmt}")
    if work.startswith("write"):
        data, source, volts = write_buffers(work, name, duration)
        path = Path(f"output.{fmt}")
        path.unlink(missing_ok=True)
        start = perf_counter_ns()
        write(name, path, source, work=work, volts=volts)
        elapsed = perf_counter_ns() - start
        check_written(path, data)
        path.unlink()
    elif work == "digital_session":
        batch, latencies = digital_buffers(len(requests))
        start = perf_counter_ns()
        with opened(name, path) as reader:
            for i, (channel, offset) in enumerate(requests):
                begin = perf_counter_ns()
                digital64(name, reader, channel, offset, batch[i])
                latencies[i] = perf_counter_ns() - begin
        del reader
        elapsed = perf_counter_ns() - start
        expected = np.fromfile(f"{fmt}.i32", dtype=np.int32).reshape(-1, 64)
        for row, values in zip(expected, batch, strict=True):
            np.testing.assert_array_equal(values, row, strict=True)
        with Path(f"{fmt}-{name}.jsonl").open("a", encoding="utf8") as out:
            print(json.dumps(latencies), file=out)
    else:
        seconds = 10 if work == "first10s" else duration
        dtype = np.float32 if work == "full_float32" else np.float64
        out = (
            physical_buffer(seconds, dtype)
            if work not in ("open", "annotations") and name != "MNE"
            else None
        )
        mapped = work == "full_mapped"
        full = work.startswith("full")
        start = perf_counter_ns()
        with opened(name, path, full=full, mapped=mapped) as reader:
            if work == "annotations":
                values = events(name, reader)
            elif work != "open":
                values = physical(name, reader, seconds, out, full)
        del reader
        elapsed = perf_counter_ns() - start
        if work == "annotations":
            assert values == EVENTS
        elif work != "open":
            assert values.dtype == dtype and values.flags.c_contiguous
            assert values.shape == (CHANNELS, seconds * RATE)
            expected = np.memmap(
                f"{fmt}.f64",
                dtype=np.float64,
                mode="r",
                shape=(CHANNELS, RATE * duration),
            )
            for row, reference in zip(values, expected, strict=True):
                np.testing.assert_allclose(
                    row,
                    reference[: seconds * RATE],
                    rtol=0,
                    atol=1e-5 if dtype == np.float32 else 1e-10,
                )
    return elapsed * 1e-9


if __name__ == "__main__":
    import pyperf

    runner = pyperf.Runner()
    spec = Path("workload.txt").read_text().splitlines()
    duration = int(spec[0].split()[2])
    tasks = WORK if duration == SECONDS else ("full", "write")
    requests = [tuple(map(int, row.split())) for row in spec[1:]]
    for fmt in ("edf", "bdf"):
        for name in PYTHON:
            cases = tasks + OPTIONS if name == "fastbdf Python" else tasks
            for work in cases:
                if work == "digital_session" and name == "MNE":
                    continue
                runner.bench_time_func(
                    f"{fmt}/{work}/{name}", measure, fmt, work, name, requests, duration
                )
