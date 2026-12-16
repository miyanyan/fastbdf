"""Measure 10-second previews and full reads as EDF/BDF recordings grow."""

import argparse
import hashlib
import json
import platform
import subprocess
import sys
import tempfile
import time
from importlib.metadata import version
from pathlib import Path
from statistics import median

import mne
import numpy as np
from library_reads import ENGINES, physical, physical_buffers
from python_bench import peak_rss, synthetic

CHANNELS = 64
RATE = 512
READERS = (*ENGINES, "MNE")


def read(engine, path, seconds, full, out):
    bdf = path.suffix == ".bdf"
    count = seconds * RATE
    if engine == "MNE":
        load = mne.io.read_raw_bdf if bdf else mne.io.read_raw_edf
        with load(path, preload=False, stim_channel=None, verbose="ERROR") as raw:
            return raw.get_data(start=0, stop=count, units="uV")
    rows, _ = physical(
        engine,
        path,
        bdf,
        [count] * CHANNELS,
        seconds,
        full,
        False,
        groups=None,
        out=out,
    )
    return rows


def check(rows, seconds, bdf):
    # Reconstruct each sample in bounded chunks, independently of the readers.
    levels = 1 << (24 if bdf else 16)
    count = seconds * RATE
    if len(rows) != CHANNELS:
        raise ValueError("unexpected channel count")
    for channel, row in enumerate(rows):
        if row.dtype != np.float64 or row.shape != (count,):
            raise ValueError("expected one float64 waveform per channel")
        for start in range(0, count, 262144):
            stop = min(start + 262144, count)
            samples = np.arange(start, stop, dtype=np.int64)
            codes = (samples * 7919 + channel * 104729) % levels
            expected = codes * (500.0 / (levels - 1)) - 200
            if not np.allclose(row[start:stop], expected, rtol=0, atol=1e-10):
                raise ValueError(f"incorrect waveform in channel {channel}")


def measure(path, seconds, full, repeats):
    times = {engine: [] for engine in READERS}
    for run in range(repeats + 1):
        shift = run % len(READERS)
        for engine in READERS[shift:] + READERS[:shift]:
            out = physical_buffers(engine, [seconds * RATE] * CHANNELS)
            begin = time.perf_counter_ns()
            rows = read(engine, path, seconds, full, out)
            elapsed = time.perf_counter_ns() - begin
            if run:
                times[engine].append(elapsed)
            check(rows, seconds, path.suffix == ".bdf")
            del rows, out
    print(
        path.name, seconds, {k: median(v) / 1e6 for k, v in times.items()}, flush=True
    )
    return times


def preview_memory(path, engine):
    # Fresh process per reader. Capture the high-water mark before validation.
    rows = read(
        engine, path, 10, False, physical_buffers(engine, [10 * RATE] * CHANNELS)
    )
    peak = peak_rss()
    check(rows, 10, path.suffix == ".bdf")
    print(peak)


def benchmark(path, duration, repeats):
    synthetic(path, duration, RATE, CHANNELS)
    with path.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    result = {
        "seconds": duration,
        "bytes": path.stat().st_size,
        "sha256": digest,
        "preview_ns": measure(path, 10, False, repeats),
        "preview_peak_rss_bytes": {
            engine: int(
                subprocess.check_output(
                    [sys.executable, __file__, "--memory", str(path), engine]
                )
            )
            for engine in READERS
        },
    }
    if duration <= 3600:
        result["full_ns"] = measure(path, duration, True, repeats)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--memory", nargs=2, help=argparse.SUPPRESS)
    parser.add_argument("--json", type=Path)
    parser.add_argument("--repeats", type=int, default=5)
    parser.add_argument("--minutes", type=int, nargs="+", default=[1, 10, 60])
    args = parser.parse_args()
    if args.memory:
        preview_memory(Path(args.memory[0]), args.memory[1])
        return
    if not args.json or min(args.repeats, *args.minutes) < 1:
        parser.error("provide --json and positive repeats and durations")
    report = {
        "platform": platform.platform(),
        "python": platform.python_version(),
        "versions": {k: version(k) for k in (*READERS, "numpy")},
        "channels": CHANNELS,
        "rate": RATE,
        "repeats": args.repeats,
        "files": {"edf": [], "bdf": []},
    }
    with tempfile.TemporaryDirectory(prefix="fastbdf-scaling-") as directory:
        for minutes in args.minutes:
            for fmt, files in report["files"].items():
                path = Path(directory) / f"{minutes}min.{fmt}"
                files.append(benchmark(path, minutes * 60, args.repeats))
                path.unlink()
                args.json.write_text(
                    json.dumps(report, indent=2) + "\n", encoding="utf-8"
                )


if __name__ == "__main__":
    main()
