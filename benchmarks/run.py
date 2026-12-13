"""Run the standalone native and Python benchmarks sequentially from Pixi."""

import argparse
import os
import subprocess
import sys
from pathlib import Path

from comparison.benchmark_env import benchmark_env

HERE = Path(__file__).resolve().parent
BUILD = HERE.parent / "build" / "mne-bench"
BIN = BUILD / "bin"
NATIVE = BIN / ("fastbdf_bench.exe" if sys.platform == "win32" else "fastbdf_bench")


def recordings(directory):
    if not directory:
        return []
    root = Path(directory)
    if (root / "sleep-edf").is_dir():
        paths = [
            root / "sleep-edf/SC4001E0-PSG.edf",
            root / "biosemi/sub-001_task-26ByBiosemi_eeg.bdf",
        ]
    else:
        # Flat directories used by the original public comparisons.
        paths = [
            root / "SC4001E0-PSG-complete.edf",
            root / "sub-001_task-26ByBiosemi_eeg.bdf",
        ]
    return [path.resolve(strict=True) for path in paths]


def run(command, log):
    # Keep a combined log and stop at the first failed measurement or validation.
    print(" ".join(map(str, command)), file=log, flush=True)
    with subprocess.Popen(
        command,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        encoding="utf8",
        env={**benchmark_env(), "PYTHONIOENCODING": "utf8"},
    ) as process:
        for line in process.stdout:
            print(line, end="", flush=True)
            print(line, end="", file=log)
        if process.wait():
            raise SystemExit(process.returncode)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--public", action="store_true", help="Use the verified public recordings"
    )
    parser.add_argument("--output", type=Path, default=BUILD / "results")
    parser.add_argument("--suite", choices=("mne", "libraries", "native", "python-mne"))
    args = parser.parse_args()
    directory = (
        HERE.parent / ".cache/datasets"
        if args.public
        else os.getenv("FASTBDF_BENCHMARK_DATA")
    )
    files = (
        recordings(directory) if args.suite in (None, "libraries", "python-mne") else []
    )
    results = args.output.resolve()
    results.mkdir(parents=True, exist_ok=True)
    python = sys.executable
    suites = {
        "mne": [python, HERE / "mne_bench.py", BIN / "fastbdf_mne_bench"],
        "libraries": [
            python,
            HERE / "library_reads.py",
            "--include-mapped",
            "--repeats",
            "9",
            "--windows",
            "240",
            "--seed",
            "2026",
            "--json",
            results / "python-reads.json",
        ],
        "native": [
            NATIVE,
            "1000",
            "--benchmark_filter=^(fastbdf|EDFlib)/(write|scan_single|scan_all|full_window|random_windows|random_request_p95|first_screen_p95)/",
            "--benchmark_min_warmup_time=0.1",
            "--benchmark_min_time=0.15s",
            "--benchmark_repetitions=7",
            "--benchmark_enable_random_interleaving=true",
            "--benchmark_display_aggregates_only=true",
            f"--benchmark_out={results / 'native.json'}",
            "--benchmark_out_format=json",
        ],
        "python-mne": [python, HERE / "python_bench.py"],
    }
    if files:
        psg, biosemi = files
        suites["libraries"].extend(
            ["--file", psg, "--file", biosemi, "--public-native", NATIVE]
        )
        if args.public:
            suites["libraries"].append("--public-mne")
        suites["python-mne"].extend(["--file", biosemi])
    with (results / "benchmark.log").open("w", encoding="utf8") as log:
        for name, command in suites.items():
            if args.suite is None or name == args.suite:
                print(f"Running {name}", flush=True)
                run(command, log)
        if args.public and args.suite in (None, "libraries"):
            run([python, HERE / "plot_io.py", results, results, "--public-only"], log)
    print(f"Results in {results}")


if __name__ == "__main__":
    main()
