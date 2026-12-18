#!/usr/bin/env python3
"""Draw speedup and NIC-level OOD for the NSDI'27 heterogeneity experiments."""

import argparse
import csv
import os
from pathlib import Path

os.environ.setdefault("MPLCONFIGDIR", "/tmp/matplotlib")

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import matplotlib.ticker as mticker
from matplotlib.transforms import Bbox
import numpy as np

import draw_nsdi27_eval_summary as summary


REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_INPUT = REPO_ROOT / "simulation/mix/mpeval_nsdi27_hetero"
SCENARIO_SUITES = {
    "static": [
        ("h320_alltoall_os1_asym10_s1", "10% 100-Gb/s links"),
        ("h320_alltoall_os1_delay10x2_s1", "10% 2×-delay links"),
        ("h320_alltoall_os1_bg8_s1", "8 background flows"),
    ],
    "dynamic": [
        (
            "h320_alltoall_os1_dyn_asym10_t2020ms_s1",
            "Bandwidth heterogeneity",
        ),
        (
            "h320_alltoall_os1_dyn_delay1x21_t2020ms_s1",
            "Link-delay heterogeneity",
        ),
        ("h320_alltoall_os1_bg128_s1", "Single-path background flows"),
    ],
}
OUTPUT_NAMES = {
    "static": "nsdi27_hetero_speedup_nic_ood_combined",
    "dynamic": "nsdi27_hetero_dynamic_speedup_nic_ood_combined",
}


def read_jct_ms(path: Path):
    rows = []
    with path.open() as stream:
        for line in stream:
            if not line.strip() or line.startswith("#"):
                continue
            fields = line.split()
            if len(fields) < 7:
                continue
            total = int(fields[1])
            completed = int(fields[2])
            if total != completed:
                raise RuntimeError(f"incomplete job in {path}: {completed}/{total}")
            rows.append(float(fields[6]) / 1e6)
    if len(rows) != 1:
        raise RuntimeError(f"expected one JCT row in {path}, got {len(rows)}")
    return rows[0]


def collect(input_dir: Path, scenarios):
    rows = []
    for scenario, title in scenarios:
        result_dir = input_dir / scenario / "result"
        scenario_rows = []
        for algo, label in summary.ALGOS:
            jct_path = result_dir / f"jct_{scenario}_{algo}.txt"
            ood_path = result_dir / f"ooostat_{scenario}_{algo}.txt"
            histogram = summary.read_reorder_hist(ood_path, "# degree_hist")
            scenario_rows.append(
                {
                    "scenario": scenario,
                    "title": title,
                    "algorithm": algo,
                    "label": label,
                    "jct_ms": read_jct_ms(jct_path),
                    "nic_ood_p99": summary.hist_percentile(histogram, 0.99),
                    "nic_ood_p999": summary.hist_percentile(histogram, 0.999),
                    "nic_ood_max": float(
                        max(value for value, count in histogram.items() if count)
                    ),
                }
            )
        ecmp_jct = next(
            row["jct_ms"] for row in scenario_rows if row["algorithm"] == "ecmp"
        )
        for row in scenario_rows:
            row["speedup"] = ecmp_jct / row["jct_ms"]
        rows.extend(scenario_rows)
    return rows


def write_csv(rows, path: Path):
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", newline="") as stream:
        writer = csv.DictWriter(
            stream,
            fieldnames=(
                "scenario",
                "title",
                "algorithm",
                "label",
                "jct_ms",
                "speedup",
                "nic_ood_p99",
                "nic_ood_p999",
                "nic_ood_max",
            ),
        )
        writer.writeheader()
        writer.writerows(rows)


def format_panel(ax):
    ax.grid(axis="y", color="#dddddd", linewidth=0.45, zorder=0)
    ax.set_axisbelow(True)
    ax.set_xticks(np.arange(len(summary.ALGOS)))
    ax.set_xticklabels([])
    ax.tick_params(axis="x", length=0)
    for spine in ("top", "right"):
        ax.spines[spine].set_visible(False)


