#!/usr/bin/env python3
"""Draw ECMP-normalized scalability for fat-tree size and incast fan-in."""

from __future__ import annotations

import argparse
import csv
import os
from pathlib import Path

os.environ.setdefault("MPLCONFIGDIR", "/tmp/matplotlib")

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import matplotlib.ticker as mticker

import draw_nsdi27_eval_summary as summary


REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_INPUT = REPO_ROOT / "simulation/mix/mpeval_nsdi27_scalability"
DEFAULT_OUTPUT = DEFAULT_INPUT / "figures/nsdi27_scalability_speedup"
ALGORITHMS = [
    ("marshal", "Marshal", 0, "o"),
    ("ecmp", "ECMP", 1, "s"),
    ("falcon", "Falcon", 3, "D"),
]
NODE_SCENARIOS = [
    (250, "h250_alltoall_k10_os1_s1"),
    (432, "h432_alltoall_k12_os1_s1"),
    (686, "h686_alltoall_k14_os1_s1"),
    (1024, "h1024_alltoall_k16_os1_s1"),
]
INCAST_SCENARIOS = [
    (32, "h320_incast_32to1_os1_s1"),
    (64, "h320_incast_64to1_os1_s1"),
    (128, "h320_incast_128to1_os1_s1"),
    (256, "h320_incast_256to1_os1_s1"),
]


def read_complete_jct_ms(path: Path) -> float:
    values = []
    with path.open() as stream:
        for line in stream:
            if not line.strip() or line.startswith("#"):
                continue
            fields = line.split()
            if len(fields) < 7:
                continue
            total = int(fields[1])
            completed = int(fields[2])
            if completed != total:
                raise RuntimeError(
                    f"incomplete job in {path}: {completed}/{total} flows"
                )
            values.append(float(fields[6]) / 1e6)
    if len(values) != 1:
        raise RuntimeError(f"expected one completed job in {path}, found {len(values)}")
    return values[0]


def collect(input_dir: Path, selected_suite: str = "all"):
    rows = []
    errors = []
    suites = [
        ("fat-tree size", "servers", NODE_SCENARIOS),
        ("incast fan-in", "senders", INCAST_SCENARIOS),
    ]
    for suite, scale_name, scenarios in suites:
        if selected_suite != "all" and suite != selected_suite:
            continue
        for scale, scenario in scenarios:
            result_dir = input_dir / scenario / "result"
            for algorithm, label, _color_index, _marker in ALGORITHMS:
                path = result_dir / f"jct_{scenario}_{algorithm}.txt"
                try:
                    jct_ms = read_complete_jct_ms(path)
                except (FileNotFoundError, RuntimeError) as error:
                    errors.append(str(error))
                    continue
                rows.append(
                    {
                        "suite": suite,
                        "scale_name": scale_name,
                        "scale": scale,
                        "scenario": scenario,
                        "algorithm": algorithm,
                        "label": label,
                        "jct_ms": jct_ms,
                    }
                )
    if errors:
        details = "\n  - ".join(errors)
        raise RuntimeError(f"scalability results are incomplete:\n  - {details}")
    ecmp_jct = {
        row["scenario"]: row["jct_ms"]
        for row in rows
        if row["algorithm"] == "ecmp"
    }
    for row in rows:
        row["speedup"] = ecmp_jct[row["scenario"]] / row["jct_ms"]
    return rows


def write_csv(rows, path: Path) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=rows[0].keys())
        writer.writeheader()
        writer.writerows(rows)


def draw_panel(ax, rows, suite, xlabel, xticks):
    suite_rows = [row for row in rows if row["suite"] == suite]
    for algorithm, label, color_index, marker in ALGORITHMS:
        # ECMP remains the normalization baseline in the collected data, but
        # its constant 1x curve does not add information to a speedup plot.
        if algorithm == "ecmp":
            continue
        points = sorted(
            (row for row in suite_rows if row["algorithm"] == algorithm),
            key=lambda row: row["scale"],
        )
        ax.plot(
            [row["scale"] for row in points],
            [row["speedup"] for row in points],
            color=summary.COLORS[color_index],
            marker=marker,
            markersize=6.0,
            markeredgecolor="black",
            markeredgewidth=0.4,
            linewidth=1.7,
            label=label,
            zorder=3,
        )
    ax.set_xlabel(xlabel)
    ax.set_ylabel("Speedup")
    ax.axhline(1.0, color="#666666", linestyle="--", linewidth=0.7, zorder=1)
    ax.set_xticks(xticks)
    ax.grid(axis="both", color="#dddddd", linewidth=0.45, zorder=0)
    ax.set_axisbelow(True)
    ax.yaxis.set_major_locator(mticker.MaxNLocator(nbins=5, min_n_ticks=4))
    for spine in ("top", "right"):
        ax.spines[spine].set_visible(False)


def draw(rows, output_base: Path, selected_suite: str = "all") -> None:
    summary.set_plot_style()
    plt.rcParams.update(
        {
            "font.size": 9.0,
            "axes.labelsize": 10.5,
            "legend.fontsize": 10.0,
            "xtick.labelsize": 9.0,
            "ytick.labelsize": 9.0,
        }
    )
    panels = []
    if selected_suite in {"all", "fat-tree size"}:
        panels.append(
            (
                "fat-tree size",
                "Number of servers",
                [scale for scale, _scenario in NODE_SCENARIOS],
            )
        )
    if selected_suite in {"all", "incast fan-in"}:
        panels.append(
            (
                "incast fan-in",
                "Number of incast senders",
                [scale for scale, _scenario in INCAST_SCENARIOS],
            )
        )
    fig, axes = plt.subplots(1, len(panels), figsize=(7.1, 2.45) if len(panels) == 2 else (3.55, 2.45))
    axes = [axes] if len(panels) == 1 else axes
    for ax, (suite, xlabel, xticks) in zip(axes, panels):
        draw_panel(ax, rows, suite, xlabel, xticks)
    handles, labels = axes[0].get_legend_handles_labels()
    fig.legend(
        handles,
        labels,
        loc="upper center",
        ncol=3,
        frameon=False,
        bbox_to_anchor=(0.5, 0.995),
        columnspacing=1.15,
        handlelength=1.55,
    )
    if len(panels) == 2:
        fig.subplots_adjust(left=0.09, right=0.985, bottom=0.21, top=0.79, wspace=0.30)
    else:
        fig.subplots_adjust(left=0.18, right=0.97, bottom=0.21, top=0.79)
    summary.save_figure(fig, output_base)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input-dir", type=Path, default=DEFAULT_INPUT)
    parser.add_argument("--output-base", type=Path, default=DEFAULT_OUTPUT)
    parser.add_argument(
        "--suite",
        choices=("all", "nodes", "incast"),
        default="all",
        help="draw both panels or only one completed scalability suite",
    )
    args = parser.parse_args()
    selected_suite = {
        "all": "all",
        "nodes": "fat-tree size",
        "incast": "incast fan-in",
    }[args.suite]
    rows = collect(args.input_dir, selected_suite)
    draw(rows, args.output_base, selected_suite)
    write_csv(rows, args.output_base.with_suffix(".csv"))


if __name__ == "__main__":
    main()
