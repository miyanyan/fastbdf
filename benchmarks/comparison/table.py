"""Render the English or Chinese results table from one benchmark JSON report."""

import argparse
import json
from pathlib import Path

ENGINES = ("fastbdf", "edfio", "pyEDFlib", "MNE", "EDFlib", "BioSig")
WORKLOADS = (
    ("open", "Open + close", "打开并关闭"),
    ("first10s", "First 10 s", "前 10 秒"),
    ("full", "Full recording", "全量读取"),
    ("digital64", "Random 64 samples, P95 (µs)", "随机 64 点 P95（µs）"),
    ("digital_session", "Random session", "完整随机读取会话"),
    ("annotations", "Plus annotations", "Plus 注释"),
    ("write", "Write + finalize", "写入并关闭"),
)


def table(report, language):
    engines = report.get("engines", ENGINES)
    chinese = language == "zh"
    titles = ("格式", "场景") if chinese else ("Format", "Workload")
    yield "| " + " | ".join((*titles, *engines)) + " |"
    yield "| --- | --- |" + " ---: |" * len(engines)
    for fmt in ("edf", "bdf"):
        for key, english, translated in WORKLOADS:
            result = report["files"][fmt]["workloads"][key]
            row = [fmt.upper(), translated if chinese else english]
            for name in engines:
                if name in result["unavailable"]:
                    row.append("—")
                else:
                    value = result["summary_ms"][name]
                    row.append(
                        f"{value * 1000:.2f}" if key == "digital64" else f"{value:.3f}"
                    )
            yield "| " + " | ".join(row) + " |"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path)
    parser.add_argument("--language", choices=("en", "zh"), default="en")
    args = parser.parse_args()
    print(
        "\n".join(
            table(json.loads(args.report.read_text(encoding="utf-8")), args.language)
        )
    )
