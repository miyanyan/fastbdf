"""Plot the README workload matrix from a saved benchmark report."""

import argparse
import json
from pathlib import Path

import matplotlib as mpl
import numpy as np
from matplotlib import font_manager
from matplotlib.colors import BoundaryNorm, ListedColormap
from matplotlib.figure import Figure
from table import ENGINES, WORKLOADS


def plot(report, output, language, font):
    zh = language == "zh"
    if font:
        font_manager.fontManager.addfont(font)
        mpl.rcParams["font.family"] = [
            "DejaVu Sans",
            font_manager.FontProperties(fname=font).get_name(),
        ]
    elif zh:
        families = [
            "Noto Sans CJK SC",
            "Noto Sans SC",
            "Microsoft YaHei",
            "PingFang SC",
        ]
        path = font_manager.findfont(
            font_manager.FontProperties(family=families), fallback_to_default=False
        )
        mpl.rcParams["font.family"] = [
            "DejaVu Sans",
            font_manager.FontProperties(fname=path).get_name(),
        ]

    colors = ListedColormap(
        ["#edf6f2", "#cce7dc", "#95cfbe", "#58ad9e", "#257e79", "#155757"]
    )
    colors.set_bad("#eff0f2")
    norm = BoundaryNorm([1, 2, 4, 8, 16, 32, np.inf], colors.N, clip=True)
    ink = "#17323a"
    figure = Figure(figsize=(9.4, 7.0), facecolor="white")
    axes = figure.subplots(2, 1)
    figure.subplots_adjust(left=0.27, right=0.98, top=0.80, bottom=0.035, hspace=0.31)
    figure.text(
        0.035,
        0.935,
        "各库相对耗时" if zh else "Time relative to the fastest library",
        size=21,
        weight="bold",
        color=ink,
    )
    figure.text(
        0.035,
        0.875,
        "每行最快为 1×。颜色越深，耗时越长。灰色横线表示不支持。"
        if zh
        else "Fastest in each row = 1×. Darker cells took longer. A gray dash marks an unsupported operation.",
        size=10.5,
        color="#395562",
    )

    for fmt, ax in zip(("edf", "bdf"), axes, strict=True):
        workloads = report["files"][fmt]["workloads"]
        ratios = np.full((len(WORKLOADS), len(ENGINES)), np.nan)
        for row, (key, _, _) in enumerate(WORKLOADS):
            result = workloads[key]
            times = result["summary_ms"]
            fastest = min(times.values())
            for col, engine in enumerate(ENGINES):
                if engine not in result["unavailable"]:
                    ratios[row, col] = times[engine] / fastest

        ax.pcolormesh(
            np.arange(len(ENGINES) + 1) - 0.5,
            np.arange(len(WORKLOADS) + 1) - 0.5,
            ratios,
            cmap=colors,
            norm=norm,
            edgecolors="white",
            linewidth=1.5,
        )
        ax.invert_yaxis()
        ax.set_xticks(range(len(ENGINES)), ENGINES, fontsize=10, weight="bold")
        ax.xaxis.tick_top()
        labels = [
            item[2 if zh else 1].replace(" (µs)", "").replace("（µs）", "")
            for item in WORKLOADS
        ]
        ax.set_yticks(range(len(labels)), labels, fontsize=10)
        ax.tick_params(length=0, pad=7, colors=ink)
        for spine in ax.spines.values():
            spine.set_visible(False)
        ax.text(
            -0.035,
            1.055,
            fmt.upper(),
            transform=ax.transAxes,
            ha="right",
            color="#176460",
            size=13,
            weight="bold",
        )
        for (row, col), ratio in np.ndenumerate(ratios):
            label = "—" if np.isnan(ratio) else f"{ratio:.2f}×"
            ax.text(
                col,
                row,
                label,
                ha="center",
                va="center",
                size=10,
                color="white" if ratio >= 16 else ink,
                weight="bold" if ratio == 1 else "normal",
            )

    figure.savefig(output, dpi=180)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--language", choices=("en", "zh"), default="en")
    parser.add_argument(
        "--font",
        type=Path,
        help="font file for chart labels (Chinese requires CJK glyphs)",
    )
    args = parser.parse_args()
    plot(
        json.loads(args.report.read_text(encoding="utf-8")),
        args.output,
        args.language,
        args.font,
    )
