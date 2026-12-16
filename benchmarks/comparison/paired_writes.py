"""Compare two installed fastbdf builds on the original 120-second write workload."""

import argparse
import json
import subprocess
import sys
import tempfile
from contextlib import ExitStack
from pathlib import Path
from time import perf_counter_ns


def worker():
    import numpy as np
    import python_runner as bench

    labels = [f"EEG {i:02d}" for i in range(16)]
    data = np.random.default_rng(2026).uniform(-90, 90, (16, 120 * 256))
    rows = list(data)
    with tempfile.TemporaryDirectory() as directory:
        for fmt in sys.stdin:
            path = Path(directory) / ("waves." + fmt.strip())
            path.unlink(missing_ok=True)
            start = perf_counter_ns()
            bench.write("fastbdf Python", path, rows, rate=256, labels=labels)
            ns = perf_counter_ns() - start
            bench.check_written(path, data, rate=256, labels=labels)
            print(ns, flush=True)


def measure(before, after, repeats):
    results = {}
    with ExitStack() as stack:
        procs = {}
        for name, python in (("base", before), ("new", after)):
            proc = stack.enter_context(
                subprocess.Popen(
                    [python, __file__, "--worker"],
                    stdin=subprocess.PIPE,
                    stdout=subprocess.PIPE,
                    text=True,
                )
            )
            stack.callback(proc.stdin.close)
            procs[name] = proc
        for fmt in ("edf", "bdf"):
            times = {name: [] for name in procs}
            for i in range(repeats + 1):
                for name in ("base", "new") if i % 2 == 0 else ("new", "base"):
                    proc = procs[name]
                    proc.stdin.write(fmt + "\n")
                    proc.stdin.flush()
                    line = proc.stdout.readline()
                    if not line:
                        raise RuntimeError(
                            f"{name} benchmark worker exited without a timing"
                        )
                    if i:
                        times[name].append(int(line))
            results[fmt] = times
    return results


if __name__ == "__main__":
    if sys.argv[1:] == ["--worker"]:
        worker()
    else:
        parser = argparse.ArgumentParser(description=__doc__)
        parser.add_argument("--before-python", required=True)
        parser.add_argument("--after-python", required=True)
        parser.add_argument("--repeats", type=int, default=30)
        parser.add_argument("--json", type=Path, required=True)
        args = parser.parse_args()
        if args.repeats < 1:
            parser.error("repeats must be positive")
        result = measure(args.before_python, args.after_python, args.repeats)
        args.json.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
