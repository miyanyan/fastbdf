"""Render the timing and preview figures from archived JSON observations."""

import argparse
import json
from pathlib import Path
from statistics import median

import tomllib
from matplotlib.figure import Figure
from matplotlib.lines import Line2D
from matplotlib.ticker import FuncFormatter, MaxNLocator

# Index, marker and line style stay the same across formats and themes.
ENGINES = {
    "fastbdf C++": (0, "o", "-"),
    "fastbdf Python": (1, "D", "--"),
    "MNE": (2, "s", "-"),
    "BioSig": (3, "^", "-"),
    "edfio": (4, "v", "-"),
    "EDFlib": (5, "P", "-"),
    "pyEDFlib": (6, "X", "-"),
}
READ = [
    ("float64", "full"),
    ("Mapped", "full_mapped"),
    ("float32", "full_float32"),
]
WRITE = [
    ("Signals · reject", "write"),
    ("Signals · clamp", "write_clamp"),
    ("Record · reject", "write_record"),
    ("Record · clamp", "write_record_clamp"),
]


def read_options(report):
    # Archived reports measured preallocation as a separate variant.
    return (
        READ if report.get("preallocated") else READ + [("Preallocated", "full_reuse")]
    )


def ms(report, fmt, key, name):
    file = report["files"][fmt]
    group = file["workloads"] if key in file["workloads"] else file["options"]
    return median(group[key]["observations_ns"][name]) / 1e6


