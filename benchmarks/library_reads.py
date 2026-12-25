"""Compare public waveform APIs on identical EDF/BDF files, including Plus events."""

import argparse
import hashlib
import json
import math
import multiprocessing
import platform
import subprocess
import tempfile
import time
from concurrent.futures import ProcessPoolExecutor
from contextlib import ExitStack, contextmanager
from fractions import Fraction
from functools import partial
from importlib.metadata import version
from pathlib import Path

import edfio
import fastbdf
import numpy as np
import pyedflib
from comparison.native import engine_pattern, native_engines

ENGINES = ("fastbdf", "edfio", "pyEDFlib")
COMMON_WORKLOADS = ("open", "first10s", "full", "digital64")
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


def physical_buffers(engine, sizes):
    # Keep channel-ordered views of the matrices so either API writes the
    # same layout without padding, resampling or copying.
    if engine not in ("fastbdf", "fastbdf-mapped", "pyEDFlib"):
        return None
    channels = {}
    for ch, size in enumerate(sizes):
        channels.setdefault(size, []).append(ch)
    matrices = []
    rows = [None] * len(sizes)
    for n, ids in channels.items():
        matrix = np.full((len(ids), n), np.nan)
        matrices.append((ids, matrix))
        for ch, row in zip(ids, matrix, strict=True):
            rows[ch] = row
    return rows, matrices


def physical(
    engine, path, bdf, sizes, stop, full, with_events, groups, out, *, grouped=False
):
    with open_reader(engine, path, bdf, full, groups) as reader:
        events = read_events(engine, reader) if with_events else ()
        if out is not None:
            values, matrices = out
            if engine == "pyEDFlib":
                for ch, row in enumerate(values):
                    reader.readsignal(ch, 0, len(row), row)
            elif full and not grouped:
                reader.read_physical(
                    out=matrices[0][1] if len(matrices) == 1 else values
                )
            else:
                for channels, matrix in matrices:
                    reader.read_physical(
                        channels,
                        fastbdf.TimeRange.from_ns(0, stop * 1_000_000_000),
                        out=matrix,
                    )
        elif engine == "MNE":
            values = [None] * len(sizes)
            for raw, channels in reader:
                data = raw.get_data(stop=sizes[channels[0][0]])
                for (ch, _, scale, *_), row in zip(channels, data, strict=True):
                    row *= scale
                    values[ch] = row
        else:
            values = [
                s.data if full else s.get_data_slice(0, n / s.sampling_frequency)
                for s, n in zip(reader.signals, sizes, strict=True)
            ]
        return values, events


def digital_buffer():
    return np.full(64, -(2**31), dtype=np.int32)


def digital(engine, readers, channel, start, rate, out):
    reader = readers[engine]
    if engine in ("fastbdf", "fastbdf-mapped"):
        if reader.read_digital(
            channel, fastbdf.SampleRange(start), out=out
        ).size != len(out):
            raise ValueError("short fastbdf read")
        return out
    if engine == "pyEDFlib":
        reader.read_digital_signal(channel, start, len(out), out)
        return out
    if engine == "MNE":
        # The Raw API returns physical values. Recover codes using file calibration
        # inside the timer, then check the exact int32 result against every peer.
        for raw, channels in reader:
            for i, (ch, _, scale, gain, offset) in enumerate(channels):
                if ch == channel:
                    row = raw.get_data(picks=[i], start=start, stop=start + 64)[0]
                    out[:] = np.rint((row * scale - offset) / gain)
                    return out
        raise ValueError(f"Missing channel {channel}")
    raw = reader.signals[channel].get_digital_slice(start / rate, (start + 64) / rate)
    # Detach views of edfio's resident signal and return the common int32 dtype.
    out[:] = raw
    return out


def measure(iteration, times, operation, *args, buffers=None):
    engines = tuple(times)
    shift = iteration % len(engines)
    outputs = {}
    for engine in engines[shift:] + engines[:shift]:
        params = (*args, buffers[engine]) if buffers is not None else args
        begin = time.perf_counter_ns()
        result = operation(engine, *params)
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
            codes = [digital_buffer() for _ in requests]
            begin = time.perf_counter_ns()
            with open_reader(engine, path, bdf, groups=groups) as reader:
                readers = {engine: reader}
                for (channel, offset), row in zip(requests, codes, strict=True):
                    start = time.perf_counter_ns()
                    digital(engine, readers, channel, offset, rates[channel], row)
                    elapsed.append(time.perf_counter_ns() - start)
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

    def run(engine):
        result = subprocess.run(
            [
                executable,
                "public",
                path,
                "--benchmark_format=json",
                f"--benchmark_filter=^[^/]+/{engine_pattern(engine)}/",
            ],
            input="\n".join(spec) + "\n",
            capture_output=True,
            text=True,
            check=True,
        )
        return json.loads(result.stdout)

    report = run("fastbdf C++")
    context = report["context"]
    names = [*native_engines(context), "fastbdf C++ mapped"]
    for name in names[1:]:
        report["benchmarks"].extend(run(name)["benchmarks"])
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
    for work in COMMON_WORKLOADS:
        cases = timings[work]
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


