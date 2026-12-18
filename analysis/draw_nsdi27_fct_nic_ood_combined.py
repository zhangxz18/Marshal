#!/usr/bin/env python3
"""Combine FCT slowdown and NIC-level OOD for 10 ms workloads."""

import argparse
import csv
from pathlib import Path

import matplotlib.pyplot as plt
import matplotlib.ticker as mticker
from matplotlib.transforms import Bbox
import numpy as np

import draw_nsdi27_eval_summary as eval_summary
import draw_nsdi_fct_summary as fct_summary


OS4_SCENARIOS = [
    ("h320_websearch_os4_prune_load50_s1", "WebSearch 50%", 240.0),
    ("h320_websearch_os4_prune_load80_s1", "WebSearch 80%", 240.0),
    ("h320_cachefollower_os4_prune_load50_s1", "CacheFollower 50%", 240.0),
    ("h320_cachefollower_os4_prune_load80_s1", "CacheFollower 80%", 240.0),
]

ALL_SCENARIOS = [
    ("h320_websearch_os1_load50_s1", "WebSearch 50% OS1", 15.0),
    ("h320_websearch_os4_prune_load50_s1", "WebSearch 50% OS4", 240.0),
    ("h320_websearch_os1_load80_s1", "WebSearch 80% OS1", 20.0),
    ("h320_websearch_os4_prune_load80_s1", "WebSearch 80% OS4", 240.0),
    ("h320_cachefollower_os1_load50_s1", "CacheFollower 50% OS1", 20.0),
    ("h320_cachefollower_os4_prune_load50_s1", "CacheFollower 50% OS4", 240.0),
    ("h320_cachefollower_os1_load80_s1", "CacheFollower 80% OS1", 30.0),
    ("h320_cachefollower_os4_prune_load80_s1", "CacheFollower 80% OS4", 240.0),
]


def expected_flow_count(input_dir, scenario):
    path = input_dir / scenario / "config" / "flow.txt"
    with path.open() as stream:
        return int(stream.readline().strip())


def collect(input_dir, scenarios):
    rows = []
    for scenario, title, _ood_top in scenarios:
        expected = expected_flow_count(input_dir, scenario)
        avg_slowdowns = {}
        flow_counts = {}
        for algo, _label in eval_summary.ALGOS:
            path = input_dir / scenario / "result" / f"fct_{scenario}_{algo}.txt"
            slowdowns = fct_summary.read_slowdowns(path)
            if len(slowdowns) != expected:
                raise RuntimeError(
                    f"incomplete FCT file {path}: expected {expected}, got {len(slowdowns)}"
                )
            avg_slowdowns[algo] = float(np.mean(slowdowns))
            flow_counts[algo] = len(slowdowns)

        for algo, label in eval_summary.ALGOS:
            fct_path = (
                input_dir / scenario / "result" / f"fct_{scenario}_{algo}.txt"
            )
            slowdowns = fct_summary.read_slowdowns(fct_path)
            ooo_path = (
                input_dir / scenario / "result" / f"ooostat_{scenario}_{algo}.txt"
            )
            histogram = eval_summary.read_reorder_hist(ooo_path, "# degree_hist")
            rows.append(
                {
                    "scenario": scenario,
                    "title": title,
                    "algo": algo,
                    "label": label,
                    "flows": flow_counts[algo],
                    "avg_fct_slowdown": avg_slowdowns[algo],
                    "p99_fct_slowdown": fct_summary.percentile(slowdowns, 99),
                    "nic_ood_p99": eval_summary.hist_percentile(histogram, 0.99),
                    "nic_ood_max": float(
                        max(value for value, count in histogram.items() if count)
                    ),
                }
            )
    return rows


def format_panel(ax):
    ax.grid(axis="y", which="major", color="#dddddd", linewidth=0.45, zorder=0)
    ax.set_axisbelow(True)
    ax.set_xticks(np.arange(len(eval_summary.ALGOS)))
    ax.set_xticklabels([])
    ax.tick_params(axis="x", length=0)
    for spine in ("top", "right"):
        ax.spines[spine].set_visible(False)