def curves(reports, dark, operation, fmt=None, language=None):
    """Draw a single operation and rank its endpoints at the longest duration."""
    bg, ink, muted, grid, colors = (
        (
            "#0d1117",
            "#e6edf3",
            "#a5b0c1",
            "#293240",
            (
                "#859aff",
                "#3adcb7",
                "#e5b068",
                "#d991c1",
                "#69bddc",
                "#b59cf7",
                "#a3afbd",
            ),
        )
        if dark
        else (
            "#ffffff",
            "#172741",
            "#52647d",
            "#e2e8f1",
            (
                "#354fe3",
                "#00816b",
                "#b36909",
                "#ac4784",
                "#227ea0",
                "#7956b6",
                "#607287",
            ),
        )
    )
    speed = fmt is None
    read = operation == "read"
    key = "full" if read else "write"
    durations = [r["seconds"] for r in reports]
    title = "Full read" if read else "Write + close"
    variants = read_options(reports[-1]) if read else WRITE
    series = []
    if speed:
        title += "  ·  Speedup over EDFlib"
        for f, i in (("edf", 0), ("bdf", 1)):
            for lang, marker, ls in (("C++", "o", "-"), ("Python", "D", "--")):
                values = [
                    ms(r, f, key, "EDFlib") / ms(r, f, key, "fastbdf " + lang)
                    for r in reports
                ]
                series.append((f"{f.upper()} · {lang}", values, (i, marker, ls)))
    elif language:
        title = f"{fmt.upper()}  ·  {language}  ·  {title}"
        for i, (label, variant) in enumerate(variants):
            values = [ms(r, fmt, variant, "fastbdf " + language) for r in reports]
            if variant == "full_mapped":
                label = "mapped" if language == "C++" else "mapped=True"
            style = (i, ("o", "D", "s", "^")[i], ("-", "--", "-", "--")[i])
            series.append((label, values, style))
    else:
        title = f"{fmt.upper()}  ·  {title}"
        for name in reports[-1]["engines"]:
            values = [ms(r, fmt, key, name) for r in reports]
            series.append((name, values, ENGINES[name]))

    fig = Figure(figsize=(10.5, 4.55), facecolor=bg)
    ax = fig.add_axes((0.065, 0.155, 0.566, 0.645), facecolor=bg)
    ax.spines[:].set_visible(False)
    ax.grid(axis="y", color=grid, lw=1)
    ax.tick_params(length=0, pad=8, colors=muted, labelsize=11)
    ax.set_axisbelow(True)
    limit = max(max(values) for _, values, _ in series)
    if language:
        # Keep the axes comparable between the C++ and Python option charts.
        limit = max(
            ms(r, fmt, variant, engine)
            for r in reports
            for _, variant in variants
            for engine in ("fastbdf C++", "fastbdf Python")
        )
    if speed:
        ax.set_xscale("log")
        ax.set_xlim(durations[0] * 0.955, durations[-1])
        ax.set_xticks(durations, ["15 s", "30 s", "1 min", "2 min", "5 min", "10 min"])
        ax.minorticks_off()
        ax.axhline(1, color=muted, ls=":", lw=1.2)
        limit = max(1, limit)
    else:
        ax.set_xlim(0, durations[-1])
        ax.set_xticks([0, 60, 120, 300, 600], ["0", "1m", "2m", "5m", "10m"])
    ticks = MaxNLocator(nbins=6, steps=[1, 2, 2.5, 5, 10]).tick_values(0, limit * 1.08)
    if speed:
        # Label parity even when the automatic tick spacing exceeds 1×.
        ticks = sorted([1, *(t for t in ticks if abs(t - 1) > limit * 0.09)])
    ax.set_yticks(ticks)
    ax.set_ylim(0, limit * 1.08)
    ax.yaxis.set_major_formatter(
        FuncFormatter(lambda v, _: f"{v:g}" + ("×" if speed else ""))
    )

    fig.text(0.02, 0.9, title, fontsize=17, weight="bold", color=ink)
    direction = (
        "Higher is faster" if speed else "Median time (ms)   ·   Lower is faster"
    )
    fig.text(0.02, 0.837, direction, fontsize=11, color=muted)
    axis = "Recording duration" + (" (log scale)" if speed else "")
    fig.text(0.345, 0.027, axis, ha="center", fontsize=11, color=muted)

    if not speed and not language:
        baseline = ms(reports[-1], fmt, key, "EDFlib")
        for lang, x, color in (("C++", 0.69, colors[0]), ("Python", 0.845, colors[1])):
            ratio = baseline / ms(reports[-1], fmt, key, "fastbdf " + lang)
            fig.text(x, 0.90, f"{ratio:.2f}×", fontsize=19, color=color, weight="bold")
            fig.text(x, 0.837, lang + " vs EDFlib", fontsize=10, color=muted)

    fig.text(0.69, 0.734, "At 10 minutes", color=muted, fontsize=11)
    fig.text(
        0.98,
        0.734,
        "Speedup" if speed else "Time (ms)",
        ha="right",
        color=muted,
        fontsize=11,
    )
    ranked = sorted(series, key=lambda item: item[1][-1], reverse=speed)
    for row, (label, values, (i, marker, ls)) in enumerate(ranked):
        emphasis = label.startswith("fastbdf")
        color = colors[i]
        style = {
            "color": color,
            "ls": ls,
            "lw": 3.2 if emphasis else 2.1,
            "marker": marker,
            "markersize": 6 if emphasis else 5,
            "markerfacecolor": bg if ls == "--" else color,
            "markeredgewidth": 1.45,
            "clip_on": False,
        }
        ax.plot(
            durations, values, label=label, zorder=4 + i if emphasis else 3, **style
        )
        y = 0.66 - row * (0.092 if len(series) > 4 else 0.135)
        fig.add_artist(
            Line2D(
                [0.69, 0.709, 0.728],
                [y] * 3,
                markevery=[1],
                transform=fig.transFigure,
                **style,
            )
        )
        weight = "bold" if emphasis else "normal"
        fig.text(0.74, y, label, va="center", color=color, weight=weight, fontsize=11.2)
        value = f"{values[-1]:.2f}" + ("×" if speed else "")
        fig.text(
            0.98,
            y,
            value,
            ha="right",
            va="center",
            color=ink,
            weight=weight,
            fontsize=11.2,
        )
    return fig


