"""Compare installed waveform APIs on the same EDF and BDF inputs. See README.md."""

import argparse
import ctypes as ct
import hashlib
import json
import os
import platform
import tempfile
import time
from contextlib import contextmanager
from importlib.metadata import version
from pathlib import Path

import edfio
import fastbdf
import mne
import numpy as np
import pyedflib

RATE = 256
CHANNELS = 16
SECONDS = 120
LABELS = [f"EEG {i:02d}" for i in range(CHANNELS)]
LIBRARIES = ("fastbdf", "edfio", "pyEDFlib", "MNE", "EDFlib", "BioSig")
NATIVE = ("EDFlib", "BioSig")


class Event(ct.Structure):
    _fields_ = [
        ("onset", ct.c_double),
        ("duration", ct.c_double),
        ("label", ct.c_char * 64),
    ]


def load_peers(path):
    lib = ct.CDLL(str(path.resolve()))
    matrix = np.ctypeslib.ndpointer(np.float64, ndim=2, flags="C_CONTIGUOUS")
    codes = np.ctypeslib.ndpointer(np.int32, ndim=1, flags="C_CONTIGUOUS")
    lib.peer_open.argtypes = [ct.c_char_p, ct.c_int, ct.c_int, ct.c_int]
    lib.peer_open.restype = ct.c_void_p
    lib.peer_events.argtypes = [ct.c_void_p, ct.POINTER(Event), ct.c_int]
    lib.peer_close.argtypes = [ct.c_void_p]
    lib.peer_close.restype = None
    lib.peer_physical.argtypes = [ct.c_void_p, ct.c_int, matrix]
    lib.peer_digital64.argtypes = [ct.c_void_p, ct.c_int, ct.c_int, codes]
    for write in (lib.edf_write, lib.bio_write):
        write.argtypes = [ct.c_char_p] + [ct.c_int] * 4 + [matrix]
    return lib


@contextmanager
def opened(name, path, lib, full=False, metadata_only=False):
    bdf = path.suffix == ".bdf"
    if name in NATIVE:
        handle = lib.peer_open(
            os.fsencode(path), name == "BioSig", 0 if metadata_only else CHANNELS, RATE
        )
        if not handle:
            raise OSError(f"{name} could not open {path}")
        try:
            yield handle
        finally:
            lib.peer_close(handle)
    elif name == "edfio":
        yield (
            edfio.read_bdf(path)
            if bdf
            else edfio.read_edf(path, lazy_load_data=not full)
        )
    elif name == "MNE":
        read = mne.io.read_raw_bdf if bdf else mne.io.read_raw_edf
        with read(path, preload=False, stim_channel=None, verbose="ERROR") as raw:
            yield raw
    elif name == "fastbdf":
        with fastbdf.Reader(path) as reader:
            yield reader
    else:
        with pyedflib.EdfReader(str(path)) as reader:
            yield reader


def physical(name, reader, seconds, lib):
    n = seconds * RATE
    if name in NATIVE:
        out = np.empty((CHANNELS, n))
        if lib.peer_physical(reader, seconds, out):
            raise OSError(f"{name} waveform read failed")
        return out
    if name == "MNE":
        return reader.get_data(start=0, stop=n, units="uV")
    if name == "fastbdf":
        out = np.empty((CHANNELS, n))
        reader.read_physical_window_into(list(range(CHANNELS)), 0, seconds * 10**9, out)
        return out
    if name == "edfio":
        return np.stack(
            [
                s.data if seconds == SECONDS else s.get_data_slice(0, seconds)
                for s in reader.signals
            ]
        )
    return np.stack([reader.readSignal(ch, n=n) for ch in range(CHANNELS)])


def digital64(name, reader, channel, start, lib):
    if name in NATIVE:
        out = np.empty(64, np.int32)
        if lib.peer_digital64(reader, channel, start, out):
            raise OSError(f"{name} digital read failed")
        return out
    if name == "fastbdf":
        return reader.read_digital(channel, start, 64)
    if name == "edfio":
        view = reader.signals[channel].get_digital_slice(
            start / RATE, (start + 64) / RATE
        )
        return np.array(view, dtype=np.int32, copy=True)
    return reader.readSignal(channel, start=start, n=64, digital=True)


