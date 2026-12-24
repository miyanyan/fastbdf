"""Compare native and Python waveform I/O on the same samples."""

import argparse
import hashlib
import json
import platform
import subprocess
import tempfile
import time
from importlib.metadata import version
from pathlib import Path
from statistics import median

import fastbdf
import numpy as np
from scaling import CHANNELS, RATE, check, synthetic

ENGINES = ("fastbdf C++", "fastbdf Python", "EDFlib")
REQUESTS = 1024
WIDTH = 64


def python_read(path, seconds, out, mapped=False):
    if seconds:
        ids = list(range(CHANNELS))
        start = time.perf_counter_ns()
        with fastbdf.Reader(path) as reader:
            reader.read_physical(
                ids, fastbdf.TimeRange.from_ns(0, seconds * 10**9), out=out
            )
        return time.perf_counter_ns() - start
    with fastbdf.Reader(path, mapped=mapped) as reader:
        start = time.perf_counter_ns()
        for i, row in enumerate(out):
            if (
                reader.read_physical(
                    i % CHANNELS, fastbdf.SampleRange(i * RATE), out=row
                ).size
                != WIDTH
            ):
                raise ValueError("short Python read")
        return time.perf_counter_ns() - start


def measure(exe, path, seconds, repeats, engines=ENGINES):
    shape = (CHANNELS, seconds * RATE) if seconds else (REQUESTS, WIDTH)
    out = np.empty(shape)
    bdf = path.suffix == ".bdf"
    if not seconds:
        i = np.arange(REQUESTS)[:, None]
        samples = i * RATE + np.arange(WIDTH)
        levels = 1 << (24 if bdf else 16)
        codes = (samples * 7919 + (i % CHANNELS) * 104729) % levels
        expected = codes * (500.0 / (levels - 1)) - 200
    times = {engine: [] for engine in engines}
    for run in range(repeats + 1):
        shift = run % len(engines)
        for engine in engines[shift:] + engines[:shift]:
            if engine in ("fastbdf Python", "mapped"):
                out.fill(np.nan)
                ns = python_read(path, seconds, out, engine == "mapped")
                if seconds:
                    check(out, seconds, bdf)
                else:
                    np.testing.assert_allclose(out, expected, atol=1e-10, rtol=0)
            else:
                ns = int(
                    subprocess.check_output([exe, engine, path, "read", str(seconds)])
                )
            if run:
                times[engine].append(ns)
    print(
        path.name, seconds, {k: median(v) / 1e6 for k, v in times.items()}, flush=True
    )
    return times


def windows(path):
    ids = list(range(CHANNELS))
    out = np.empty((CHANNELS, 10 * RATE))
    modes = ("default", "mapped", "float32", "reuse")
    times = {mode: [] for mode in modes}
    for run in range(21):
        shift = run % len(modes)
        for mode in modes[shift:] + modes[:shift]:
            dtype = np.float32 if mode == "float32" else np.float64
            out.fill(np.nan)
            start = time.perf_counter_ns()
            with fastbdf.Reader(path, mapped=mode == "mapped") as reader:
                if mode == "reuse":
                    reader.read_physical(
                        ids, fastbdf.TimeRange.from_ns(0, 10**10), out=out
                    )
                    result = out
                else:
                    result = reader.read_physical(
                        ids, fastbdf.TimeRange.from_ns(0, 10**10), dtype=dtype
                    )
            ns = time.perf_counter_ns() - start
            if run == 0 and mode == "default":
                check(result, 10, path.suffix == ".bdf")
                reference = result.copy()
            if result.dtype != dtype:
                raise ValueError("unexpected output dtype")
            np.testing.assert_allclose(
                result, reference, rtol=0, atol=2e-5 if mode == "float32" else 1e-10
            )
            if run:
                times[mode].append(ns)
            del result
    return times