def charts():
    for operation in ("read", "write"):
        yield f"speed-{operation}", operation, None, None
        for fmt in ("edf", "bdf"):
            yield f"{fmt}-{operation}", operation, fmt, None
            for language, slug in (("C++", "cpp"), ("Python", "python")):
                yield f"{fmt}-{operation}-{slug}", operation, fmt, language


def synthetic_data(reports):
    latest = reports[-1]
    data = {
        key: latest[key]
        for key in ("channels", "rate", "repeats", "versions", "platform")
    }
    data["allocator_env"] = latest.get("allocator_env", {})
    if any(r.get("allocator_env", {}) != data["allocator_env"] for r in reports):
        raise ValueError("Cannot combine different allocator settings")
    if latest.get("preallocated"):
        data["preallocated"] = True
    data["seconds"] = [r["seconds"] for r in reports]
    for fmt in ("edf", "bdf"):
        file = latest["files"][fmt]
        cases = file["workloads"] | file["options"]
        data[fmt] = {
            key: {
                name: [ms(r, fmt, key, name) for r in reports]
                for name in cases[key]["observations_ns"]
            }
            for _, key in read_options(latest) + WRITE
        }
    return data


def public_runs(results):
    """Select only the two pinned public files, never arbitrary --file inputs."""
    manifest = Path(__file__).resolve().parents[1] / "assets/datasets.toml"
    sources = tomllib.loads(manifest.read_text(encoding="utf8"))
    run = json.loads((results / "python-reads.json").read_bytes())
    files = {f["sha256"]: f for f in run.pop("files")}
    run["files"] = {
        key: files[sources[key][0]["sha256"]] for key in ("sleep-edf", "biosemi")
    }
    return [run]


def public_data(runs):
    """Show one complete invocation, keeping its timed observations in order."""
    # Historical archives also contain an independent repeat. Never pool the two.
    run = runs[0]
    records = {}
    for key, item in run["files"].items():
        rates = sorted(
            {
                int(ch["samples_per_record"]) / float(item["record_duration_s"])
                for ch in item["layout"]
            }
        )
        observations = item["observations_ms"]
        for work, cases in observations.items():
            expected = run["windows"] if work == "digital64" else run["repeats"]
            if any(len(times) != expected for times in cases.values()):
                raise ValueError(f"Incomplete observations for {key}/{work}")
        records[key] = {
            **({"preallocated": True} if run.get("preallocated") else {}),
            "file": item["file"],
            "channels": item["channels"],
            "seconds": item["duration_s"],
            "rates": rates,
            "platform": run["platform"],
            "allocator_env": run.get("allocator_env", {}),
            "versions": run["versions"] | item["native_versions"],
            "repeats": run["repeats"],
            "windows": run["windows"],
            "times": item["summary_ms"],
            "observations": observations,
        }
    return records


def read_results(directory):
    main = json.loads((directory / "comparison.json").read_bytes())
    reports = json.loads((directory / "curves.json").read_bytes()) + [main]
    archive = directory / "public.json"
    recordings = json.loads(archive.read_bytes()) if archive.exists() else None
    return reports, recordings


def platform_data(reports, recordings):
    # Keep platform-specific versions, reader sets and raw observations together.
    runs = [*reports, *(recordings or [])]
    if len({r.get("preallocated", False) for r in runs}) != 1:
        raise ValueError("Cannot mix benchmark buffer policies")
    platform = runs[0]["platform"]
    if any(r["platform"] != platform for r in runs):
        raise ValueError("Cannot mix platforms within a benchmark run")
    data = synthetic_data(reports) if reports else {}
    if recordings:
        data["public"] = public_data(recordings)
    return platform.split("-")[0].lower(), data


