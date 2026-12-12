"""Compare public waveform APIs on identical EDF/BDF files, including Plus events."""

import argparse
import hashlib
import json
import math
import platform
import tempfile
import time
from contextlib import ExitStack, contextmanager
from fractions import Fraction
from importlib.metadata import version
from pathlib import Path

import edfio
import fastbdf
import numpy as np
import pyedflib

ENGINES = ("fastbdf", "edfio", "pyEDFlib")
PLUS_EVENTS = (
    (0.25, 0.125, "stimulus α"),
    (63.5, None, "marker"),
    (119.75, 0.25, "end"),
)


def synthetic(path, events=()):
    bdf = path.suffix == ".bdf"
    width = 24 if bdf else 16
    signals = []
    for i, rate in enumerate((128.25, 256, 512, 1024) * 4):
        samples = np.arange(int(rate * 120), dtype=np.int64)
        codes = (samples * 7919 + i * 104729) % (1 << width) - (1 << (width - 1))
        signals.append(
            (edfio.BdfSignal if bdf else edfio.EdfSignal).from_digital(
                codes.astype(np.int32 if bdf else np.int16),
                rate,
                label=f"EEG {i + 1}",
                physical_dimension="uV",
                physical_range=(-200, 300),
            )
        )

    annotations = [edfio.EdfAnnotation(*event) for event in events] if events else None
    (edfio.Bdf if bdf else edfio.Edf)(
        signals, data_record_duration=4, annotations=annotations
    ).write(path)


@contextmanager
def open_reader(engine, path, bdf, full=False):
    if engine in ("fastbdf", "fastbdf-mapped"):
        recording = (
            fastbdf.Reader(path, mapped=True)
            if engine == "fastbdf-mapped"
            else fastbdf.Reader(path)
        )
        with recording as reader:
            yield reader
    elif engine == "pyEDFlib":
        with pyedflib.EdfReader(str(path)) as reader:
            yield reader
    else:
        # BDF always loads digital samples on open in edfio 0.4.18.
        yield (
            edfio.read_bdf(path)
            if bdf
            else edfio.read_edf(path, lazy_load_data=not full)
        )


def open_close(engine, path, bdf):
    with open_reader(engine, path, bdf):
        pass


def read_events(engine, reader):
    if engine in ("fastbdf", "fastbdf-mapped"):
        return tuple(
            (t / 1e9, None if d is None else d / 1e9, text.decode("utf-8"))
            for t, d, text in reader.annotations
        )
    if engine == "pyEDFlib":
        return tuple(
            (float(t), None if d < 0 else float(d), str(text))
            for t, d, text in zip(*reader.readAnnotations(), strict=True)
        )
    return tuple((a.onset, a.duration, a.text) for a in reader.annotations)


def physical(engine, path, bdf, ids, sizes, stop, full, with_events):
    with open_reader(engine, path, bdf, full) as reader:
        events = read_events(engine, reader) if with_events else ()
        if engine in ("fastbdf", "fastbdf-mapped"):
            values = reader.read_physical_window(
                ids, 0, stop * 1_000_000_000, as_list=True
            )
        elif engine == "pyEDFlib":
            values = [
                reader.readSignal(i, n=n) for i, n in zip(ids, sizes, strict=True)
            ]
        else:
            values = [
                s.data if full else s.get_data_slice(0, n / s.sampling_frequency)
                for s, n in zip(reader.signals, sizes, strict=True)
            ]
        return values, events


def digital(engine, readers, channel, start, rate):
    reader = readers[engine]
    if engine in ("fastbdf", "fastbdf-mapped"):
        out = np.empty(64, np.int32)
        if reader.read_digital_into(channel, start, out) != len(out):
            raise ValueError("short fastbdf read")
        return out
    if engine == "pyEDFlib":
        return reader.readSignal(channel, start=start, n=64, digital=True)
    raw = reader.signals[channel].get_digital_slice(start / rate, (start + 64) / rate)
    # Detach views of edfio's resident signal and return the common int32 dtype.
    return np.array(raw, dtype=np.int32, copy=True)


