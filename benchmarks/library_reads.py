"""Compare public waveform APIs on identical EDF/BDF files, including Plus events."""

import argparse
import hashlib
import json
import math
import platform
import subprocess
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
def open_reader(engine, path, bdf, full=False, groups=None):
    if engine in ("fastbdf", "fastbdf-mapped"):
        recording = (
            fastbdf.Reader(path, mapped=True)
            if engine == "fastbdf-mapped"
            else fastbdf.Reader(path)
        )
        with recording as reader:
            yield reader
    elif engine == "MNE":
        import mne

        read = mne.io.read_raw_bdf if bdf else mne.io.read_raw_edf
        # One Raw per rate avoids interpolation on mixed-rate Sleep-EDF files.
        with ExitStack() as stack:
            readers = []
            for channels in groups:
                raw = stack.enter_context(
                    read(
                        path,
                        include=[c[1] for c in channels],
                        stim_channel=None,
                        preload=False,
                        verbose="ERROR",
                    )
                )
                if raw.ch_names != [c[1] for c in channels]:
                    raise ValueError("Unexpected MNE channel order")
                readers.append((raw, channels))
            yield readers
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


def open_close(engine, path, bdf, groups):
    with open_reader(engine, path, bdf, groups=groups):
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


def physical(engine, path, bdf, ids, sizes, stop, full, with_events, groups=None):
    with open_reader(engine, path, bdf, full, groups) as reader:
        events = read_events(engine, reader) if with_events else ()
        if engine in ("fastbdf", "fastbdf-mapped"):
            values = reader.read_physical_window(
                ids, 0, stop * 1_000_000_000, as_list=True
            )
        elif engine == "MNE":
            values = [None] * len(ids)
            for raw, channels in reader:
                data = raw.get_data(stop=sizes[channels[0][0]])
                for (ch, _, scale, *_), row in zip(channels, data, strict=True):
                    row *= scale
                    values[ch] = row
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
    if engine == "MNE":
        # The Raw API returns physical values. Recover codes using file calibration
        # inside the timer, then check the exact int32 result against every peer.
        for raw, channels in reader:
            for i, (ch, _, scale, gain, offset) in enumerate(channels):
                if ch == channel:
                    row = raw.get_data(picks=[i], start=start, stop=start + 64)[0]
                    return np.rint((row * scale - offset) / gain).astype(np.int32)
        raise ValueError(f"Missing channel {channel}")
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


def short_read_sessions(path, bdf, requests, rates, engines, repeats, groups):
    """One reader at a time. Include open, all requests (including setup), and close."""
    sessions = {e: [] for e in engines}
    for run in range(repeats + 1):
        first = run % len(engines)
        results = {}
        for engine in engines[first:] + engines[:first]:
            elapsed = []
            codes = []
            begin = time.perf_counter_ns()
            with open_reader(engine, path, bdf, groups=groups) as reader:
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


def native_reads(executable, path, repeats, requests, timings):
    # The C++ process reads the original file. Only request coordinates and
    # observations cross the process boundary, outside the timed regions.
    spec = [f"{repeats} {len(requests)}", *(f"{ch} {i}" for ch, i in requests)]
    result = subprocess.run(
        [executable, "public", path, "--benchmark_format=json"],
        input="\n".join(spec) + "\n",
        capture_output=True,
        text=True,
        check=True,
    )
    report = json.loads(result.stdout)
    for row in report["benchmarks"]:
        if row["run_type"] == "aggregate":
            continue
        if (
            row.get("error_occurred")
            or row["iterations"] != 1
            or row["time_unit"] != "ns"
        ):
            raise ValueError(row)
        work, name, _ = row["run_name"].split("/", 2)
        if work == "digital64":
            timings[work][name] = [
                row[f"request_{i}"] / 1e6 for i in range(len(requests))
            ]
        elif row["repetition_index"]:
            timings[work].setdefault(name, []).append(round(row["real_time"]) / 1e6)
    context = report["context"]
    names = ["EDFlib", "fastbdf C++", "fastbdf C++ mapped"]
    if "BioSig" in context:
        names.append("BioSig")
    for work, cases in timings.items():
        expected = len(requests) if work == "digital64" else repeats
        for name in names:
            if len(cases[name]) != expected or min(cases[name]) < 0:
                raise ValueError(f"Invalid native timings for {work}/{name}")
    versions = {
        "EDFlib": context["EDFlib"],
        "Google Benchmark": context["library_version"],
    }
    if "BioSig" in context:
        versions["BioSig"] = context["BioSig"]
    return versions


def benchmark(
    path,
    repeats,
    windows,
    seed,
    expected_events=(),
    engines=ENGINES,
    include_sessions=False,
    native=None,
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
        groups = {}
        if "MNE" in engines:
            for i, s in enumerate(reader.signals):
                gain = (s.physical_max - s.physical_min) / (
                    s.digital_max - s.digital_min
                )
                offset = s.physical_min - gain * s.digital_min
                scale = 1e6 if s.unit == "uV" else 1
                groups.setdefault(rates[i], []).append(
                    (i, s.label, scale, gain, offset)
                )
        layout = [
            {
                "label": s.label,
                "unit": s.unit,
                "samples_per_record": s.samples_per_record,
            }
            for s in reader.signals
        ]

    groups = list(groups.values())
    duration = Fraction(fixed[244:252].decode().strip())
    eligible = [i for i in ids if counts[i] >= 64]
    if not eligible:
        raise ValueError(f"{path}: need at least one channel with 64 samples")

    timings = {
        work: {e: [] for e in engines}
        for work in ("open", "first10s", "full", "digital64")
    }
    for run in range(repeats + 1):
        measure(run, timings["open"], open_close, path, bdf, groups)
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
                run,
                timings[work],
                physical,
                path,
                bdf,
                ids,
                sizes,
                stop,
                full,
                plus,
                groups,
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
        readers = {
            e: stack.enter_context(open_reader(e, path, bdf, groups=groups))
            for e in engines
        }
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

    if native:
        native_versions = native_reads(native, path, repeats, requests, timings)
    summary = {}
    for work, samples in timings.items():
        percentile = 95 if work == "digital64" else 50
        summary[work] = {
            e: float(np.percentile(values, percentile)) for e, values in samples.items()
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
    if native:
        report["native_versions"] = native_versions
        report["duration_s"] = float(duration * (counts[0] // per_record[0]))
    if include_sessions:
        report["short_read_sessions"] = short_read_sessions(
            path, bdf, requests, rates, engines, repeats, groups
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
    parser.add_argument(
        "--public-native",
        type=Path,
        help="Google Benchmark executable for --file inputs",
    )
    parser.add_argument(
        "--public-mne",
        action="store_true",
        help="Compare MNE on the pinned Sleep-EDF and BioSemi recordings",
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
    if args.public_mne:
        report["versions"]["MNE"] = version("mne")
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
                (*engines, "MNE") if args.public_mne and path in args.file else engines,
                args.include_sessions,
                args.public_native if path in args.file else None,
            )
            report["files"].append(result)
            print(path.name, json.dumps(result["summary_ms"]), flush=True)
    if args.json:
        args.json.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
