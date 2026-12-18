#!/usr/bin/env python3
"""Combine seed-1 performance and NIC-level OOD into one 2x6 figure."""

import argparse
from pathlib import Path

import matplotlib.pyplot as plt
import matplotlib.ticker as mticker
import numpy as np

import draw_nsdi27_eval_summary as summary


NIC_OOD_TOPS = {
    "h320_incast_os1_s1": 100.0,
    "h320_permutation_os1_s1": 100.0,
    "h320_alltoall_os1_s1": 300.0,
    "h320_incast_os4_prune_s1": 100.0,
    "h320_permutation_os4_prune_s1": 100.0,
    "h320_alltoall_os4_prune_s1": 300.0,
}

# The regular summaries group OS1 and OS4 into rows.  The combined figure
# instead keeps the two topologies of each workload adjacent.
COMBINED_SCENARIO_ORDER = [0, 3, 1, 4, 2, 5]


def format_panel(ax):
    ax.grid(axis="y", which="major", color="#dddddd", linewidth=0.45, zorder=0)
    ax.set_axisbelow(True)
    ax.set_xticks(np.arange(len(summary.ALGOS)))
    ax.set_xticklabels([])
    ax.tick_params(axis="x", length=0)
    for spine in ("top", "right"):
        ax.spines[spine].set_visible(False)


def set_ood_ticks(ax, axis_top):
    if axis_top == 60.0:
        ax.set_yticks([0, 15, 30, 45, 60])
    elif axis_top == 100.0:
        ax.set_yticks([0, 25, 50, 75, 100])
    elif axis_top == 300.0:
        ax.set_yticks([0, 75, 150, 225, 300])
    else:
        ax.yaxis.set_major_locator(mticker.MaxNLocator(nbins=4, min_n_ticks=3))


def draw_performance_panel(ax, scenario, by_key, value_field, reference_y=None):
    x = np.arange(len(summary.ALGOS))
    width = 0.74
    values = [
        by_key[(scenario, algo)][value_field]
        for algo, _label in summary.ALGOS
    ]

    for index, value in enumerate(values):
        ax.bar(
            x[index],
            value,
            width,
            color=summary.COLORS[index],
            alpha=0.95,
            edgecolor="black",
            linewidth=0.35,
            hatch=summary.HATCHES[index],
            zorder=3,
        )

    if reference_y is not None:
        ax.axhline(
            reference_y,
            color="#666666",
            linewidth=0.6,
            linestyle="--",
            zorder=2,
        )
    ax.set_ylim(0, max(values) * 1.12)
    ax.yaxis.set_major_locator(mticker.MaxNLocator(nbins=4, min_n_ticks=3))
    format_panel(ax)


def draw_nic_ood_panel(ax, scenario, by_key):
    x = np.arange(len(summary.ALGOS))
    width = 0.74
    axis_top = NIC_OOD_TOPS[scenario]
    p99 = [by_key[(scenario, algo)]["p99"] for algo, _label in summary.ALGOS]
    maximum = [by_key[(scenario, algo)]["max"] for algo, _label in summary.ALGOS]

    # Draw max first as the light background bar, then p99 as the dark bar.
    for index, value in enumerate(maximum):
        ax.bar(
            x[index],
            min(value, axis_top),
            width,
            color=summary.COLORS[index],
            alpha=0.45,
            edgecolor="black",
            linewidth=0.35,
            hatch=summary.HATCHES[index],
            zorder=3,
        )
        if value > axis_top:
            ax.text(
                x[index],
                axis_top * 1.015,
                f"{int(value)}",
                ha="center",
                va="bottom",
                fontsize=6.5,
                color="#222222",
                clip_on=False,
                zorder=7,
            )

    for index, value in enumerate(p99):
        ax.bar(
            x[index],
            min(value, axis_top),
            width,
            color=summary.COLORS[index],
            alpha=0.95,
            edgecolor="black",
            linewidth=0.35,
            hatch=summary.HATCHES[index],
            zorder=4,
        )
        if value > axis_top:
            ax.scatter(
                x[index],
                axis_top * 0.975,
                marker="v",
                s=9,
                facecolors=summary.COLORS[index],
                edgecolors="black",
                linewidths=0.35,
                clip_on=True,
                zorder=6,
            )

    ax.set_ylim(0, axis_top)
    set_ood_ticks(ax, axis_top)
    format_panel(ax)


