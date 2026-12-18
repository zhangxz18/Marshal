#!/usr/bin/env python3
"""Draw training iteration speedup and NIC-level OOD in one NSDI-style figure."""

import argparse
import csv
import os
from pathlib import Path

os.environ.setdefault("MPLCONFIGDIR", "/tmp/matplotlib")

import matplotlib.pyplot as plt
import matplotlib.ticker as mticker
import numpy as np

import draw_nsdi27_eval_summary as summary


ALGORITHM_FILES = {
    "marshal": "fpcc_deficit_ssprobe_pru_ooo_send_rateopt",
    "ecmp": "ecmp",
    "mprdma": "mprdma",
    "falcon": "falcon",
    "nscc": "nscc",
    "adaptive": "adaptive",
}


def read_iteration_time_ms(path):
    with path.open(newline="") as stream:
        rows = list(csv.DictReader(stream))
    if not rows:
        raise RuntimeError(f"no iteration data in {path}")
    start_ns = min(int(row["start_ns"]) for row in rows)
    finish_ns = max(int(row["finish_ns"]) for row in rows)
    return (finish_ns - start_ns) / 1e6


def load_data(experiment_dir):
    scenario = experiment_dir.name
    result_dir = experiment_dir / "result"
    rows = []
    for algo, label in summary.ALGOS:
        file_algo = ALGORITHM_FILES[algo]
        iteration_path = (
            result_dir / f"iteration_summary_{scenario}_{file_algo}.csv"
        )
        ood_path = result_dir / f"ooostat_{scenario}_{file_algo}.txt"
        iteration_ms = read_iteration_time_ms(iteration_path)
        histogram = summary.read_reorder_hist(ood_path, "# degree_hist")
        rows.append(
            {
                "algo": algo,
                "label": label,
                "file_algo": file_algo,
                "iteration_ms": iteration_ms,
                "p99": summary.hist_percentile(histogram, 0.99),
                "max": float(max(value for value, count in histogram.items() if count)),
            }
        )

    ecmp_time = next(row["iteration_ms"] for row in rows if row["algo"] == "ecmp")
    for row in rows:
        row["speedup"] = ecmp_time / row["iteration_ms"]
    return rows


def format_panel(ax):
    ax.grid(axis="y", which="major", color="#dddddd", linewidth=0.45, zorder=0)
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
            0.72,
            color=summary.COLORS[index],
            alpha=0.95,
            edgecolor="black",
            linewidth=0.35,
            hatch=summary.HATCHES[index],
            zorder=3,
        )
    ax.axhline(1.0, color="#666666", linewidth=0.7, linestyle="--", zorder=2)
    ax.set_ylim(0, max(values) * 1.14)
    ax.yaxis.set_major_locator(mticker.MaxNLocator(nbins=4, min_n_ticks=3))
    ax.set_ylabel("Speedup")
    format_panel(ax)


def draw_ood(ax, rows, axis_top):
    x = np.arange(len(rows))
    width = 0.72

    # Max is the light background bar; p99 is the dark foreground bar.
    for index, row in enumerate(rows):
        maximum = row["max"]
        ax.bar(
            x[index],
            min(maximum, axis_top),
            width,
            color=summary.COLORS[index],
            alpha=0.45,
            edgecolor="black",
            linewidth=0.35,
            hatch=summary.HATCHES[index],
            zorder=3,
        )
        if maximum > axis_top:
            ax.text(
                x[index],
                axis_top * 1.015,
                f"{int(maximum)}",
                ha="center",
                va="bottom",
                fontsize=8.0,
                color="#222222",
                clip_on=False,
                zorder=7,
            )

    for index, row in enumerate(rows):
        p99 = row["p99"]
        ax.bar(
            x[index],
            min(p99, axis_top),
            width,
            color=summary.COLORS[index],
            alpha=0.95,
            edgecolor="black",
            linewidth=0.35,
            hatch=summary.HATCHES[index],
            zorder=4,
        )

    ax.set_ylim(0, axis_top)
    ax.yaxis.set_major_locator(mticker.MaxNLocator(nbins=5, min_n_ticks=4))
    ax.set_ylabel("NIC-level OOD")
    format_panel(ax)


def combined_metric_handles():
    return [
        plt.Rectangle(
            (0, 0), 1, 1, facecolor="#777777", alpha=0.95,
            edgecolor="black", linewidth=0.5,
        ),
        plt.Rectangle(
            (0, 0), 1, 1, facecolor="#777777", alpha=0.30,
            edgecolor="black", linewidth=0.5,
        ),
        plt.Line2D(
            [0], [0], marker="o", linestyle="-", markersize=5.2,
            markerfacecolor="white", markeredgecolor="black", markeredgewidth=0.9,
            color="#222222", linewidth=1.4,
        ),
    ]


def write_csv(rows, path):
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", newline="") as stream:
        writer = csv.DictWriter(
            stream,
            fieldnames=(
                "algorithm",
                "config_algorithm",
                "iteration_time_ms",
                "speedup",
                "nic_ood_p99",
                "nic_ood_max",
            ),
        )
        writer.writeheader()
        for row in rows:
            writer.writerow(
                {
                    "algorithm": row["label"],
                    "config_algorithm": row["file_algo"],
                    "iteration_time_ms": f'{row["iteration_ms"]:.6f}',
                    "speedup": f'{row["speedup"]:.6f}',
                    "nic_ood_p99": int(row["p99"]),
                    "nic_ood_max": int(row["max"]),
                }
            )


def draw(experiment_dir, output_base, ood_top):
    rows = load_data(experiment_dir)
    summary.set_plot_style()
    plt.rcParams.update(
        {
            "font.size": 9.0,
            "axes.labelsize": 11.0,
            "legend.fontsize": 10.5,
            "ytick.labelsize": 9.0,
        }
    )
    fig, axes = plt.subplots(1, 2, figsize=(7.2, 2.45))
    draw_speedup(axes[0], rows)
    draw_ood(axes[1], rows, ood_top)
    handles = summary.algorithm_handles() + [
        plt.Rectangle((0, 0), 1, 1, facecolor="#777777", alpha=a, edgecolor="black")
        for a in (0.95, 0.45)
    ]
    labels = [label for _, label in summary.ALGOS] + ["p99", "max"]
    fig.legend(
        handles,
        labels,
        loc="upper center",
        ncol=8,
        frameon=False,
        bbox_to_anchor=(0.5, 0.995),
        columnspacing=0.72,
        handlelength=1.05,
    )
    fig.subplots_adjust(left=0.09, right=0.985, bottom=0.13, top=0.78, wspace=0.30)
    output_base.parent.mkdir(parents=True, exist_ok=True)
    summary.save_figure(fig, output_base)
    write_csv(rows, output_base.with_suffix(".csv"))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--experiment-dir",
        type=Path,
        default=Path(
            "simulation/mix/mpeval_nsdi27/"
            "stage_xformer_incast_tp4_dp2_pp4_ep2_r64_it1_os1"
        ),
    )
    parser.add_argument(
        "--output-base",
        type=Path,
        default=Path(
            "simulation/mix/mpeval_nsdi27/figures/"
            "nsdi27_xformer_training_speedup_nic_ood"
        ),
    )
    parser.add_argument("--ood-top", type=float, default=350.0)
    args = parser.parse_args()
    draw(args.experiment_dir, args.output_base, args.ood_top)
    print(args.output_base.with_suffix(".pdf"))
    print(args.output_base.with_suffix(".png"))
    print(args.output_base.with_suffix(".csv"))


if __name__ == "__main__":
    main()