def draw_fct_panel(ax, scenario, by_key):
    x = np.arange(len(eval_summary.ALGOS))
    p99 = [
        by_key[(scenario, algo)]["p99_fct_slowdown"]
        for algo, _label in eval_summary.ALGOS
    ]
    for index, value in enumerate(p99):
        ax.bar(
            x[index],
            value,
            0.74,
            color=eval_summary.COLORS[index],
            alpha=0.95,
            edgecolor="black",
            linewidth=0.35,
            hatch=eval_summary.HATCHES[index],
            zorder=3,
        )
    ax.set_ylim(0, max(p99) * 1.12)
    ax.yaxis.set_major_locator(mticker.MaxNLocator(nbins=4, min_n_ticks=3))
    format_panel(ax)


def draw_ood_panel(ax, scenario, axis_top, by_key):
    x = np.arange(len(eval_summary.ALGOS))
    p99 = [
        by_key[(scenario, algo)]["nic_ood_p99"]
        for algo, _label in eval_summary.ALGOS
    ]
    maximum = [
        by_key[(scenario, algo)]["nic_ood_max"]
        for algo, _label in eval_summary.ALGOS
    ]

    for index, value in enumerate(maximum):
        ax.bar(
            x[index],
            min(value, axis_top),
            0.74,
            color=eval_summary.COLORS[index],
            alpha=0.45,
            edgecolor="black",
            linewidth=0.35,
            hatch=eval_summary.HATCHES[index],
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
            0.74,
            color=eval_summary.COLORS[index],
            alpha=0.95,
            edgecolor="black",
            linewidth=0.35,
            hatch=eval_summary.HATCHES[index],
            zorder=4,
        )
        if value > axis_top:
            ax.scatter(
                x[index],
                axis_top * 0.975,
                marker="v",
                s=9,
                facecolors=eval_summary.COLORS[index],
                edgecolors="black",
                linewidths=0.35,
                clip_on=True,
                zorder=6,
            )

    ax.set_ylim(0, axis_top)
    ax.yaxis.set_major_locator(mticker.MaxNLocator(nbins=4, min_n_ticks=3))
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


def style_grouped_axis(ax):
    ax.grid(axis="y", which="major", color="#dddddd", linewidth=0.45, zorder=0)
    ax.set_axisbelow(True)
    for spine in ("top", "right"):
        ax.spines[spine].set_visible(False)