def statistic_handles():
    return [
        plt.Rectangle(
            (0, 0), 1, 1, facecolor="#777777", alpha=0.95, edgecolor="black"
        ),
        plt.Rectangle(
            (0, 0), 1, 1, facecolor="#777777", alpha=0.45, edgecolor="black"
        ),
    ]


def combined_title(title):
    return title.replace("\n", " ")


def draw(input_dir, output_base, performance_metric="speedup"):
    performance = summary.collect_performance(input_dir)
    if performance_metric == "speedup":
        performance_rows = summary.collect_speedup(performance)
        value_field = "speedup"
        performance_ylabel = "Speedup"
        reference_y = 1.0
    else:
        performance_rows = performance
        value_field = "jct_ms"
        performance_ylabel = "JCT (ms)"
        reference_y = None
    nic_ood = summary.collect_reorder(input_dir, "# degree_hist")
    performance_by_key = {
        (row["scenario"], row["algo"]): row for row in performance_rows
    }
    ood_by_key = {(row["scenario"], row["algo"]): row for row in nic_ood}

    summary.set_plot_style()
    plt.rcParams.update(
        {
            "font.size": 9.0,
            "axes.labelsize": 11.0,
            "axes.titlesize": 11.0,
            "legend.fontsize": 11.5,
            "ytick.labelsize": 9.0,
        }
    )
    fig, axes = plt.subplots(2, len(summary.SCENARIOS), figsize=(14.2, 3.8))

    ordered_scenarios = [summary.SCENARIOS[index] for index in COMBINED_SCENARIO_ORDER]
    for column, (scenario, title, _metric) in enumerate(ordered_scenarios):
        draw_performance_panel(
            axes[0, column],
            scenario,
            performance_by_key,
            value_field,
            reference_y,
        )
        axes[0, column].set_title(combined_title(title), pad=4)
        draw_nic_ood_panel(axes[1, column], scenario, ood_by_key)

    axes[0, 0].set_ylabel(performance_ylabel)
    axes[1, 0].set_ylabel("NIC-level OOD")

    handles = summary.algorithm_handles() + statistic_handles()
    labels = [label for _algo, label in summary.ALGOS] + ["p99", "max"]
    fig.legend(
        handles,
        labels,
        loc="upper center",
        ncol=8,
        frameon=False,
        bbox_to_anchor=(0.5, 0.995),
        columnspacing=0.75,
        handlelength=1.1,
    )
    fig.subplots_adjust(
        left=0.055,
        right=0.995,
        bottom=0.10,
        top=0.80,
        wspace=0.42,
        hspace=0.32,
    )
    summary.save_figure(fig, output_base)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--input-dir",
        type=Path,
        default=Path("simulation/mix/mpeval_nsdi27"),
        help="seed-1 mpeval result root",
    )
    parser.add_argument(
        "--output-base",
        type=Path,
        default=None,
        help="output path without an extension",
    )
    parser.add_argument(
        "--performance-metric",
        choices=("speedup", "jct"),
        default="speedup",
    )
    args = parser.parse_args()
    output_base = args.output_base
    if output_base is None:
        output_base = Path(
            "simulation/mix/mpeval_nsdi27/figures/"
            f"nsdi27_{args.performance_metric}_nic_ood_combined"
        )
    draw(args.input_dir, output_base, args.performance_metric)
    print(output_base.with_suffix(".pdf"))
    print(output_base.with_suffix(".png"))


if __name__ == "__main__":
    main()