def interactive(reports, target, recordings=None, *, windows=None):
    """Render one local run or a matched pair of Linux and Windows archives."""
    system, first = platform_data(reports, recordings)
    data = {system: first}
    if windows is not None:
        other, public = read_results(windows)
        name, second = platform_data(other, public)
        if system != "linux" or name != "windows":
            raise ValueError("Expected Linux results and a Windows archive")
        if first.get("preallocated") != second.get("preallocated"):
            raise ValueError("Different benchmark buffer policies across platforms")
        for left, right in zip(reports, other, strict=True):
            for key in ("channels", "rate", "seconds", "repeats", "seed"):
                if left[key] != right[key]:
                    raise ValueError(f"Different synthetic {key} across platforms")
            for fmt in ("edf", "bdf"):
                if left["files"][fmt]["sha256"] != right["files"][fmt]["sha256"]:
                    raise ValueError(
                        f"Different synthetic {fmt} inputs across platforms"
                    )
        if bool(recordings) != bool(public):
            raise ValueError("Both platforms must cover the same datasets")
        if public:
            for key in ("seed", "repeats", "windows"):
                if recordings[0][key] != public[0][key]:
                    raise ValueError(f"Different public {key} across platforms")
            for key, item in recordings[0]["files"].items():
                if item["sha256"] != public[0]["files"][key]["sha256"]:
                    raise ValueError(f"Different recordings for {key}")
        data[name] = second
    # The archived example doubles as the template for local benchmark runs.
    template = Path(__file__).resolve().parents[1] / "docs/assets/benchmark.html"
    head, marker, rest = template.read_text(encoding="utf8").partition(
        '<script id="data" type="application/json">'
    )
    _, end, tail = rest.partition("</script>")
    if not marker or not end:
        raise ValueError("Missing embedded benchmark data block")
    payload = json.dumps(data, separators=(",", ":")).replace("<", r"\u003c")
    target.write_text(head + marker + payload + end + tail, encoding="utf8")