def events(name, reader, lib):
    if name in NATIVE:
        items = (Event * SECONDS)()
        count = lib.peer_events(reader, items, len(items))
        if count < 0:
            raise OSError(f"{name} annotation read failed")
        return [(e.onset, e.duration, e.label.decode()) for e in items[:count]]
    if name == "fastbdf":
        return list(reader.events)
    if name == "MNE":
        a = reader.annotations
        return list(zip(a.onset, a.duration, a.description, strict=True))
    if name == "edfio":
        return list(reader.annotations)
    return list(zip(*reader.readAnnotations(), strict=True))


def write(name, path, data, lib):
    bdf = path.suffix == ".bdf"
    if name in NATIVE:
        fn = lib.bio_write if name == "BioSig" else lib.edf_write
        if fn(os.fsencode(path), bdf, CHANNELS, RATE, SECONDS, data):
            raise OSError(f"{name} waveform write failed")
    elif name == "fastbdf":
        signals = [
            fastbdf.Signal(label, RATE, unit="uV", physical_range=(-100, 100))
            for label in LABELS
        ]
        info = fastbdf.RecordingInfo(
            signals, format=fastbdf.Format.bdf if bdf else fastbdf.Format.edf
        )
        with fastbdf.Writer(path, info) as writer:
            writer.write_signals(list(data))
    elif name == "edfio":
        signal, file = (
            (edfio.BdfSignal, edfio.Bdf) if bdf else (edfio.EdfSignal, edfio.Edf)
        )
        signals = [
            signal(
                row,
                RATE,
                label=label,
                physical_dimension="uV",
                physical_range=(-100, 100),
            )
            for label, row in zip(LABELS, data, strict=True)
        ]
        file(signals, data_record_duration=1).write(path)
    elif name == "pyEDFlib":
        limit = 8388608 if bdf else 32768
        with pyedflib.EdfWriter(
            str(path), CHANNELS, pyedflib.FILETYPE_BDF if bdf else pyedflib.FILETYPE_EDF
        ) as w:
            w.setSignalHeaders(
                [
                    {
                        "label": label,
                        "dimension": "uV",
                        "sample_frequency": RATE,
                        "physical_min": -100,
                        "physical_max": 100,
                        "digital_min": -limit,
                        "digital_max": limit - 1,
                        "transducer": "",
                        "prefilter": "",
                    }
                    for label in LABELS
                ]
            )
            w.writeSamples(data)
    else:
        info = mne.create_info(LABELS, RATE, "eeg", verbose="ERROR")
        with mne.io.RawArray(data * 1e-6, info, verbose="ERROR") as raw:
            raw.export(
                path,
                fmt="edf",
                physical_range=(-100, 100),
                overwrite=True,
                verbose="ERROR",
            )


def check_written(path, expected):
    bdf = path.suffix == ".bdf"
    with path.open("rb") as stream:
        assert stream.read(8) == (b"\xffBIOSEMI" if bdf else b"0       ")
    file = edfio.read_bdf(path) if bdf else edfio.read_edf(path)
    assert [s.label for s in file.signals] == LABELS
    # Writers can use different rounding and reserve one digital endpoint.
    lsb = 200 / ((1 << (24 if bdf else 16)) - 2)
    for row, signal in zip(expected, file.signals, strict=True):
        assert signal.sampling_frequency == RATE and signal.physical_dimension in (
            "uV",
            "µV",
            "μV",
        )
        np.testing.assert_allclose(signal.data, row, rtol=0, atol=lsb * 1.01)


