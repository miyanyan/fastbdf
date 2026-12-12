"""Check benchmark validation and the PR slowdown signal without timing a machine."""

import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from compare_benchmarks import CASES, measure, summary, timings


def report():
    return {
        "benchmarks": [
            {"name": name, "time_unit": "ns", "real_time": 2000, "cpu_time": 1000}
            for name in CASES
        ]
    }


class BenchmarkComparison(unittest.TestCase):
    def test_clock_and_alternation(self):
        with tempfile.TemporaryDirectory() as directory, patch("subprocess.run") as run:
            run.return_value.stdout = json.dumps(report()).encode()
            runs = measure(Path("base"), Path("candidate"), Path(directory))
            order = [call.args[0][0].name for call in run.call_args_list]
            self.assertEqual(order, ["base", "candidate", "candidate", "base"] * 3)
            self.assertEqual(len(list(Path(directory).glob("*.json"))), 12)
            self.assertEqual(runs["base"], runs["candidate"])
            self.assertEqual(runs["base"][0]["decode/edf_digital/1024"], 1000)
            self.assertEqual(runs["base"][0]["fastbdf/write/64/real_time"], 2000)

    def test_incomplete_or_invalid_measurements_fail(self):
        rows = report()["benchmarks"]
        for invalid in (rows[:-1], rows + rows[:1]):
            with self.assertRaises(ValueError):
                timings({"benchmarks": invalid})
        for change in (
            {"error_occurred": True},
            {"skipped": True},
            {"time_unit": "ms"},
            {"cpu_time": float("nan")},
            {"cpu_time": 0},
        ):
            data = report()
            data["benchmarks"][0].update(change)
            with self.subTest(change=change), self.assertRaises(ValueError):
                timings(data)

    def test_only_consistent_slowdowns_are_highlighted(self):
        def compare(times):
            base = [dict.fromkeys(CASES, 100)] * 6
            return summary(base, [dict.fromkeys(CASES, t) for t in times])

        self.assertIn("**Review", compare([115, 115, 115, 115, 115, 90]))
        self.assertNotIn("**Review", compare([120, 120, 120, 120, 90, 90]))
        self.assertNotIn("**Review", compare([101, 101, 101, 101, 101, 500]))