def draw_speedup(ax, rows):
    x = np.arange(len(rows))
    values = [row["speedup"] for row in rows]
    for index, value in enumerate(values):
        ax.bar(
            x[index],
            value,
            0.74,
            color=summary.COLORS[index],
            alpha=0.95,
            edgecolor="black",
            linewidth=0.35,
            hatch=summary.HATCHES[index],
            zorder=3,
        )
    ax.axhline(1.0, color="#666666", linestyle="--", linewidth=0.65, zorder=2)
    ax.set_ylim(0, max(values) * 1.13)
    ax.yaxis.set_major_locator(mticker.MaxNLocator(nbins=4, min_n_ticks=3))
    format_panel(ax)


def draw_ood(ax, rows):
    x = np.arange(len(rows))
    axis_top = 400.0
    clipped_indices = {
        index
        for index, row in enumerate(rows)
        if row["nic_ood_p999"] > axis_top
    }
    for index, row in enumerate(rows):
        p999 = row["nic_ood_p999"]
        ax.bar(
            x[index],
            min(p999, axis_top),
            0.74,
            color=summary.COLORS[index],
            alpha=0.45,
            edgecolor="black",
            linewidth=0.35,
            hatch=summary.HATCHES[index],
            zorder=3,
        )
    for index, row in enumerate(rows):
        p99 = row["nic_ood_p99"]
        ax.bar(
            x[index],
            min(p99, axis_top),
            0.74,
            color=summary.COLORS[index],
            alpha=0.95,
            edgecolor="black",
            linewidth=0.35,
            hatch=summary.HATCHES[index],
            zorder=4,
        )
        if row["nic_ood_p999"] > axis_top:
            clipped_rank = sorted(clipped_indices).index(index)
            label_height = axis_top * (1.035 + 0.10 * (clipped_rank % 2))
            ax.annotate(
                f'{int(row["nic_ood_p999"])}',
                xy=(x[index], axis_top * 0.995),
                xytext=(x[index], label_height),
                ha="center",
                va="bottom",
                fontsize=7.4,
                color="#222222",
                arrowprops={
                    "arrowstyle": "-",
                    "color": "#555555",
                    "linewidth": 0.55,
                    "shrinkA": 1.5,
                    "shrinkB": 1.5,
                    "clip_on": False,
                },
                clip_on=False,
                annotation_clip=False,
                zorder=7,
            )
    ax.set_ylim(0, axis_top)
    ax.yaxis.set_major_locator(mticker.MaxNLocator(nbins=4, min_n_ticks=3))
    format_panel(ax)


def statistic_handles():
    return [
        plt.Rectangle((0, 0), 1, 1, facecolor="#777777", alpha=0.95,
                      edgecolor="black"),
        plt.Rectangle((0, 0), 1, 1, facecolor="#777777", alpha=0.45,
                      edgecolor="black"),
    ]


def format_grouped_panel(ax):
    ax.grid(axis="y", color="#dddddd", linewidth=0.45, zorder=0)
    ax.set_axisbelow(True)
    for spine in ("top", "right"):
        ax.spines[spine].set_visible(False)