def run_format(directory, suffix, data, lib, args):
    path = directory / ("waves." + suffix)
    write("edfio", path, data, lib)
    ref = edfio.read_bdf(path) if suffix == "bdf" else edfio.read_edf(path)
    plus_path = directory / ("annotated." + suffix)
    expected_events = [(i + 0.25, 0.125, f"trial {i:03d}") for i in range(SECONDS)]
    type(ref)(
        ref.signals,
        data_record_duration=1,
        annotations=[edfio.EdfAnnotation(*e) for e in expected_events],
    ).write(plus_path)
    samples = np.stack([signal.data for signal in ref.signals])
    codes = np.stack([signal.digital for signal in ref.signals])
    result = {"sha256": hashlib.sha256(path.read_bytes()).hexdigest(), "workloads": {}}
    result["plus_sha256"] = hashlib.sha256(plus_path.read_bytes()).hexdigest()
    rng = np.random.default_rng(args.seed)
    requests = [
        (int(rng.integers(CHANNELS)), int(rng.integers(RATE * SECONDS - 63)))
        for _ in range(args.windows)
    ]
    for work in ("open", "first10s", "full", "digital64", "annotations", "write"):
        observations = {name: [] for name in LIBRARIES}
        sessions = {name: [] for name in LIBRARIES}
        unavailable = {}
        if work == "digital64":
            unavailable["MNE"] = (
                "Raw exposes calibrated samples, without a public digital-code read."
            )
        if work == "write" and suffix == "bdf":
            unavailable["MNE"] = (
                "Raw.export supports EDF export through edfio, without a BDF exporter."
            )
        engines = [name for name in LIBRARIES if name not in unavailable]
        for run in range(args.repeats + 1):
            for name in engines[run % len(engines) :] + engines[: run % len(engines)]:
                if work == "digital64":
                    batch = []
                    latencies = []
                    session_start = time.perf_counter_ns()
                    with opened(name, path, lib) as reader:
                        for ch, start in requests:
                            begin = time.perf_counter_ns()
                            values = digital64(name, reader, ch, start, lib)
                            elapsed = time.perf_counter_ns() - begin
                            latencies.append(elapsed)
                            batch.append(values)
                    del reader
                    session_ns = time.perf_counter_ns() - session_start
                    for values, (ch, start) in zip(batch, requests, strict=True):
                        np.testing.assert_array_equal(
                            values, codes[ch, start : start + 64], err_msg=name
                        )
                    if run:
                        observations[name].extend(latencies)
                        sessions[name].append(session_ns)
                    continue
                dest = directory / (name + "." + suffix)
                if work == "write":
                    dest.unlink(missing_ok=True)
                seconds = 10 if work == "first10s" else SECONDS
                begin = time.perf_counter_ns()
                if work == "write":
                    write(name, dest, data, lib)
                elif work == "annotations":
                    with opened(name, plus_path, lib, metadata_only=True) as reader:
                        values = events(name, reader, lib)
                    del reader
                else:
                    with opened(name, path, lib, full=work == "full") as reader:
                        if work != "open":
                            values = physical(name, reader, seconds, lib)
                    del reader
                elapsed = time.perf_counter_ns() - begin
                if work == "write":
                    check_written(dest, data)
                elif work == "annotations":
                    assert values == expected_events, (name, values[:3])
                elif work != "open":
                    np.testing.assert_allclose(
                        values, samples[:, : seconds * RATE], rtol=0, atol=1e-10
                    )
                    del values
                if run:
                    observations[name].append(elapsed)
        percentile = 95 if work == "digital64" else 50
        timings = {name: times for name, times in observations.items() if times}
        result["workloads"][work] = {
            "percentile": percentile,
            "observations_ns": timings,
            "unavailable": unavailable,
            "summary_ms": {
                name: float(np.percentile(times, percentile)) / 1e6
                for name, times in timings.items()
            },
        }
        if work == "digital64":
            result["workloads"]["digital_session"] = {
                "percentile": 50,
                "observations_ns": {n: sessions[n] for n in engines},
                "unavailable": unavailable,
                "summary_ms": {n: float(np.median(sessions[n])) / 1e6 for n in engines},
            }
        print(suffix, work, result["workloads"][work]["summary_ms"], flush=True)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--peers", type=Path, required=True)
    parser.add_argument("--json", type=Path, required=True)
    parser.add_argument("--repeats", type=int, default=7)
    parser.add_argument("--windows", type=int, default=64)
    parser.add_argument("--seed", type=int, default=2026)
    args = parser.parse_args()
    if min(args.windows, args.repeats) < 1:
        parser.error("repeats and windows must be positive")
    lib = load_peers(args.peers)
    versions = {
        name: version(name) for name in ("fastbdf", "numpy", "edfio", "pyEDFlib", "mne")
    }
    versions["EDFlib"] = lib.edf_library_version()
    biosig = lib.biosig_library_version()
    versions["BioSig"] = ".".join(str((biosig >> shift) & 255) for shift in (16, 8, 0))
    data = np.random.default_rng(args.seed).uniform(
        -90, 90, size=(CHANNELS, RATE * SECONDS)
    )
    report = {
        "platform": platform.platform(),
        "python": platform.python_version(),
        "versions": versions,
        "channels": CHANNELS,
        "rate": RATE,
        "seconds": SECONDS,
        "repeats": args.repeats,
        "windows": args.windows,
        "seed": args.seed,
        "files": {},
    }
    with tempfile.TemporaryDirectory(prefix="fastbdf-comparison-") as directory:
        for suffix in ("edf", "bdf"):
            report["files"][suffix] = run_format(
                Path(directory), suffix, data, lib, args
            )
    args.json.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