def measure(iteration, times, operation, *args):
    engines = tuple(times)
    shift = iteration % len(engines)
    outputs = {}
    for engine in engines[shift:] + engines[:shift]:
        begin = time.perf_counter_ns()
        result = operation(engine, *args)
        elapsed = (time.perf_counter_ns() - begin) / 1e6
        outputs[engine] = result
        if iteration:
            times[engine].append(elapsed)
    return outputs


def short_read_sessions(path, bdf, requests, rates, engines, repeats):
    """One reader at a time. Include open, all requests (including setup), and close."""
    sessions = {e: [] for e in engines}
    for run in range(repeats + 1):
        first = run % len(engines)
        results = {}
        for engine in engines[first:] + engines[:first]:
            elapsed = []
            codes = []
            begin = time.perf_counter_ns()
            with open_reader(engine, path, bdf) as reader:
                readers = {engine: reader}
                for channel, offset in requests:
                    start = time.perf_counter_ns()
                    row = digital(engine, readers, channel, offset, rates[channel])
                    elapsed.append(time.perf_counter_ns() - start)
                    codes.append(row)
            del readers, reader
            total = time.perf_counter_ns() - begin
            if run:
                sessions[engine].append(
                    {
                        "total_ms": total / 1e6,
                        "p95_us": float(np.percentile(elapsed, 95)) / 1000,
                        "initial_requests_us": [ns / 1000 for ns in elapsed[:2]],
                    }
                )
            results[engine] = codes
        for engine in engines[1:]:
            np.testing.assert_array_equal(results[engine], results[engines[0]])
    return sessions