def check_physical(outputs, reference_rows, sizes, bounds, expected_events):
    for engine, (_, events) in outputs.items():
        if events != expected_events:
            raise ValueError(f"{engine}: unexpected events {events!r}")
    arrays = [result[0] for result in outputs.values()]
    if reference_rows is not None:
        arrays.insert(0, reference_rows)
    for i, rows in enumerate(zip(*arrays, sizes, strict=True)):
        reference, *peers, size = rows
        for row in (reference, *peers):
            assert row.dtype == np.float64 and row.shape == (size,)
        # Bound validation scratch space so it does not force a heap trim
        # between timed reads of long channels (e.g. Sleep-EDF).
        block = 256 * 1024
        for peer in peers:
            for start in range(0, size, block):
                np.testing.assert_allclose(
                    reference[start : start + block],
                    peer[start : start + block],
                    rtol=1e-12,
                    atol=64 * np.finfo(float).eps * bounds[i],
                )


def python_reads(
    engines,
    path,
    bdf,
    ids,
    counts,
    rates,
    bounds,
    per_record,
    groups,
    duration,
    requests,
    expected_events,
    repeats,
):
    plus = bool(expected_events)
    timings = {work: {e: [] for e in engines} for work in COMMON_WORKLOADS}
    for run in range(repeats + 1):
        measure(run, timings["open"], open_close, path, bdf, groups)
    for work in ("first10s", "full"):
        full = work == "full"
        variants = [(timings[work], physical)]
        fast = [e for e in engines if e in ("fastbdf", "fastbdf-mapped")]
        if full and fast and len(set(counts)) > 1:
            timings["full_grouped"] = {e: [] for e in fast}
            variants.append((timings["full_grouped"], partial(physical, grouped=True)))
        stop = math.ceil((counts[0] // per_record[0]) * duration) if full else 10
        sizes = (
            counts
            if full
            else [
                min(n, math.ceil(stop * spr / duration))
                for n, spr in zip(counts, per_record, strict=True)
            ]
        )
        # A single reader or a fastbdf-only control needs a separate reference.
        args = path, bdf, sizes, stop, full, plus, groups
        reference_rows = None
        if len(engines) == 1 or len(variants) > 1:
            with fastbdf.Reader(path) as reader:
                reference_rows = reader.read_physical(
                    ids,
                    fastbdf.TimeRange.from_ns(0, stop * 1_000_000_000),
                    as_list=True,
                )
        buffers = {e: physical_buffers(e, sizes) for e in engines}
        for run in range(repeats + 1):
            for cases, operation in variants:
                if len(variants) > 1:
                    # A short write must not pass by reusing the other variant's data.
                    for e in fast:
                        for ch in ids:
                            buffers[e][0][ch].fill(np.nan)
                outputs = measure(run, cases, operation, *args, buffers=buffers)
                check_physical(outputs, reference_rows, sizes, bounds, expected_events)
                del outputs
            variants.reverse()
        del reference_rows, buffers

    with ExitStack() as stack:
        readers = {
            e: stack.enter_context(open_reader(e, path, bdf, groups=groups))
            for e in dict.fromkeys((*engines, "fastbdf"))
        }
        buffers = {e: digital_buffer() for e in readers}
        for run, (ch, start) in enumerate([requests[0], *requests]):
            outputs = measure(
                run,
                timings["digital64"],
                digital,
                readers,
                ch,
                start,
                rates[ch],
                buffers=buffers,
            )
            if "fastbdf" not in outputs:
                outputs["fastbdf"] = digital(
                    "fastbdf", readers, ch, start, rates[ch], buffers["fastbdf"]
                )
            for codes in outputs.values():
                assert (
                    codes.dtype == np.int32
                    and codes.shape == (64,)
                    and codes.flags.owndata
                )
                np.testing.assert_array_equal(codes, outputs["fastbdf"])

    return timings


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

    rng = np.random.default_rng(seed)
    requests = []
    for _ in range(windows):
        channel = int(rng.choice(eligible))
        requests.append((channel, int(rng.integers(counts[channel] - 64 + 1))))
    read = partial(
        python_reads,
        path=path,
        bdf=bdf,
        ids=ids,
        counts=counts,
        rates=rates,
        bounds=bounds,
        per_record=per_record,
        groups=groups,
        duration=duration,
        requests=requests,
        expected_events=expected_events,
        repeats=repeats,
    )
    if native:
        # Spawn once per configuration, keeping warm-up and repetitions together.
        timings = {}
        for engine in engines:
            with ProcessPoolExecutor(
                max_workers=1, mp_context=multiprocessing.get_context("spawn")
            ) as pool:
                results = pool.submit(read, (engine,)).result()
            for work, values in results.items():
                timings.setdefault(work, {}).update(values)
        native_versions = native_reads(native, path, repeats, requests, timings)
    else:
        timings = read(engines)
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
        "preallocated": True,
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