def writes(exe, directory, fmt):
    bdf = fmt == "bdf"
    records = np.random.default_rng(2026).uniform(-90, 90, (600, CHANNELS, RATE))
    rows = records.transpose(1, 0, 2).reshape(CHANNELS, -1)
    source = directory / "input.f64"
    records.tofile(source)
    modes = (*ENGINES, "write_signals", "clamp")
    times = {mode: [] for mode in modes}
    labels = [f"EEG {i}" for i in range(CHANNELS)]
    for run in range(6):
        shift = run % len(modes)
        for mode in modes[shift:] + modes[:shift]:
            path = directory / f"{run}-{mode}.{fmt}"
            if mode in ("fastbdf C++", "EDFlib"):
                ns = int(subprocess.check_output([exe, mode, path, "write", source]))
            else:
                start = time.perf_counter_ns()
                signals = [
                    fastbdf.Signal(
                        label,
                        sample_rate_hz=RATE,
                        unit="uV",
                        physical_range=(-100, 100),
                    )
                    for label in labels
                ]
                info = fastbdf.RecordingInfo(
                    signals,
                    format=fastbdf.Format.bdf_plus if bdf else fastbdf.Format.edf_plus,
                    record_duration_ns=1_000_000_000,
                )
                policy = (
                    fastbdf.NonFinitePolicy.clamp
                    if mode == "clamp"
                    else fastbdf.NonFinitePolicy.reject
                )
                with fastbdf.Writer(path, info, non_finite=policy) as writer:
                    if mode == "write_signals":
                        writer.write_physical(list(rows))
                    else:
                        for record in records:
                            writer.write_physical_record(record)
                ns = time.perf_counter_ns() - start
            with fastbdf.Reader(path) as reader:
                if [s.label for s in reader.signals] != labels:
                    raise ValueError("unexpected channel labels")
                for i, row in enumerate(rows):
                    if reader.sample_rate(i) != RATE or reader.signals[i].unit != "uV":
                        raise ValueError("unexpected sample rate or unit")
                    step = 200 / ((1 << (24 if bdf else 16)) - 1)
                    if not np.allclose(
                        reader.read_physical(i), row, rtol=0, atol=step * 1.01
                    ):
                        raise ValueError(
                            f"incorrect samples in {path.name}, channel {i}"
                        )
            path.unlink()
            if run:
                times[mode].append(ns)
    return times


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("--mode", choices=("read", "write", "options"), default="read")
    parser.add_argument("--json", type=Path, required=True)
    args = parser.parse_args()
    exe = args.executable.resolve(strict=True)
    report = {
        "platform": platform.platform(),
        "python": platform.python_version(),
        "versions": {
            "fastbdf": version("fastbdf"),
            "EDFlib": int(subprocess.check_output([exe, "--version"])),
            "numpy": np.__version__,
        },
        "channels": CHANNELS,
        "rate": RATE,
        "seconds": 600 if args.mode == "write" else 3600,
        "files": {},
    }
    if args.mode == "write":
        report["seed"] = 2026
    else:
        report.update(requests=REQUESTS, width=WIDTH)
    with tempfile.TemporaryDirectory(prefix="fastbdf-native-") as directory:
        for fmt in ("edf", "bdf"):
            if args.mode == "write":
                report["files"][fmt] = {"write_ns": writes(exe, Path(directory), fmt)}
                continue
            path = Path(directory) / f"60min.{fmt}"
            synthetic(path, 3600, RATE, CHANNELS)
            with path.open("rb") as stream:
                digest = hashlib.file_digest(stream, "sha256").hexdigest()
            data = report["files"][fmt] = {"sha256": digest}
            if args.mode == "options":
                data["short_batch_ns"] = measure(
                    exe, path, 0, 20, ("fastbdf Python", "mapped")
                )
                data["preview_ns"] = windows(path)
            else:
                data["short_batch_ns"] = measure(exe, path, 0, 15)
                data["preview_ns"] = measure(exe, path, 10, 15)
                data["full_ns"] = measure(exe, path, 3600, 5)
    args.json.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