def draw_compact_os4(rows, output_base):
    by_key = {(row["scenario"], row["algo"]): row for row in rows}
    eval_summary.set_plot_style()
    plt.rcParams.update(
        {
            "font.size": 8.0,
            "axes.labelsize": 9.0,
            "legend.fontsize": 7.3,
            "xtick.labelsize": 7.0,
            "ytick.labelsize": 7.6,
        }
    )

    fig, axes = plt.subplots(2, 1, figsize=(3.5, 3.46839), sharex=True)
    centers = np.arange(len(OS4_SCENARIOS), dtype=float)
    bar_width = 0.105
    offsets = (
        np.arange(len(eval_summary.ALGOS)) - (len(eval_summary.ALGOS) - 1) / 2
    ) * bar_width

    for scenario_index, (scenario, _title, _ood_top) in enumerate(OS4_SCENARIOS):
        for algo_index, (algo, _label) in enumerate(eval_summary.ALGOS):
            value = by_key[(scenario, algo)]["p99_fct_slowdown"]
            axes[0].bar(
                centers[scenario_index] + offsets[algo_index],
                value,
                bar_width,
                color=eval_summary.COLORS[algo_index],
                alpha=0.95,
                edgecolor="black",
                linewidth=0.3,
                hatch=eval_summary.HATCHES[algo_index],
                zorder=3,
            )
            if value > 80.0:
                axes[0].text(
                    centers[scenario_index] + offsets[algo_index],
                    1.01,
                    f"{value:.0f}",
                    transform=axes[0].get_xaxis_transform(),
                    ha="center",
                    va="bottom",
                    fontsize=6.5,
                    color="#222222",
                    clip_on=False,
                    zorder=7,
                )

    ood_top = 240.0
    for scenario_index, (scenario, _title, _axis_top) in enumerate(OS4_SCENARIOS):
        overflow = []
        for algo_index, (algo, _label) in enumerate(eval_summary.ALGOS):
            x = centers[scenario_index] + offsets[algo_index]
            p99 = by_key[(scenario, algo)]["nic_ood_p99"]
            maximum = by_key[(scenario, algo)]["nic_ood_max"]
            axes[1].bar(
                x,
                min(maximum, ood_top),
                bar_width,
                color=eval_summary.COLORS[algo_index],
                alpha=0.45,
                edgecolor="black",
                linewidth=0.3,
                hatch=eval_summary.HATCHES[algo_index],
                zorder=3,
            )
            axes[1].bar(
                x,
                min(p99, ood_top),
                bar_width,
                color=eval_summary.COLORS[algo_index],
                alpha=0.95,
                edgecolor="black",
                linewidth=0.3,
                hatch=eval_summary.HATCHES[algo_index],
                zorder=4,
            )
            if maximum > ood_top:
                overflow.append((x, maximum))
            if p99 > ood_top:
                axes[1].scatter(
                    x,
                    ood_top * 0.975,
                    marker="v",
                    s=8,
                    facecolors=eval_summary.COLORS[algo_index],
                    edgecolors="black",
                    linewidths=0.3,
                    clip_on=True,
                    zorder=6,
                )

        if len(overflow) == 3:
            label_offsets = [-0.20, 0.07, 0.40]
        elif len(overflow) == 2:
            label_offsets = [-0.13, 0.13]
        else:
            label_offsets = [0.0] * len(overflow)
        for (bar_x, maximum), label_offset in zip(overflow, label_offsets):
            axes[1].annotate(
                f"{int(maximum)}",
                xy=(bar_x, 0.995),
                xycoords=axes[1].get_xaxis_transform(),
                xytext=(centers[scenario_index] + label_offset, 1.10),
                textcoords=axes[1].get_xaxis_transform(),
                ha="center",
                va="bottom",
                fontsize=6.5,
                color="#222222",
                clip_on=False,
                arrowprops={
                    "arrowstyle": "-|>",
                    "color": "#444444",
                    "linewidth": 0.55,
                    "mutation_scale": 4.5,
                    "shrinkA": 1.0,
                    "shrinkB": 1.0,
                },
                zorder=7,
            )

    axes[0].set_ylim(0, 80)
    axes[0].set_yticks([0, 20, 40, 60, 80])
    axes[1].set_ylim(0, ood_top)
    axes[1].set_yticks([0, 60, 120, 180, 240])
    axes[0].set_ylabel("p99 FCT slowdown")
    axes[1].set_ylabel("NIC-level OOD")
    axes[1].set_xticks(centers)
    axes[1].set_xticklabels(
        [
            "WebSearch\n50% load",
            "WebSearch\n80% load",
            "CacheFollower\n50% load",
            "CacheFollower\n80% load",
        ]
    )
    axes[0].tick_params(axis="x", length=0)
    axes[1].tick_params(axis="x", length=0, pad=2)
    axes[0].set_xlim(-0.5, len(OS4_SCENARIOS) - 0.5)
    for ax in axes:
        style_grouped_axis(ax)

    handles = eval_summary.algorithm_handles() + statistic_handles()
    labels = [label for _algo, label in eval_summary.ALGOS] + ["p99 OOD", "max OOD"]
    fig.legend(
        handles,
        labels,
        loc="upper center",
        ncol=4,
        frameon=False,
        bbox_to_anchor=(0.5, 1.0),
        columnspacing=0.48,
        handlelength=0.9,
        handletextpad=0.28,
    )
    fig.subplots_adjust(
        left=0.16,
        right=0.995,
        bottom=0.13,
        top=0.86,
        hspace=0.38,
    )
    # Keep the original crop while enlarging and distributing the legend.
    fig.canvas.draw()
    bounds = fig.get_tightbbox(fig.canvas.get_renderer()).padded(0.02)
    bounds = Bbox.from_bounds(bounds.x0, bounds.y0,
                              248.4535675048828 / 72, 233.0836944580078 / 72)
    fig.legends[0].remove()
    fig.legend(
        handles, labels, loc="upper left", ncol=4, frameon=False,
        fontsize=8.5, mode="expand",
        bbox_to_anchor=((bounds.x0 + 0.06) / fig.get_figwidth(), 1.0,
                        (bounds.width - 0.12) / fig.get_figwidth(), 0),
        handlelength=0.9, handletextpad=0.28, columnspacing=0.48,
    )
    output_base.parent.mkdir(parents=True, exist_ok=True)
    fig.savefig(output_base.with_suffix(".pdf"), bbox_inches=bounds, pad_inches=0)
    fig.savefig(output_base.with_suffix(".png"), dpi=300, bbox_inches=bounds, pad_inches=0)
    plt.close(fig)


