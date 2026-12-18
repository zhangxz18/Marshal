#!/usr/bin/env python3
"""Draw topology-scalability speedup bars with p99 NIC-level OOD lines."""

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
import numpy as np
from matplotlib.lines import Line2D
from matplotlib.patches import Patch

import draw_nsdi27_eval_summary as summary
import draw_nsdi27_scalability as scalability


REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_INPUT = REPO_ROOT / "simulation/mix/mpeval_nsdi27_scalability"
DEFAULT_OUTPUT = (
    DEFAULT_INPUT
    / "figures/nsdi27_topology_scalability_speedup_p99_ood"
)
ALGORITHMS = [
    ("marshal", "Marshal", summary.COLORS[0], "++", "o"),
    ("falcon", "Falcon", summary.COLORS[3], "///", "D"),
]
K_VALUES = (10, 12, 14, 16)


def collect(input_dir: Path) -> list[dict[str, float | int | str]]:
    rows: list[dict[str, float | int | str]] = []
    for (servers, scenario), k in zip(scalability.NODE_SCENARIOS, K_VALUES):
        result_dir = input_dir / scenario / "result"
        ecmp_jct_ms = scalability.read_complete_jct_ms(
            result_dir / f"jct_{scenario}_ecmp.txt"
        )
        for algorithm, label, _color, _hatch, _marker in ALGORITHMS:
            jct_ms = scalability.read_complete_jct_ms(
                result_dir / f"jct_{scenario}_{algorithm}.txt"
            )
            histogram = summary.read_reorder_hist(
                result_dir / f"ooostat_{scenario}_{algorithm}.txt",
                "# degree_hist",
            )
            rows.append(
                {
                    "servers": servers,
                    "k": k,
                    "scenario": scenario,
                    "algorithm": algorithm,
                    "label": label,
                    "jct_ms": jct_ms,
                    "ecmp_jct_ms": ecmp_jct_ms,
                    "speedup": ecmp_jct_ms / jct_ms,
                    "nic_ood_p99": summary.hist_percentile(histogram, 0.99),
                }
            )
    return rows


def write_csv(rows: list[dict[str, float | int | str]], path: Path) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=rows[0].keys())
        writer.writeheader()
        writer.writerows(rows)


def draw(rows: list[dict[str, float | int | str]], output_base: Path) -> None:
    summary.set_plot_style()
    plt.rcParams.update(
        {
            "font.size": 11.5,
            "axes.labelsize": 13.0,
            "legend.fontsize": 12.0,
            "xtick.labelsize": 11.5,
            "ytick.labelsize": 11.5,
            "pdf.fonttype": 42,
            "ps.fonttype": 42,
        }
    )

    fig, speed_ax = plt.subplots(figsize=(5.27, 4.17))
    ood_ax = speed_ax.twinx()
    x = np.arange(len(scalability.NODE_SCENARIOS), dtype=float)
    bar_width = 0.34

    for index, (algorithm, label, color, hatch, marker) in enumerate(ALGORITHMS):
        points = [row for row in rows if row["algorithm"] == algorithm]
        points.sort(key=lambda row: int(row["servers"]))
        offsets = x + (index - 0.5) * bar_width
        speed_ax.bar(
            offsets,
            [float(row["speedup"]) for row in points],
            width=bar_width,
            color=color,
            edgecolor="#333333",
            linewidth=0.7,
            hatch=hatch,
            zorder=2,
        )
        ood_ax.plot(
            x,
            [float(row["nic_ood_p99"]) for row in points],
            color=color,
            marker=marker,
            markersize=6.8,
            markerfacecolor="white",
            markeredgecolor=color,
            markeredgewidth=1.5,
            linewidth=2.0,
            zorder=5,
        )

    speed_ax.set_ylabel("Speedup")
    ood_ax.set_ylabel("p99 NIC-level OOD")
    speed_ax.set_xlabel("Number of servers")
    speed_ax.set_xticks(
        x,
        [
            f"{servers}\n($k$={k})"
            for (servers, _scenario), k in zip(
                scalability.NODE_SCENARIOS, K_VALUES
            )
        ],
    )
    speed_ax.set_ylim(0.0, 4.25)
    speed_ax.set_yticks((0, 1, 2, 3, 4))
    speed_ax.axhline(
        1.0,
        color="#777777",
        linestyle="--",
        linewidth=0.8,
        zorder=1,
    )
    ood_ax.set_ylim(-6.0, 126.0)
    ood_ax.set_yticks((0, 30, 60, 90, 120))
    ood_ax.yaxis.set_major_locator(mticker.MaxNLocator(nbins=5, integer=True))

    speed_ax.grid(axis="y", color="#d9d9d9", linewidth=0.65, zorder=0)
    speed_ax.set_axisbelow(True)
    speed_ax.spines["top"].set_visible(False)
    ood_ax.spines["top"].set_visible(False)
    ood_ax.patch.set_visible(False)

    marshal = ALGORITHMS[0]
    falcon = ALGORITHMS[1]
    # Use complete scheme/metric labels so each visual encoding is explicit.
    # Matplotlib fills this two-column legend column-first, hence this order
    # places both speedup entries on row one and both OOD entries on row two.
    legend_handles = [
        Patch(
            facecolor=marshal[2],
            edgecolor="#333333",
            hatch=marshal[3],
            label="Marshal speedup",
        ),
        Line2D(
            [],
            [],
            color=marshal[2],
            marker=marshal[4],
            markerfacecolor="white",
            markeredgecolor=marshal[2],
            markeredgewidth=1.4,
            linewidth=2.0,
            label="Marshal OOD",
        ),
        Patch(
            facecolor=falcon[2],
            edgecolor="#333333",
            hatch=falcon[3],
            label="Falcon speedup",
        ),
        Line2D(
            [],
            [],
            color=falcon[2],
            marker=falcon[4],
            markerfacecolor="white",
            markeredgecolor=falcon[2],
            markeredgewidth=1.4,
            linewidth=2.0,
            label="Falcon OOD",
        ),
    ]
    fig.legend(
        handles=legend_handles,
        loc="upper center",
        bbox_to_anchor=(0.5, 0.985),
        ncol=2,
        frameon=False,
        columnspacing=1.6,
        handlelength=1.7,
        handletextpad=0.55,
        labelspacing=0.55,
    )
    fig.subplots_adjust(left=0.16, right=0.84, bottom=0.22, top=0.77)
    summary.save_figure(fig, output_base)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input-dir", type=Path, default=DEFAULT_INPUT)
    parser.add_argument("--output-base", type=Path, default=DEFAULT_OUTPUT)
    args = parser.parse_args()
    rows = collect(args.input_dir)
    write_csv(rows, args.output_base.with_suffix(".csv"))
    draw(rows, args.output_base)
    print(f"Wrote {args.output_base.with_suffix('.pdf')}")
    print(f"Wrote {args.output_base.with_suffix('.png')}")
    print(f"Wrote {args.output_base.with_suffix('.csv')}")


if __name__ == "__main__":
    main()