def sleep_overview(run, dark):
    """Compare default full reads of the same public recording on a linear scale."""
    recording = run["files"]["sleep-edf"]
    samples = recording["observations_ms"]["full"]
    times = {
        ("fastbdf Python" if name == "fastbdf" else name): median(values)
        for name, values in samples.items()
        if name in ENGINES or name == "fastbdf"
    }
    hours, minutes = divmod(int(recording["duration_s"] // 60), 60)
    system = (
        "Linux (WSL2)" if "WSL2" in run["platform"] else run["platform"].split("-")[0]
    )
    bg, ink, muted, line, cpp, python, peer = (
        ("#0d1117", "#f0f6fc", "#abbad0", "#293344", "#8eabff", "#44dbc1", "#768aa6")
        if dark
        else (
            "#ffffff",
            "#13223e",
            "#4f627f",
            "#e1e8f1",
            "#3452ef",
            "#008373",
            "#8597b1",
        )
    )
    height = 168 + 30 * len(times)
    fig = Figure(figsize=(8.6, height / 100), facecolor=bg)
    ax = fig.add_axes((0, 0, 1, 1), xlim=(0, 860), ylim=(height, 0))
    ax.set_axis_off()

    def label(x, y, text, size, color, bold=False, align="left"):
        ax.text(
            x,
            y,
            text,
            fontsize=size,
            color=color,
            weight="bold" if bold else "normal",
            va="center",
            ha=align,
        )

    label(20, 22, "SLEEP-EDF    /    RECORDING LENGTH", 10, muted, True)
    label(840, 22, "fastbdf C++    /    FULL READ", 10, cpp, True, "right")
    label(16, 68, f"{hours} h {minutes:02} min", 36, ink, True)
    label(844, 68, f"{times['fastbdf C++']:.2f} ms", 39, cpp, True, "right")
    ax.annotate(
        "",
        xy=(515, 68),
        xytext=(380, 68),
        arrowprops={"arrowstyle": "->", "lw": 2.3, "color": cpp, "mutation_scale": 19},
    )
    label(
        20,
        110,
        f"{recording['channels']} channels  ·  {recording['samples']:,} samples",
        11,
        muted,
    )
    label(
        840,
        110,
        f"{system}  ·  Warm cache  ·  Median of {run['repeats']} runs",
        11,
        muted,
        align="right",
    )
    ax.axhline(137, color=line, lw=1)
    scale = 545 / max(times.values())
    for i, (name, value) in enumerate(sorted(times.items(), key=lambda row: row[1])):
        y = 163 + 30 * i
        color = {"fastbdf C++": cpp, "fastbdf Python": python}.get(name, peer)
        fast = name.startswith("fastbdf")
        label(20, y, name, 11, color if fast else ink, fast)
        width = value * scale
        ax.barh(y, width, height=13, left=175, color=color)
        label(187 + width, y, f"{value:.2f} ms", 11, color if fast else ink, fast)
    return fig


def preview(report):
    fig = Figure(figsize=(9.2, 3.9), facecolor="white")
    axes = fig.subplots(1, 2, sharey=True)
    fig.subplots_adjust(left=0.1, right=0.97, top=0.76, bottom=0.12, wspace=0.12)
    styles = (
        ("fastbdf", "#405fff", "o"),
        ("MNE", "#00796b", "s"),
        ("pyEDFlib", "#6c7790", "D"),
        ("edfio", "#c46018", "^"),
    )
    for ax, fmt in zip(axes, ("edf", "bdf"), strict=True):
        files = report["files"][fmt]
        minutes = [f["seconds"] / 60 for f in files]
        for name, color, marker in styles:
            times = [median(f["preview_ns"][name]) / 1e6 for f in files]
            ax.loglog(
                minutes,
                times,
                marker=marker,
                color=color,
                label=name,
                linewidth=2.6 if name == "fastbdf" else 1.6,
                markersize=5,
            )
        ax.set_title(fmt.upper(), loc="left", weight="bold")
        ax.set_xticks(
            minutes, [f"{m:g} min" if m < 60 else f"{m / 60:g} h" for m in minutes]
        )
        ax.set_yticks(
            [1, 10, 100, 1000, 10000], ["1 ms", "10 ms", "100 ms", "1 s", "10 s"]
        )
        ax.minorticks_off()
        ax.tick_params(length=0, pad=6)
        ax.margins(x=0.09, y=0.13)
        ax.grid(color="#e5eaf1")
        ax.spines[:].set_visible(False)
    fig.legend(
        *axes[0].get_legend_handles_labels(), loc="upper center", frameon=False, ncols=4
    )
    return fig


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("results", type=Path)
    parser.add_argument("assets", type=Path)
    parser.add_argument(
        "--overview-only",
        action="store_true",
        help="Keep just the README overview PNGs from the cross-library comparison",
    )
    parser.add_argument(
        "--public-only",
        action="store_true",
        help="Package verified benchmark-public runs",
    )
    args = parser.parse_args()
    if args.public_only:
        runs = public_runs(args.results)
        (args.assets / "public.json").write_text(
            json.dumps(runs, indent=2) + "\n", encoding="utf8"
        )
        interactive([], args.assets / "benchmark.html", runs)
        raise SystemExit(0)
    reports, runs = read_results(args.results)
    windows = args.results / "windows"
    interactive(
        reports,
        args.assets / "benchmark.html",
        runs,
        windows=windows if windows.is_dir() else None,
    )
    for theme in ("light", "dark"):
        if runs:
            sleep_overview(runs[0], theme == "dark").savefig(
                args.assets / f"benchmark-sleep-edf-{theme}.png", dpi=200
            )
        for stem, operation, fmt, language in charts():
            if args.overview_only and stem != "bdf-read":
                continue
            curves(reports, theme == "dark", operation, fmt, language).savefig(
                args.assets / f"benchmark-{stem}-{theme}.png", dpi=160
            )
    scaling = args.results / "scaling.json"
    if scaling.exists():
        preview(json.loads(scaling.read_bytes())).savefig(
            args.assets / "benchmark-preview.png", dpi=160
        )
