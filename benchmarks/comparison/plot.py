"""Render detailed read and paired-write figures from archived observations."""

import argparse
import json
from pathlib import Path
from statistics import median

import matplotlib as mpl
from matplotlib import font_manager
from matplotlib.figure import Figure
from matplotlib.lines import Line2D
from matplotlib.patches import Patch
from matplotlib.ticker import MaxNLocator
from table import ENGINES, WORKLOADS

TEAL = "#087870"
BLUE = "#41669a"
GRAY = "#aab7c4"
INK = "#203341"


def style_axis(ax, labels):
    ax.set_yticks(range(len(labels)), labels)
    ax.set_ylim(len(labels) - 0.5, -0.5)
    ax.set_axisbelow(True)
    ax.grid(axis="x", color="#dce3e8", linewidth=0.7)
    ax.xaxis.set_major_locator(MaxNLocator(nbins=5, min_n_ticks=2))
    ax.tick_params(length=0, pad=5, labelcolor=INK)
    for spine in ax.spines.values():
        spine.set_visible(False)


def bar(ax, y, ms, color, height):
    ax.barh(y, ms, height=height, color=color)
    ax.annotate(
        f"{ms:.2f}",
        (ms, y),
        xytext=(4, 0),
        textcoords="offset points",
        va="center",
        fontsize=9,
        color=INK,
    )


def write_figure(report, pairs, zh):
    fig = Figure(figsize=(9.2, 6.6), facecolor="white")
    axes = fig.subplots(2, 2, gridspec_kw={"height_ratios": [6, 2.8]})
    fig.subplots_adjust(
        left=0.18, right=0.975, top=0.85, bottom=0.07, hspace=0.85, wspace=0.65
    )
    fig.text(
        0.025,
        0.95,
        "写入并关闭" if zh else "Write and finalize",
        size=20,
        weight="bold",
    )
    fig.text(
        0.025,
        0.904,
        "中位耗时（ms），越短越快"
        if zh
        else "Median elapsed time in ms · shorter is faster",
        color=INK,
    )
    results = [
        report["files"][fmt]["workloads"]["write"]["summary_ms"]
        for fmt in ("edf", "bdf")
    ]
    # Keep a library on the same row across both formats.
    engines = sorted(
        report.get("engines", ENGINES),
        key=lambda name: results[0].get(name, float("inf")),
    )
    limit = max(max(times.values()) for times in results) * 1.26
    paired = pairs["observations_ns"]
    pair_limit = (
        max(
            median(obs) / 1e6
            for runs in paired.values()
            for fmt in runs.values()
            for obs in fmt.values()
        )
        * 1.2
    )
    for col, fmt in enumerate(("edf", "bdf")):
        ax = axes[0, col]
        style_axis(ax, engines)
        ax.set_title(fmt.upper(), loc="left", weight="bold", fontsize=13)
        ax.set_xlim(0, limit)
        for y, engine in enumerate(engines):
            if engine in results[col]:
                bar(
                    ax,
                    y,
                    results[col][engine],
                    TEAL if engine.startswith("fastbdf") else BLUE,
                    0.55,
                )
            else:
                ax.text(0, y, "—", va="center")
        ax = axes[1, col]
        style_axis(ax, list(paired))
        ax.set_title(fmt.upper(), loc="left", weight="bold", fontsize=12)
        ax.set_xlim(0, pair_limit)
        for y, runs in enumerate(paired.values()):
            for key, shift, color in (("base", -0.17, GRAY), ("new", 0.17, TEAL)):
                bar(ax, y + shift, median(runs[fmt][key]) / 1e6, color, 0.28)
    fig.text(
        0.025,
        0.365,
        "fastbdf 量化优化前后"
        if zh
        else "fastbdf before and after quantization changes",
        fontsize=15,
        weight="bold",
    )
    fig.legend(
        [Patch(color=GRAY), Patch(color=TEAL)],
        ["优化前", "优化后"] if zh else ["Before", "After"],
        loc="center left",
        bbox_to_anchor=(0.017, 0.322),
        frameon=False,
        ncols=2,
    )
    return fig


def read_figure(report, zh):
    engines = report.get("engines", ENGINES)
    fig = Figure(figsize=(9.2, 9.8), facecolor="white")
    axes = fig.subplots(3, 2)
    fig.subplots_adjust(
        left=0.18, right=0.975, top=0.835, bottom=0.04, hspace=0.44, wspace=0.65
    )
    fig.text(
        0.025,
        0.95,
        "读取与打开文件" if zh else "Opening and reading recordings",
        size=20,
        weight="bold",
    )
    fig.text(
        0.025,
        0.914,
        "每个场景单独刻度，越靠左越快。横线表示该库未提供该操作。"
        if zh
        else "Each workload has its own scale. Farther left is faster. A dash marks an unavailable operation.",
        color=INK,
    )
    styles = (("edf", TEAL, "o", -0.13), ("bdf", BLUE, "D", 0.13))
    fig.legend(
        [
            Line2D([], [], color=color, marker=mark, linestyle="none")
            for _, color, mark, _ in styles
        ],
        ["EDF", "BDF"],
        loc="center left",
        bbox_to_anchor=(0.017, 0.885),
        ncols=2,
        frameon=False,
    )
    for ax, (key, en, cn) in zip(
        axes.flat, (w for w in WORKLOADS if w[0] != "write"), strict=True
    ):
        style_axis(ax, engines)
        title = cn if zh else en
        ax.set_title(
            title if key == "digital64" else f"{title} (ms)",
            loc="left",
            fontsize=12,
            weight="bold",
        )
        for fmt, color, mark, shift in styles:
            times = report["files"][fmt]["workloads"][key]["summary_ms"]
            for y, name in enumerate(engines):
                if name in times:
                    x = times[name] * (1000 if key == "digital64" else 1)
                    ax.plot(
                        x,
                        y + shift,
                        marker=mark,
                        markersize=5,
                        color=color,
                        clip_on=False,
                    )
                elif fmt == "edf":
                    ax.text(0, y, "—", va="center", color=INK)
        ax.set_xlim(left=0)
    return fig


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument(
        "--write-pairs",
        type=Path,
        help="also supply paired observations to render the writing figure",
    )
    parser.add_argument("--language", choices=("en", "zh"), default="en")
    parser.add_argument(
        "--font",
        type=Path,
        help="font file for chart labels (Chinese requires CJK glyphs)",
    )
    args = parser.parse_args()
    zh = args.language == "zh"
    if args.font or zh:
        font = args.font or font_manager.findfont(
            font_manager.FontProperties(
                family=[
                    "Noto Sans CJK SC",
                    "Microsoft YaHei",
                    "PingFang SC",
                    "Noto Sans SC",
                ]
            ),
            fallback_to_default=False,
        )
        font_manager.fontManager.addfont(font)
        mpl.rcParams["font.family"] = [
            "DejaVu Sans",
            font_manager.FontProperties(fname=font).get_name(),
        ]
    report = json.loads(args.report.read_bytes())
    if args.write_pairs:
        figure = write_figure(report, json.loads(args.write_pairs.read_bytes()), zh)
    else:
        figure = read_figure(report, zh)
    figure.savefig(args.output, dpi=160)
