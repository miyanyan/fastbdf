"""Generate shared fixtures, run Google Benchmark and pyperf, and merge validated results."""

import argparse
import hashlib
import json
import platform
import subprocess
import sys
import tempfile
from collections import defaultdict
from importlib.metadata import version
from pathlib import Path

import edfio
import numpy as np
import pyperf
from benchmark_env import ALLOCATOR, benchmark_env, engine_pattern, native_engines
from python_runner import (
    CHANNELS,
    EVENTS,
    OPTIONS,
    PYTHON,
    RATE,
    SECONDS,
    WORK,
    check_written,
    write,
)
from table import table

HERE = Path(__file__).resolve().parent
FORMATS = ("edf", "bdf")
CURVE_SECONDS = (15, 30, 60, 120, 300)


def fixtures(directory, data, args):
    duration = data.shape[1] // RATE
    rng = np.random.default_rng(args.seed)
    requests = [
        (int(rng.integers(CHANNELS)), int(rng.integers(RATE * duration - 63)))
        for _ in range(args.windows)
    ]
    with (directory / "workload.txt").open("w", encoding="ascii") as out:
        print(CHANNELS, RATE, duration, args.repeats, args.windows, file=out)
        for channel, offset in requests:
            print(channel, offset, file=out)
    data.tofile(directory / "input.f64")
    files = {}
    for fmt in FORMATS:
        path = directory / f"waves.{fmt}"
        write("edfio", path, data)
        ref = edfio.read_bdf(path) if fmt == "bdf" else edfio.read_edf(path)
        if duration == SECONDS:
            plus = directory / f"annotated.{fmt}"
            type(ref)(
                ref.signals,
                data_record_duration=1,
                annotations=[edfio.EdfAnnotation(*e) for e in EVENTS],
            ).write(plus)
        with (directory / f"{fmt}.f64").open("wb") as out:
            for signal in ref.signals:
                signal.data.astype(np.float64, copy=False).tofile(out)
        with (directory / f"{fmt}.i32").open("wb") as out:
            for ch, start in requests:
                ref.signals[ch].digital[start : start + 64].astype(np.int32).tofile(out)
        files[fmt] = {
            "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
            "workloads": {},
        }
        if duration == SECONDS:
            files[fmt]["plus_sha256"] = hashlib.sha256(plus.read_bytes()).hexdigest()
    return files


def native_run(directory, args, data, engine):
    exe = args.native.resolve()
    if sys.platform == "win32" and not exe.suffix:
        exe = exe.with_suffix(".exe")
    checked = 0
    work = (
        "[^/]+"
        if data.shape[1] == SECONDS * RATE
        else "(full(_mapped|_float32|_reuse)?|write[^/]*)"
    )
    command = [
        exe,
        "--benchmark_out=cpp.json",
        "--benchmark_out_format=json",
        f"--benchmark_filter=^(edf|bdf)/{work}/{engine_pattern(engine)}/",
    ]
    with subprocess.Popen(
        command,
        cwd=directory,
        env=benchmark_env(),
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        text=True,
    ) as proc:
        for line in proc.stdout:
            if line.startswith("validate "):
                filename = line.removeprefix("validate ").strip()
                if Path(filename).name != filename or Path(filename).suffix not in (
                    ".edf",
                    ".bdf",
                ):
                    raise ValueError(f"unexpected output path {filename!r}")
                path = directory / filename
                check_written(path, data)
                path.unlink()
                checked += 1
                print("ok", file=proc.stdin, flush=True)
        if proc.wait():
            raise RuntimeError("Google Benchmark failed")
    return json.loads((directory / "cpp.json").read_bytes()), checked


def native(directory, args, data, versions):
    print("Running Google Benchmark", flush=True)
    report, checked = native_run(directory, args, data, "fastbdf C++")
    context = report["context"]
    engines = native_engines(context)
    for engine in engines[1:]:
        result, count = native_run(directory, args, data, engine)
        report["benchmarks"].extend(result["benchmarks"])
        checked += count
    (directory / "cpp.json").write_text(json.dumps(report, indent=2), encoding="utf8")
    versions["EDFlib"] = context["EDFlib"]
    versions["Google Benchmark"] = context.get("library_version")
    if "BioSig" in context:
        versions["BioSig"] = context["BioSig"]
    else:
        print("BioSig unavailable, using six interfaces", flush=True)
    writers = len(engines) + sum(key.startswith("write") for key in OPTIONS)
    if checked != len(FORMATS) * writers * (args.repeats + 1):
        raise ValueError("missing native write validation")
    times = defaultdict(list)
    for row in report["benchmarks"]:
        if row["run_type"] == "aggregate":
            continue
        if (
            row.get("error_occurred")
            or row["iterations"] != 1
            or row["time_unit"] != "ns"
        ):
            raise ValueError(row)
        fmt, work, name = row["run_name"].split("/")[:3]
        if row["repetition_index"] == 0:
            continue
        times[fmt, work, name].append(round(row["real_time"]))
        if work == "digital_session":
            times[fmt, "digital64", name].extend(
                round(row[f"request_{i}"]) for i in range(args.windows)
            )
    return engines, times, context.get("allocation", "new[]")


