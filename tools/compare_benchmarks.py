"""Compare native fastbdf benchmarks in alternating order on a single machine."""

import argparse
import json
import math
import subprocess
from pathlib import Path
from statistics import median

CASES = {
    "decode/edf_digital/1024": "EDF digital decode",
    "decode/bdf_digital/1024": "BDF digital decode",
    "decode/edf_physical/1024": "EDF physical decode",
    "decode/bdf_physical/1024": "BDF physical decode",
    "fastbdf/full_window/64/real_time": "BDF+ full window",
    "fastbdf/random_windows/64/real_time": "BDF+ 512 short reads",
    "fastbdf/write/64/real_time": "BDF+ write and finalize",
}
PAIRS = 6


def timings(report):
    values = {}
    for row in report["benchmarks"]:
        name = row["name"]
        if row.get("error_occurred") or row.get("skipped"):
            raise ValueError(f"{name} failed: {row.get('error_message', 'skipped')}")
        if name in values or name not in CASES:
            raise ValueError(f"Unexpected benchmark row {name}")
        value = row["real_time" if name.endswith("/real_time") else "cpu_time"]
        if row["time_unit"] != "ns" or not math.isfinite(value) or value <= 0:
            raise ValueError(f"Invalid nanosecond timing for {name}")
        values[name] = value
    missing = CASES.keys() - values.keys()
    if missing:
        raise ValueError(f"Missing benchmarks: {sorted(missing)}")
    return values


def measure(base, candidate, output):
    output.mkdir(parents=True, exist_ok=True)
    runs = {"base": [], "candidate": []}
    order = [("base", base), ("candidate", candidate)]
    for pair in range(PAIRS):
        for label, executable in order:
            path = output / f"{label}-{pair + 1}.json"
            process = subprocess.run(
                [
                    executable.resolve(),
                    "64",
                    "--benchmark_min_time=0.05s",
                    "--benchmark_filter=^(decode/|fastbdf/(write|full_window|random_windows)/)",
                    "--benchmark_format=json",
                ],
                check=True,
                stdout=subprocess.PIPE,
            )
            path.write_bytes(process.stdout)
            runs[label].append(timings(json.loads(process.stdout)))
        order.reverse()
    return runs


def summary(base, candidate):
    lines = [
        "### Native benchmark comparison",
        "",
        "Six alternating pairs. Decode uses CPU time, file operations use elapsed time.",
        "Times are medians. Change is the median of the paired ratios. Positive means slower.",
        "",
        "| Workload | Base (µs) | Candidate (µs) | Change | Slower pairs |",
        "| --- | ---: | ---: | ---: | ---: |",
    ]
    for case, title in CASES.items():
        before = [run[case] for run in base]
        after = [run[case] for run in candidate]
        ratios = [b / a for a, b in zip(before, after, strict=True)]
        typical = median(ratios)
        slower = sum(ratio > 1 for ratio in ratios)
        if typical >= 1.15 and slower >= 5:
            title = f"**Review {title}**"
        lines.append(
            f"| {title} | {median(before) / 1000:.4g} | {median(after) / 1000:.4g} "
            f"| {typical - 1:+.1%} | {slower}/{len(ratios)} |"
        )
    lines.extend(
        ["", "Review marks a slowdown of at least 15% with five or more slower pairs."]
    )
    return "\n".join(lines)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("base", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--output", type=Path, default=Path("build/paired-benchmarks"))
    args = parser.parse_args()
    result = summary(**measure(args.base, args.candidate, args.output))
    (args.output / "summary.md").write_text(result + "\n", encoding="utf-8")
    print(result)