def draw_compact_os4_horizontal(rows, output_base):
    by_key = {(row["scenario"], row["algo"]): row for row in rows}
    eval_summary.set_plot_style()
    plt.rcParams.update(
        {
            "font.size": 7.0,
            "axes.labelsize": 7.5,
            "legend.fontsize": 6.5,
            "xtick.labelsize": 6.5,
            "ytick.labelsize": 6.5,
        }
    )

    fig, axes = plt.subplots(1, 2, figsize=(7.1, 2.15))
    fct_ax, ood_ax = axes
    centers = np.arange(len(OS4_SCENARIOS), dtype=float)
    bar_width = 0.105
    offsets = (
        np.arange(len(eval_summary.ALGOS)) - (len(eval_summary.ALGOS) - 1) / 2
    ) * bar_width

    for scenario_index, (scenario, _title, _ood_top) in enumerate(OS4_SCENARIOS):
        for algo_index, (algo, _label) in enumerate(eval_summary.ALGOS):
            value = by_key[(scenario, algo)]["p99_fct_slowdown"]
            x = centers[scenario_index] + offsets[algo_index]
            fct_ax.bar(
                x,
                value,
                bar_width,
                color=eval_summary.COLORS[algo_index],
                alpha=0.95,
                edgecolor="black",
                linewidth=0.3,
                hatch=eval_summary.HATCHES[algo_index],
                zorder=3,
            )
            if value > 80.0:
                fct_ax.text(
                    x,
                    1.01,
                    f"{value:.0f}",
                    transform=fct_ax.get_xaxis_transform(),
                    ha="center",
                    va="bottom",
                    fontsize=5.5,
                    color="#222222",
                    clip_on=False,
                    zorder=7,
                )

    ood_top = 240.0
    for scenario_index, (scenario, _title, _axis_top) in enumerate(OS4_SCENARIOS):
        overflow = []
        for algo_index, (algo, _label) in enumerate(eval_summary.ALGOS):
            x = centers[scenario_index] + offsets[algo_index]
            p99 = by_key[(scenario, algo)]["nic_ood_p99"]
            maximum = by_key[(scenario, algo)]["nic_ood_max"]
            ood_ax.bar(
                x,
                min(maximum, ood_top),
                bar_width,
                color=eval_summary.COLORS[algo_index],
                alpha=0.45,
                edgecolor="black",
                linewidth=0.3,
                hatch=eval_summary.HATCHES[algo_index],
                zorder=3,
            )
            ood_ax.bar(
                x,
                min(p99, ood_top),
                bar_width,
                color=eval_summary.COLORS[algo_index],
                alpha=0.95,
                edgecolor="black",
                linewidth=0.3,
                hatch=eval_summary.HATCHES[algo_index],
                zorder=4,
            )
            if maximum > ood_top:
                overflow.append((x, maximum))
            if p99 > ood_top:
                ood_ax.scatter(
                    x,
                    ood_top * 0.975,
                    marker="v",
                    s=8,
                    facecolors=eval_summary.COLORS[algo_index],
                    edgecolors="black",
                    linewidths=0.3,
                    clip_on=True,
                    zorder=6,
                )

        if len(overflow) == 3:
            label_offsets = [-0.20, 0.07, 0.40]
        elif len(overflow) == 2:
            label_offsets = [-0.13, 0.13]
        else:
            label_offsets = [0.0] * len(overflow)
        for (bar_x, maximum), label_offset in zip(overflow, label_offsets):
            ood_ax.annotate(
                f"{int(maximum)}",
                xy=(bar_x, 0.995),
                xycoords=ood_ax.get_xaxis_transform(),
                xytext=(centers[scenario_index] + label_offset, 1.10),
                textcoords=ood_ax.get_xaxis_transform(),
                ha="center",
                va="bottom",
                fontsize=5.5,
                color="#222222",
                clip_on=False,
                arrowprops={
                    "arrowstyle": "-|>",
                    "color": "#444444",
                    "linewidth": 0.55,
                    "mutation_scale": 4.5,
                    "shrinkA": 1.0,
                    "shrinkB": 1.0,
                },
                zorder=7,
            )

    workload_labels = [
        "WebSearch\n50%",
        "WebSearch\n80%",
        "CacheFollower\n50%",
        "CacheFollower\n80%",
    ]
    fct_ax.set_ylim(0, 80)
    fct_ax.set_yticks([0, 20, 40, 60, 80])
    fct_ax.set_ylabel("p99 FCT slowdown")
    ood_ax.set_ylim(0, ood_top)
    ood_ax.set_yticks([0, 60, 120, 180, 240])
    ood_ax.set_ylabel("NIC-level OOD")
    for ax in axes:
        ax.set_xticks(centers)
        ax.set_xticklabels(workload_labels)
        ax.tick_params(axis="x", length=0, pad=2)
        ax.set_xlim(-0.5, len(OS4_SCENARIOS) - 0.5)
        style_grouped_axis(ax)

    handles = eval_summary.algorithm_handles() + statistic_handles()
    labels = [label for _algo, label in eval_summary.ALGOS] + ["p99 OOD", "max OOD"]
    fig.legend(
        handles,
        labels,
        loc="upper center",
        ncol=8,
        frameon=False,
        bbox_to_anchor=(0.5, 1.0),
        columnspacing=0.65,
        handlelength=1.0,
        handletextpad=0.35,
    )
    fig.subplots_adjust(
        left=0.075,
        right=0.995,
        bottom=0.22,
        top=0.78,
        wspace=0.24,
    )
    eval_summary.save_figure(fig, output_base)