def python_times(directory, args):
    print("Running pyperf", flush=True)
    subprocess.run(
        [
            sys.executable,
            HERE / "python_runner.py",
            "--quiet",
            # MNE resolves its config directory from USERPROFILE on Windows.
            "--inherit-environ",
            ",".join(["USERPROFILE", *ALLOCATOR]),
            "--processes",
            "1",
            "--loops",
            "1",
            "--warmups",
            "1",
            "--values",
            str(args.repeats),
            "-o",
            "python.json",
        ],
        cwd=directory,
        env=benchmark_env(),
        check=True,
    )
    times = {}
    for bench in pyperf.BenchmarkSuite.load(str(directory / "python.json")):
        fmt, work, name = bench.get_name().split("/")
        times[fmt, work, name] = [round(v * 1e9) for v in bench.get_values()]
        if work == "digital_session":
            rows = (directory / f"{fmt}-{name}.jsonl").read_text().splitlines()
            times[fmt, "digital64", name] = [
                ns for row in rows[1:] for ns in json.loads(row)
            ]
    return times


def summarize(report, times):
    for fmt, file in report["files"].items():
        file["options"] = {}
        tasks = (
            (*WORK, "digital64") if report["seconds"] == SECONDS else ("full", "write")
        )
        for work in (*tasks, *OPTIONS):
            unavailable = {}
            if work in ("digital_session", "digital64"):
                unavailable["MNE"] = (
                    "Raw exposes calibrated samples without a public digital-code read."
                )
            observations = {}
            count = report["repeats"] * (
                report["windows"] if work == "digital64" else 1
            )
            engines = (
                ("fastbdf C++", "fastbdf Python")
                if work in OPTIONS
                else report["engines"]
            )
            for name in engines:
                if name in unavailable:
                    continue
                values = times[fmt, work, name]
                if len(values) != count or min(values) <= 0:
                    raise ValueError(
                        f"Invalid {fmt}/{work}/{name} observations, expected {count} positive timings"
                    )
                observations[name] = values
            percentile = 95 if work == "digital64" else 50
            group = "options" if work in OPTIONS else "workloads"
            file[group][work] = {
                "percentile": percentile,
                "observations_ns": observations,
                "unavailable": unavailable,
                "summary_ms": {
                    name: float(np.percentile(values, percentile)) / 1e6
                    for name, values in observations.items()
                },
            }


def run_duration(args, duration, output):
    print(f"Recording length {duration} s", flush=True)
    versions = {
        name: version(name)
        for name in ("fastbdf", "numpy", "edfio", "pyEDFlib", "mne", "pyperf")
    }
    data = np.random.default_rng(args.seed).uniform(
        -90, 90, size=(CHANNELS, RATE * duration)
    )
    output.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory(prefix="fastbdf-comparison-") as tmp:
        directory = Path(tmp)
        files = fixtures(directory, data, args)
        engines, times, allocation = native(directory, args, data, versions)
        times.update(python_times(directory, args))
        report = {
            "platform": platform.platform(),
            "allocator_env": ALLOCATOR,
            "python": platform.python_version(),
            "versions": versions,
            "engines": [engines[0], *PYTHON, *engines[1:]],
            "timer": "Google Benchmark real_time and pyperf wall time, one operation per value",
            "channels": CHANNELS,
            "rate": RATE,
            "seconds": duration,
            "repeats": args.repeats,
            "windows": args.windows,
            "seed": args.seed,
            "files": files,
        }
        report["native_matrix_allocation"] = allocation
        if duration == SECONDS and allocation == "MADV_HUGEPAGE":
            report["native_full_new_ns"] = {
                fmt: {name: times[fmt, "full_new", name] for name in engines}
                for fmt in FORMATS
            }
            for controls in report["native_full_new_ns"].values():
                if any(
                    len(v) != args.repeats or min(v) <= 0 for v in controls.values()
                ):
                    raise ValueError("invalid native allocation control")
        summarize(report, times)
        for file in ("cpp.json", "python.json"):
            (output / file).write_bytes((directory / file).read_bytes())
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--native", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--repeats", type=int, default=7)
    parser.add_argument("--windows", type=int, default=64)
    parser.add_argument("--seed", type=int, default=2026)
    args = parser.parse_args()
    if min(args.windows, args.repeats) < 1:
        parser.error("repeats and windows must be positive")
    output = args.output.resolve()
    report = run_duration(args, SECONDS, output)
    series = [
        run_duration(args, duration, output / f"{duration}s")
        for duration in CURVE_SECONDS
    ]
    (output / "curves.json").write_text(
        json.dumps(series, indent=2) + "\n", encoding="utf8"
    )
    (output / "comparison.json").write_text(
        json.dumps(report, indent=2) + "\n", encoding="utf8"
    )
    for lang in ("en", "zh"):
        markdown = "\n".join(table(report, lang)) + "\n"
        (output / f"table-{lang}.md").write_text(markdown, encoding="utf8")
        if lang == "en":
            print(markdown.replace("µs", "us").replace("—", "-"))
    subprocess.run(
        [sys.executable, HERE.parent / "plot_io.py", output, output], check=True
    )
    print(f"Comparison results in {output}")


if __name__ == "__main__":
    main()
