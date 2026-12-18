#!/usr/bin/env python3
"""Draw NIC-level OOD for the Permutation OS1 ARCC ablation."""

import os
import argparse
from pathlib import Path

os.environ.setdefault("MPLCONFIGDIR", "/tmp/matplotlib")

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

import draw_nsdi27_eval_summary as summary
import draw_nsdi27_permutation_ablation as source


OUTPUT_BASE = (
    source.REPO_ROOT
    / "simulation/mix/mpeval_nsdi27/figures"
    / "nsdi27_permutation_os1_ablation_nic_ood"
)

LABELS = {
    "swift_rps": "Per-path Swift+\nRPS",
    "arcc_random": "ARCC+RPS\nw/o Probing",
    "fpcc_deficit": "ARCC+deficit\nPS w/o Probing",
    "marshal": "Marshal",
}


def style_axis(ax):
    ax.grid(axis="y", color="#dddddd", linewidth=0.45, zorder=0)
    ax.set_axisbelow(True)
    ax.tick_params(axis="x", length=0)
    for spine in ("top", "right"):
        ax.spines[spine].set_visible(False)


def draw(rows, output_base=OUTPUT_BASE, paper_row=False):
    summary.set_plot_style()
    plt.rcParams.update(
        {
            "font.size": 9.0,
            "axes.labelsize": 10.5,
            "legend.fontsize": 9.0,
            "xtick.labelsize": 8.0,
            "ytick.labelsize": 9.0,
        }
    )

    fig, ax = plt.subplots(figsize=(3.8, 2.95 if paper_row else 2.55))
    x = np.arange(len(rows))
    width = 0.64
    for index, row in enumerate(rows):
        for value_key, alpha, zorder in (
            ("nic_ood_max", 0.30, 3),
            ("nic_ood_p99", 0.62, 4),
            ("nic_ood_avg", 0.95, 5),
        ):
            ax.bar(
                x[index], row[value_key], width,
                color=row["color"], alpha=alpha,
                edgecolor="black", linewidth=0.35,
                hatch=row["hatch"], zorder=zorder,
            )

    ax.set_ylim(0, 120)
    ax.set_yticks([0, 30, 60, 90, 120])
    ax.set_ylabel("NIC-level OOD")
    ax.set_xticks(x)
    ax.set_xticklabels([LABELS[row["algorithm"]] for row in rows])
    style_axis(ax)

    handles = source.statistic_handles()
    fig.legend(
        handles, ["avg", "p99", "max"],
        loc="upper center", bbox_to_anchor=(0.5, 0.995),
        ncol=3, frameon=False, columnspacing=0.9,
        handlelength=1.0, handletextpad=0.35,
    )
    fig.subplots_adjust(left=0.16, right=0.99,
                        bottom=0.18 if paper_row else 0.23,
                        top=0.88 if paper_row else 0.85)
    summary.save_figure(fig, output_base)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output-base", type=Path, default=OUTPUT_BASE)
    parser.add_argument("--paper-row", action="store_true",
                        help="use a taller panel for the four-figure paper row")
    args = parser.parse_args()
    result_dir = source.EXPERIMENT / "result"
    histogram = summary.read_reorder_hist(
        result_dir / f"ooostat_{source.SCENARIO}_swift_rps.txt",
        "# degree_hist",
    )
    swift_row = {
        "algorithm": "swift_rps",
        "color": "#9D755D",
        "hatch": "///",
        "nic_ood_avg": (
            sum(value * count for value, count in histogram.items())
            / sum(histogram.values())
        ),
        "nic_ood_p99": summary.hist_percentile(histogram, 0.99),
        "nic_ood_max": float(
            max(value for value, count in histogram.items() if count)
        ),
    }
    source_rows = {
        row["algorithm"]: row
        for row in source.collect()
        if row["algorithm"] in LABELS
    }
    rows = [swift_row] + [
        source_rows[key]
        for key in (
            "arcc_random",
            "fpcc_deficit",
            "marshal",
        )
    ]
    draw(rows, args.output_base, args.paper_row)
    print(args.output_base.with_suffix(".pdf"))
    print(args.output_base.with_suffix(".png"))


if __name__ == "__main__":
    main()
