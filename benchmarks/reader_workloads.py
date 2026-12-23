"""Measure whole-file throughput and replay viewer requests on a continuous recording."""

import argparse
import hashlib
import json
import random
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import fastbdf
import numpy as np

SECOND = 1_000_000_000


def timed(operation, *args, **kwargs):
    start = time.perf_counter_ns()
    rows = operation(*args, **kwargs)
    elapsed = (time.perf_counter_ns() - start) / 1e6
    return elapsed, rows


def open_window(path, ids, stop_ns):
    with fastbdf.Reader(path) as reader:
        return reader.read_physical(
            ids, fastbdf.TimeRange.from_ns(0, stop_ns), as_list=True
        )


def hash_rows(digest, rows):
    for row in rows:
        if row.ndim != 1 or row.dtype != np.float64:
            raise ValueError("expected a one-dimensional float64 waveform")
        digest.update(len(row).to_bytes(8, "little"))
        digest.update(memoryview(row).cast("B"))


def concurrent_reads(reader, ids, visible, jumps, scans):
    ready = threading.Barrier(2)
    done = threading.Event()

    def scan():
        ready.wait()
        start = time.perf_counter_ns()
        try:
            for _ in range(scans):
                reader.read_physical(ids, as_list=True)
            return (time.perf_counter_ns() - start) / 1e6 / scans
        finally:
            done.set()

    samples = []
    with ThreadPoolExecutor(max_workers=1) as pool:
        background = pool.submit(scan)
        ready.wait()
        while not samples or not done.is_set():
            start = jumps[len(samples) % len(jumps)] * SECOND // 4
            elapsed, rows = timed(
                reader.read_physical,
                visible,
                fastbdf.TimeRange.from_ns(start, start + 8 * SECOND),
                as_list=True,
            )
            samples.append(elapsed)
            del rows
        return {
            "mean_scan_ms": background.result(),
            "jump_p95_ms": float(np.percentile(samples, 95)),
            "scans": scans,
            "requests": len(samples),
        }


def measure(path, repeats, windows, concurrent):
    with path.open("rb") as stream:
        header = stream.read(256)
        if header[192:197] in (b"EDF+D", b"BDF+D"):
            raise ValueError("viewer replay needs a continuous recording")
        file_hash = hashlib.sha256(header)
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            file_hash.update(block)

    with fastbdf.Reader(path) as reader:
        ids = list(range(len(reader.signals)))
        if not ids:
            raise ValueError("expected waveform channels")
        duration = int(reader.sample_count(0) / reader.sample_rate(0))
    if duration < 10:
        raise ValueError("viewer replay requires at least 10 seconds")

    timings = {}
    digests = {}
    for name, stop, rounds in [
        ("first10s", 10 * SECOND, max(200, repeats)),
        ("full", 2**63 - 1, repeats),
    ]:
        digest = hashlib.sha256()
        hash_rows(digest, open_window(path, ids, stop))
        digests[name] = digest.hexdigest()
        samples = []
        for _ in range(rounds):
            elapsed, rows = timed(open_window, path, ids, stop)
            samples.append(elapsed)
            del rows
        timings[name] = samples

    # Four adjacent traces, an eight-second viewport and quarter-second scrolls.
    # Both sequential patterns stay within the file. Jumps use the same traces.
    visible = ids[:4]
    steps = (duration - 8) * 4 + 1
    forward = [i % steps for i in range(windows)]
    revisit = [(i // 4 * 4 + (0, 2, 1, 3)[i % 4]) % steps for i in range(windows)]
    rng = random.Random(2026)
    jumps = [rng.randrange(steps) for _ in forward]
    spread = [ids[i] for i in np.linspace(0, len(ids) - 1, len(visible), dtype=int)]

    traces = [
        ("scroll", visible, forward),
        ("backtrack", visible, revisit),
        ("jump", visible, jumps),
        ("jump_spread", spread, jumps),
    ]
    if len(visible) == 4:
        traces.append(("jump_reverse", visible[::-1], jumps))
    if len(ids) >= 8:
        middle = len(ids) // 2
        traces.append(("jump_two_pairs", ids[:2] + ids[middle : middle + 2], jumps))

    with fastbdf.Reader(path) as reader:
        for name, channels, starts in traces:
            requests = [(s * SECOND // 4, (s + 32) * SECOND // 4) for s in starts]
            digest = hashlib.sha256()
            for start, end in requests:
                hash_rows(
                    digest,
                    reader.read_physical(
                        channels, fastbdf.TimeRange.from_ns(start, end), as_list=True
                    ),
                )
            digests[name] = digest.hexdigest()
            samples = []
            for start, end in requests:
                elapsed, rows = timed(
                    reader.read_physical,
                    channels,
                    fastbdf.TimeRange.from_ns(start, end),
                    as_list=True,
                )
                samples.append(elapsed)
                del rows
            timings[name] = samples

        overlap = (
            concurrent_reads(reader, ids, visible, jumps, repeats)
            if concurrent
            else None
        )
    return {
        "file": path.name,
        "file_sha256": file_hash.hexdigest(),
        "output_sha256": digests,
        "summary_ms": {
            k: float(np.percentile(v, 50 if k == "full" else 95))
            for k, v in timings.items()
        },
        "observations_ms": timings,
        "concurrent": overlap,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("files", type=Path, nargs="+")
    parser.add_argument("--repeats", type=int, default=12)
    parser.add_argument("--windows", type=int, default=240)
    parser.add_argument(
        "--concurrent",
        action="store_true",
        help="also jump while a second thread scans the same Reader",
    )
    parser.add_argument("--json", type=Path)
    args = parser.parse_args()
    if min(args.repeats, args.windows) < 1:
        parser.error("repeats and windows must be positive")

    results = [
        measure(path, args.repeats, args.windows, args.concurrent)
        for path in args.files
    ]
    for result in results:
        print(result["file"], result["summary_ms"])
        if args.concurrent:
            print("concurrent", result["concurrent"])
    if args.json:
        args.json.write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