def draw_compact(rows, output_base: Path, scenarios):
    by_key = {(row["scenario"], row["algorithm"]): row for row in rows}
    summary.set_plot_style()
    plt.rcParams.update(
        {
            "font.size": 8.0,
            "axes.labelsize": 9.0,
            "legend.fontsize": 7.3,
            "xtick.labelsize": 7.6,
            "ytick.labelsize": 7.6,
        }
    )

    fig, axes = plt.subplots(2, 1, figsize=(3.5, 3.55), sharex=True)
    centers = np.arange(len(scenarios), dtype=float)
    bar_width = 0.105
    offsets = (
        np.arange(len(summary.ALGOS)) - (len(summary.ALGOS) - 1) / 2
    ) * bar_width

    speedups = []
    for scenario_index, (scenario, _title) in enumerate(scenarios):
        for algo_index, (algorithm, _label) in enumerate(summary.ALGOS):
            value = by_key[(scenario, algorithm)]["speedup"]
            speedups.append(value)
            axes[0].bar(
                centers[scenario_index] + offsets[algo_index],
                value,
                bar_width,
                color=summary.COLORS[algo_index],
                alpha=0.95,
                edgecolor="black",
                linewidth=0.3,
                hatch=summary.HATCHES[algo_index],
                zorder=3,
            )
    axes[0].axhline(
        1.0, color="#666666", linestyle="--", linewidth=0.65, zorder=2
    )
    axes[0].set_ylim(0, max(speedups) * 1.13)
    axes[0].yaxis.set_major_locator(mticker.MaxNLocator(nbins=4, min_n_ticks=3))

    axis_top = 400.0
    for scenario_index, (scenario, _title) in enumerate(scenarios):
        overflow = []
        for algo_index, (algorithm, _label) in enumerate(summary.ALGOS):
            row = by_key[(scenario, algorithm)]
            x = centers[scenario_index] + offsets[algo_index]
            p99 = row["nic_ood_p99"]
            p999 = row["nic_ood_p999"]
            axes[1].bar(
                x,
                min(p999, axis_top),
                bar_width,
                color=summary.COLORS[algo_index],
                alpha=0.45,
                edgecolor="black",
                linewidth=0.3,
                hatch=summary.HATCHES[algo_index],
                zorder=3,
            )
            axes[1].bar(
                x,
                min(p99, axis_top),
                bar_width,
                color=summary.COLORS[algo_index],
                alpha=0.95,
                edgecolor="black",
                linewidth=0.3,
                hatch=summary.HATCHES[algo_index],
                zorder=4,
            )
            if p999 > axis_top:
                overflow.append((x, p999))

        count = len(overflow)
        if count > 1:
            label_offsets = np.linspace(-0.31, 0.31, count)
        else:
            label_offsets = [0.0] * count
        for rank, ((bar_x, p999), label_offset) in enumerate(
            zip(overflow, label_offsets)
        ):
            axes[1].annotate(
                f"{int(p999)}",
                xy=(bar_x, 0.995),
                xycoords=axes[1].get_xaxis_transform(),
                xytext=(centers[scenario_index] + label_offset,
                        1.035 + 0.075 * (rank % 2)),
                textcoords=axes[1].get_xaxis_transform(),
                ha="center",
                va="bottom",
                fontsize=6.5,
                color="#222222",
                clip_on=False,
                arrowprops={
                    "arrowstyle": "-",
                    "color": "#555555",
                    "linewidth": 0.55,
                    "shrinkA": 1.0,
                    "shrinkB": 1.0,
                },
                annotation_clip=False,
                zorder=7,
            )

    axes[1].set_ylim(0, axis_top)
    axes[1].set_yticks([0, 100, 200, 300, 400])
    axes[0].set_ylabel("Speedup")
    axes[1].set_ylabel("NIC-level OOD")
    axes[1].set_xticks(centers)
    axes[1].set_xticklabels(
        [
            "Bandwidth\nheterogeneity",
            "Link-delay\nheterogeneity",
            "Single-path\nbackground flows",
        ]
    )
    axes[0].tick_params(axis="x", length=0)
    axes[1].tick_params(axis="x", length=0, pad=2)
    axes[0].set_xlim(-0.5, len(scenarios) - 0.5)
    for ax in axes:
        format_grouped_panel(ax)

    handles = summary.algorithm_handles() + statistic_handles()
    labels = [label for _algo, label in summary.ALGOS] + ["p99", "p99.9"]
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
        bottom=0.15,
        top=0.86,
        hspace=0.40,
    )
    output_base.parent.mkdir(parents=True, exist_ok=True)
    # Keep the original crop while enlarging and distributing the legend.
    fig.canvas.draw()
    bounds = fig.get_tightbbox(fig.canvas.get_renderer()).padded(0.02)
    bounds = Bbox.from_bounds(bounds.x0, bounds.y0,
                              247.5031280517578 / 72, 234.33062744140625 / 72)
    fig.legends[0].remove()
    fig.legend(
        handles, labels, loc="upper left", ncol=4, frameon=False,
        fontsize=8.5, mode="expand",
        bbox_to_anchor=((bounds.x0 + 0.06) / fig.get_figwidth(), 1.0,
                        (bounds.width - 0.12) / fig.get_figwidth(), 0),
        handlelength=0.9, handletextpad=0.28, columnspacing=0.48,
    )
    fig.savefig(output_base.with_suffix(".pdf"), bbox_inches=bounds, pad_inches=0)
    fig.savefig(output_base.with_suffix(".png"), dpi=300, bbox_inches=bounds, pad_inches=0)
    plt.close(fig)