def benchmark(
    path,
    repeats,
    windows,
    seed,
    expected_events=(),
    engines=ENGINES,
    include_sessions=False,
):
    with path.open("rb") as stream:
        fixed = stream.read(256)
        if fixed[:8] not in (b"0       ", b"\xffBIOSEMI"):
            raise ValueError(f"{path}: expected EDF or BDF")
        plus = fixed[192:196] in (b"EDF+", b"BDF+")
        if plus != bool(expected_events) or (plus and fixed[196:197] != b"C"):
            raise ValueError(
                f"{path}: expected classic input or a generated continuous Plus fixture"
            )
        stream.seek(0)
        digest = hashlib.file_digest(stream, "sha256").hexdigest()

    bdf = fixed[:8] == b"\xffBIOSEMI"
    with fastbdf.Reader(path) as reader:
        ids = list(range(len(reader.signals)))
        counts = [reader.sample_count(i) for i in ids]
        rates = [reader.sample_rate(i) for i in ids]
        bounds = [max(abs(s.physical_min), abs(s.physical_max)) for s in reader.signals]
        per_record = [s.samples_per_record for s in reader.signals]
        layout = [
            {
                "label": s.label,
                "unit": s.unit,
                "samples_per_record": s.samples_per_record,
            }
            for s in reader.signals
        ]

    duration = Fraction(fixed[244:252].decode().strip())
    eligible = [i for i in ids if counts[i] >= 64]
    if not eligible:
        raise ValueError(f"{path}: need at least one channel with 64 samples")

    timings = {
        work: {e: [] for e in engines}
        for work in ("open", "first10s", "full", "digital64")
    }
    for run in range(repeats + 1):
        measure(run, timings["open"], open_close, path, bdf)
    for work in ("first10s", "full"):
        full = work == "full"
        stop = math.ceil((counts[0] // per_record[0]) * duration) if full else 10
        sizes = (
            counts
            if full
            else [
                min(n, math.ceil(stop * spr / duration))
                for n, spr in zip(counts, per_record, strict=True)
            ]
        )
        for run in range(repeats + 1):
            outputs = measure(
                run, timings[work], physical, path, bdf, ids, sizes, stop, full, plus
            )
            for engine, (_, events) in outputs.items():
                if events != expected_events:
                    raise ValueError(f"{engine}: unexpected events {events!r}")
            for i, rows in enumerate(
                zip(*(outputs[e][0] for e in engines), sizes, strict=True)
            ):
                reference, *peers, size = rows
                for row in (reference, *peers):
                    assert row.dtype == np.float64 and row.shape == (size,)
                for peer in peers:
                    np.testing.assert_allclose(
                        reference,
                        peer,
                        rtol=1e-12,
                        atol=64 * np.finfo(float).eps * bounds[i],
                    )
            del outputs

    rng = np.random.default_rng(seed)
    requests = []
    for _ in range(windows):
        channel = int(rng.choice(eligible))
        requests.append((channel, int(rng.integers(counts[channel] - 64 + 1))))
    with ExitStack() as stack:
        readers = {e: stack.enter_context(open_reader(e, path, bdf)) for e in engines}
        for run, (ch, start) in enumerate([requests[0], *requests]):
            outputs = measure(
                run, timings["digital64"], digital, readers, ch, start, rates[ch]
            )
            for codes in outputs.values():
                assert (
                    codes.dtype == np.int32
                    and codes.shape == (64,)
                    and codes.flags.owndata
                )
                np.testing.assert_array_equal(codes, outputs["fastbdf"])

    summary = {}
    for work, samples in timings.items():
        percentile = 95 if work == "digital64" else 50
        summary[work] = {
            e: float(np.percentile(samples[e], percentile)) for e in engines
        }

    report = {
        "file": path.name,
        "sha256": digest,
        "channels": len(ids),
        "bytes": path.stat().st_size,
        "record_duration_s": str(duration),
        "layout": layout,
        "events_s": expected_events,
        "samples": sum(counts),
        "summary_ms": summary,
        "observations_ms": timings,
    }
    if include_sessions:
        report["short_read_sessions"] = short_read_sessions(
            path, bdf, requests, rates, engines, repeats
        )
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--file",
        type=Path,
        action="append",
        default=[],
        help="additional classic EDF or BDF",
    )
    parser.add_argument("--repeats", type=int, default=6)
    parser.add_argument("--windows", type=int, default=200)
    parser.add_argument("--seed", type=int, default=2026)
    parser.add_argument(
        "--include-sessions",
        action="store_true",
        help="also time complete, isolated short-read sessions",
    )
    parser.add_argument(
        "--include-mapped",
        action="store_true",
        help="also measure fastbdf's mapped reader",
    )
    parser.add_argument(
        "--json", type=Path, help="save versions, file hashes and individual timings"
    )
    args = parser.parse_args()
    if min(args.repeats, args.windows) < 1:
        parser.error("repeats and windows must be positive")

    report = {
        "versions": {e: version(e) for e in (*ENGINES, "numpy")},
        "python": platform.python_version(),
        "platform": platform.platform(),
        "seed": args.seed,
        "repeats": args.repeats,
        "windows": args.windows,
        "files": [],
    }
    engines = (*ENGINES, "fastbdf-mapped") if args.include_mapped else ENGINES
    with tempfile.TemporaryDirectory(prefix="fastbdf-bench-") as directory:
        fixtures = []
        for ext in ("edf", "bdf"):
            for stem, events in (("mixed", ()), ("mixed-plus", PLUS_EVENTS)):
                path = Path(directory) / f"{stem}.{ext}"
                synthetic(path, events)
                fixtures.append((path, events))
        for path, events in fixtures + [(path, ()) for path in args.file]:
            result = benchmark(
                path,
                args.repeats,
                args.windows,
                args.seed,
                events,
                engines,
                args.include_sessions,
            )
            report["files"].append(result)
            print(path.name, json.dumps(result["summary_ms"]), flush=True)
    if args.json:
        args.json.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
