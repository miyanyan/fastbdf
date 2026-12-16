"""Render the English or Chinese results table from one benchmark JSON report."""

import argparse
import json
from pathlib import Path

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
    engines = report["engines"]
    chinese = language == "zh"
    platform = report["platform"].split("-")[0]
    if "WSL2" in report["platform"]:
        platform += " (WSL2)"
    if chinese:
        yield f"# {platform} · {report['seconds']} 秒合成记录"
        yield ""
        yield f"热缓存下测量 {report['repeats']} 次，表中为中位耗时（毫秒）。随机 64 点显示 P95 延迟（微秒）。"
        yield "打开并关闭包括文件头解析和库自动预加载数据的耗时，不主动请求波形。"
    else:
        yield f"# {platform} · {report['seconds']}-second synthetic recordings"
        yield ""
        yield f"Median of {report['repeats']} warm-cache runs in milliseconds. Random reads show P95 latency in microseconds."
        yield "Open + close includes header parsing and any automatic loading, with no explicit waveform request."
    yield ""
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
