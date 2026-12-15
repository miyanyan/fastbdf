"""Render the interactive report and README figures from measured observations."""

import argparse
import json
from pathlib import Path
from statistics import median

import numpy as np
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


def observations(report, fmt, key, name):
    file = report["files"][fmt]
    group = file["workloads"] if key in file["workloads"] else file["options"]
    values = group[key]["observations_ns"][name]
    if len(values) != report["repeats"] or min(values) <= 0:
        raise ValueError(f"Invalid samples for {fmt}/{key}/{name}")
    return [ns / 1e6 for ns in values]


def ms(report, fmt, key, name):
    return median(observations(report, fmt, key, name))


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
    variants = READ if read else WRITE
    series = []
    ranges = {}

    def timing_series(label, variant, engine, style):
        samples = [observations(r, fmt, variant, engine) for r in reports]
        ranges[label] = np.percentile(samples, [25, 75], axis=1)
        series.append((label, list(map(median, samples)), style))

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
            if variant == "full_mapped":
                label = "mapped" if language == "C++" else "mapped=True"
            style = (i, ("o", "D", "s", "^")[i], ("-", "--", "-", "--")[i])
            timing_series(label, variant, "fastbdf " + language, style)
    else:
        title = f"{fmt.upper()}  ·  {title}"
        for name in reports[-1]["engines"]:
            timing_series(name, key, name, ENGINES[name])

    fig = Figure(figsize=(10.5, 4.55), facecolor=bg)
    ax = fig.add_axes((0.065, 0.155, 0.566, 0.645), facecolor=bg)
    ax.spines[:].set_visible(False)
    ax.grid(axis="y", color=grid, lw=1)
    ax.tick_params(length=0, pad=8, colors=muted, labelsize=11)
    ax.set_axisbelow(True)
    limit = max(max(values) for _, values, _ in series)
    if ranges:
        limit = max(max(hi) for _, hi in ranges.values())
    if language:
        # Keep the axes comparable between the C++ and Python option charts.
        limit = max(
            np.percentile(observations(r, fmt, variant, engine), 75)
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
        "Higher is faster" if speed else "Median time (ms)   ·   Whiskers show P25–P75"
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
        if label in ranges:
            lo, hi = ranges[label]
            ax.errorbar(
                durations,
                values,
                yerr=[values - lo, hi - values],
                fmt="none",
                ecolor=color,
                capsize=3,
                elinewidth=1.3,
                zorder=12,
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
    data["seconds"] = [r["seconds"] for r in reports]
    for fmt in ("edf", "bdf"):
        file = latest["files"][fmt]
        cases = file["workloads"] | file["options"]
        data[fmt] = {
            key: {
                name: [observations(r, fmt, key, name) for r in reports]
                for name in cases[key]["observations_ns"]
            }
            for _, key in READ + WRITE
        }
    return data


def public_run(results):
    """Select only the two pinned public files, never arbitrary --file inputs."""
    manifest = Path(__file__).resolve().parents[1] / "assets/datasets.toml"
    sources = tomllib.loads(manifest.read_text(encoding="utf8"))
    run = json.loads((results / "python-reads.json").read_bytes())
    files = {f["sha256"]: f for f in run.pop("files")}
    run["files"] = {
        key: files[sources[key][0]["sha256"]] for key in ("sleep-edf", "biosemi")
    }
    return run


def public_data(run):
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
            "file": item["file"],
            "channels": item["channels"],
            "seconds": item["duration_s"],
            "rates": rates,
            "platform": run["platform"],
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
    path = directory / "public.json"
    recordings = json.loads(path.read_bytes()) if path.exists() else None
    return reports, recordings


def platform_data(reports, recordings):
    # Keep platform-specific versions, reader sets and raw observations together.
    runs = [*reports, recordings] if recordings else reports
    if not runs or not all(run.get("preallocated") for run in runs):
        raise ValueError("Rerun all suites with preallocated buffers")
    platform = runs[0]["platform"]
    if any(r["platform"] != platform for r in runs):
        raise ValueError("Cannot mix platforms within a benchmark run")
    data = synthetic_data(reports) if reports else {}
    if recordings:
        data["public"] = public_data(recordings)
    return platform.split("-")[0].lower(), data


def interactive(reports, target, recordings=None, *, windows=None):
    """Render one local run or a matched pair of Linux and Windows runs."""
    system, first = platform_data(reports, recordings)
    data = {system: first}
    public = None
    if windows is not None:
        other, public = read_results(windows)
        name, second = platform_data(other, public)
        if system != "linux" or name != "windows":
            raise ValueError("Expected Linux and Windows results")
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
                if recordings[key] != public[key]:
                    raise ValueError(f"Different public {key} across platforms")
            for key, item in recordings["files"].items():
                if item["sha256"] != public["files"][key]["sha256"]:
                    raise ValueError(f"Different recordings for {key}")
        data[name] = second
    # The checked-in report doubles as the template for local runs.
    template = Path(__file__).resolve().parents[1] / "docs/assets/benchmark.html"
    head, marker, rest = template.read_text(encoding="utf8").partition(
        '<script id="data" type="application/json">'
    )
    _, end, tail = rest.partition("</script>")
    if not marker or not end:
        raise ValueError("Missing embedded benchmark data block")
    payload = json.dumps(data, separators=(",", ":")).replace("<", r"\u003c")
    target.write_text(head + marker + payload + end + tail, encoding="utf8")
    return public


def highlight(runs):
    """Select the largest default full-read lead over the fastest peer."""
    candidates = []
    for run in runs:
        for dataset, item in run["files"].items():
            times = item["summary_ms"]["full"]
            fast = min(("fastbdf C++", "fastbdf"), key=times.get)
            peer = min((n for n in times if not n.startswith("fastbdf")), key=times.get)
            candidates.append((times[peer] / times[fast], dataset, run, fast, peer))
    return max(candidates, key=lambda x: x[0])


def platform_label(run):
    if "WSL2" in run["platform"]:
        return "Linux (WSL2)"
    if run["platform"].startswith("Windows-11-"):
        return "Windows 11"
    return run["platform"].split("-")[0]


def overview_palette(dark):
    return (
        ("#0d1117", "#f0f6fc", "#b1bed0", "#2e394b", "#8eabff", "#44dbc1", "#71849f")
        if dark
        else (
            "#ffffff",
            "#13223e",
            "#4f627f",
            "#dce4ef",
            "#3452ef",
            "#008373",
            "#9eacc1",
        )
    )


def overview_figure(height, bg, ink):
    fig = Figure(figsize=(8.6, height / 100), facecolor=bg)
    ax = fig.add_axes((0, 0, 1, 1), xlim=(0, 860), ylim=(height, 0))
    ax.set_axis_off()

    def label(x, y, text, size, color=ink, bold=False, align="left"):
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

    return fig, ax, label


def time_bar(ax, left, y, elapsed, bounds, scale, color, ink):
    ax.barh(y, elapsed * scale, height=16, left=left, color=color)
    lo, hi = bounds * scale + left
    ax.hlines(y, lo, hi, color=ink, lw=1.3)
    ax.vlines([lo, hi], y - 5, y + 5, color=ink, lw=1.2)


def overview(selected, dark):
    speed, dataset, run, fast, peer = selected
    file = run["files"][dataset]
    samples = file["observations_ms"]["full"]
    # Show one default configuration per interface. Mapped variants are in the explorer.
    readers = (n for n in samples if n not in {"fastbdf-mapped", "fastbdf C++ mapped"})
    names = sorted(readers, key=lambda n: median(samples[n]))
    times = {n: median(samples[n]) for n in names}
    bounds = {n: np.percentile(samples[n], [25, 75]) for n in names}
    system = platform_label(run)
    title = {"sleep-edf": "Sleep-EDF", "biosemi": "BioSemi BDF"}[dataset]
    minutes, seconds = divmod(int(file["duration_s"]), 60)
    hours, minutes = divmod(minutes, 60)
    length = f"{hours} h {minutes:02} min" if hours else f"{minutes} min {seconds:02} s"
    bg, ink, muted, line, cpp, python, neutral = overview_palette(dark)
    colors = {"fastbdf C++": cpp, "fastbdf": python}
    labels = {"fastbdf C++": "fastbdf C++", "fastbdf": "fastbdf Python"}
    height = 187 + 39 * len(names)
    fig, ax, label = overview_figure(height, bg, ink)
    label(12, 44, f"{speed:.2f}×", 33, colors[fast], True)
    label(212, 32, f"{labels[fast]} vs {peer}", 14, ink, True)
    label(212, 60, f"{peer} was the fastest third-party reader", 10.5, muted)
    label(844, 32, f"{title}   /   FULL READ", 12, ink, True, "right")
    label(
        844,
        60,
        f"{length}   ·   {file['channels']} channels   ·   {file['bytes'] / 1e6:.1f} MB",
        10.5,
        muted,
        align="right",
    )
    ax.axhline(88, color=line, lw=1)
    label(16, 111, "Reader", 10.5, muted, True)
    label(185, 111, "Elapsed time  ·  lower is better", 10.5, muted)
    label(629, 111, "Median", 10.5, muted, True, "right")
    label(844, 111, f"{labels[fast]} speedup", 10.5, muted, True, "right")
    scale = 319 / max(hi for lo, hi in bounds.values())
    for i, name in enumerate(names):
        y = 154 + i * 39
        color = colors.get(name, neutral)
        emphasis = name in colors
        label(16, y, labels.get(name, name), 12, color if emphasis else ink, emphasis)
        time_bar(ax, 185, y, times[name], bounds[name], scale, color, ink)
        label(629, y, f"{times[name]:.2f} ms", 12, ink, emphasis, "right")
        ratio = times[name] / times[fast]
        label(
            844,
            y,
            f"{ratio:.2f}×",
            12,
            muted if name == fast else colors[fast],
            True,
            "right",
        )
    ax.axhline(height - 45, color=line, lw=1)
    label(
        16,
        height - 22,
        f"{system}   ·   Warm cache   ·   {run['repeats']} runs   ·   P25–P75",
        10,
        muted,
    )
    label(
        844,
        height - 22,
        f"Speedup = reader time ÷ {labels[fast]} time",
        10,
        muted,
        align="right",
    )
    return fig


def writer_overview(report, dark):
    """Compare default writes of identical signals in both formats on one scale."""
    names = sorted(report["engines"], key=lambda n: ms(report, "bdf", "write", n))
    values = {
        (fmt, name): observations(report, fmt, "write", name)
        for fmt in ("edf", "bdf")
        for name in names
    }
    scale = 142 / max(np.percentile(v, 75) for v in values.values())
    bg, ink, muted, line, cpp, python, neutral = overview_palette(dark)
    colors = {"fastbdf C++": cpp, "fastbdf Python": python}
    height = 148 + 39 * len(names)
    fig, ax, label = overview_figure(height, bg, ink)
    label(16, 30, "Synthetic signals   /   WRITE + CLOSE", 13, ink, True)
    label(
        844,
        30,
        f"{report['seconds'] / 60:g} min   ·   {report['channels']} channels   ·   {report['rate']} Hz",
        11,
        muted,
        align="right",
    )
    ax.axhline(59, color=line, lw=1)
    label(16, 84, "Writer", 11, muted, True)
    for i, name in enumerate(names):
        label(16, 124 + i * 39, name, 11.5, colors.get(name, ink), name in colors)
    ax.vlines(507, 73, height - 58, color=line, lw=1)
    for fmt, left in (("edf", 170), ("bdf", 523)):
        label(left, 84, fmt.upper(), 11, ink, True)
        label(left + 240, 84, "Median", 10, muted, True, "right")
        label(left + 321, 84, "Speedup", 10, muted, True, "right")
        reference = median(values[fmt, "fastbdf C++"])
        for i, name in enumerate(names):
            y = 124 + i * 39
            samples = values[fmt, name]
            elapsed = median(samples)
            time_bar(
                ax,
                left,
                y,
                elapsed,
                np.percentile(samples, [25, 75]),
                scale,
                colors.get(name, neutral),
                ink,
            )
            label(
                left + 240, y, f"{elapsed:.2f} ms", 10.5, ink, name in colors, "right"
            )
            label(
                left + 321,
                y,
                f"{elapsed / reference:.2f}×",
                11,
                muted if name == "fastbdf C++" else cpp,
                True,
                "right",
            )
    ax.axhline(height - 45, color=line, lw=1)
    label(
        16,
        height - 22,
        f"{platform_label(report)}   ·   Warm cache   ·   {report['repeats']} runs   ·   P25–P75",
        10,
        muted,
    )
    label(
        844,
        height - 22,
        "Speedup = writer time ÷ fastbdf C++ time",
        10,
        muted,
        align="right",
    )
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
    args.assets.mkdir(parents=True, exist_ok=True)
    if args.public_only:
        runs = public_run(args.results)
        (args.assets / "public.json").write_text(
            json.dumps(runs, indent=2) + "\n", encoding="utf8"
        )
        interactive([], args.assets / "benchmark.html", runs)
        raise SystemExit(0)
    linux = args.results / "linux"
    reports, runs = read_results(linux if linux.is_dir() else args.results)
    windows = args.results / "windows"
    other = interactive(
        reports,
        args.assets / "benchmark.html",
        runs,
        windows=windows if windows.is_dir() else None,
    )
    if runs:
        selected = highlight([runs, other] if other else [runs])
        speed, dataset, run, fast, peer = selected
        print(
            f"Full read: {dataset}, {run['platform']}, {fast} vs {peer}, {speed:.2f}x"
        )
    for theme in ("light", "dark"):
        if runs:
            overview(selected, theme == "dark").savefig(
                args.assets / f"benchmark-{theme}.png", dpi=200
            )
        writer_overview(reports[-1], theme == "dark").savefig(
            args.assets / f"benchmark-writers-{theme}.png", dpi=200
        )
        if not args.overview_only:
            for stem, operation, fmt, language in charts():
                curves(reports, theme == "dark", operation, fmt, language).savefig(
                    args.assets / f"benchmark-{stem}-{theme}.png", dpi=160
                )
    scaling = args.results / "scaling.json"
    if scaling.exists():
        preview(json.loads(scaling.read_bytes())).savefig(
            args.assets / "benchmark-preview.png", dpi=160
        )