def draw(rows, output_base: Path, scenarios):
    by_scenario = {
        scenario: [row for row in rows if row["scenario"] == scenario]
        for scenario, _title in scenarios
    }
    summary.set_plot_style()
    plt.rcParams.update(
        {
            "font.size": 8.5,
            "axes.labelsize": 10.5,
            "axes.titlesize": 10.0,
            "legend.fontsize": 8.5,
            "ytick.labelsize": 8.5,
        }
    )
    fig, axes = plt.subplots(2, len(scenarios), figsize=(7.1, 3.8))
    for column, (scenario, title) in enumerate(scenarios):
        scenario_rows = by_scenario[scenario]
        draw_speedup(axes[0, column], scenario_rows)
        axes[0, column].set_title(title, pad=4)
        draw_ood(axes[1, column], scenario_rows)

    axes[0, 0].set_ylabel("Speedup")
    axes[1, 0].set_ylabel("NIC-level OOD")

    handles = summary.algorithm_handles() + statistic_handles()
    labels = [label for _algo, label in summary.ALGOS] + ["p99", "p99.9"]
    fig.legend(
        handles,
        labels,
        loc="upper center",
        ncol=8,
        frameon=False,
        bbox_to_anchor=(0.5, 0.995),
        columnspacing=0.58,
        handlelength=1.05,
        handletextpad=0.35,
    )
    fig.subplots_adjust(
        left=0.09,
        right=0.995,
        bottom=0.09,
        top=0.79,
        wspace=0.38,
        hspace=0.31,
    )
    output_base.parent.mkdir(parents=True, exist_ok=True)
    summary.save_figure(fig, output_base)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--input-dir", type=Path, default=DEFAULT_INPUT)
    parser.add_argument(
        "--suite", choices=tuple(SCENARIO_SUITES), default="static"
    )
    parser.add_argument("--output-base", type=Path)
    parser.add_argument(
        "--layout", choices=("panels", "compact"), default="panels"
    )
    args = parser.parse_args()
    scenarios = SCENARIO_SUITES[args.suite]
    rows = collect(args.input_dir.resolve(), scenarios)
    output_base = (
        args.output_base.resolve()
        if args.output_base
        else (
            args.input_dir.resolve()
            / "figures"
            / (
                OUTPUT_NAMES[args.suite]
                + ("_compact" if args.layout == "compact" else "")
            )
        )
    )
    write_csv(rows, output_base.with_suffix(".csv"))
    if args.layout == "compact":
        draw_compact(rows, output_base, scenarios)
    else:
        draw(rows, output_base, scenarios)
    print(output_base.with_suffix(".pdf"))
    print(output_base.with_suffix(".png"))
    print(output_base.with_suffix(".csv"))


if __name__ == "__main__":
    main()