def draw_faceted(rows, output_base, scenarios):
    by_key = {(row["scenario"], row["algo"]): row for row in rows}
    eval_summary.set_plot_style()
    plt.rcParams.update(
        {
            "font.size": 9.0,
            "axes.labelsize": 11.0,
            "axes.titlesize": 11.0,
            "legend.fontsize": 11.5,
            "ytick.labelsize": 9.0,
        }
    )
    figure_width = 18.2 if len(scenarios) == 8 else 9.4
    fig, axes = plt.subplots(2, len(scenarios), figsize=(figure_width, 3.8))

    for column, (scenario, title, ood_top) in enumerate(scenarios):
        draw_fct_panel(axes[0, column], scenario, by_key)
        axes[0, column].set_title(title, pad=4)
        draw_ood_panel(axes[1, column], scenario, ood_top, by_key)

    axes[0, 0].set_ylabel("p99 FCT slowdown")
    axes[1, 0].set_ylabel("NIC-level OOD")

    handles = eval_summary.algorithm_handles() + statistic_handles()
    labels = [label for _algo, label in eval_summary.ALGOS] + ["p99 OOD", "max OOD"]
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
        left=0.045,
        right=0.997,
        bottom=0.10,
        top=0.80,
        wspace=0.42,
        hspace=0.32,
    )
    eval_summary.save_figure(fig, output_base)


def write_csv(rows, path):
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=list(rows[0].keys()))
        writer.writeheader()
        writer.writerows(rows)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--input-dir",
        type=Path,
        default=Path("simulation/mix/mpeval_nsdi27"),
    )
    parser.add_argument(
        "--output-base",
        type=Path,
        default=None,
    )
    parser.add_argument("--scope", choices=("os4", "all"), default="os4")
    parser.add_argument(
        "--layout",
        choices=("vertical", "horizontal"),
        default="vertical",
    )
    args = parser.parse_args()
    scenarios = ALL_SCENARIOS if args.scope == "all" else OS4_SCENARIOS
    if args.output_base is None:
        suffix = "_all" if args.scope == "all" else ""
        if args.layout == "horizontal":
            suffix += "_horizontal"
        output_base = Path(
            "simulation/mix/mpeval_nsdi27/figures/"
            f"nsdi27_fct_nic_ood_combined{suffix}"
        )
    else:
        output_base = args.output_base
    rows = collect(args.input_dir, scenarios)
    if args.scope == "os4":
        if args.layout == "horizontal":
            draw_compact_os4_horizontal(rows, output_base)
        else:
            draw_compact_os4(rows, output_base)
    else:
        draw_faceted(rows, output_base, scenarios)
    write_csv(rows, output_base.with_suffix(".csv"))
    print(output_base.with_suffix(".pdf"))
    print(output_base.with_suffix(".png"))
    print(output_base.with_suffix(".csv"))


if __name__ == "__main__":
    main()
