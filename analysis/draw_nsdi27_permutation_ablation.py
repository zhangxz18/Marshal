#!/usr/bin/env python3
"""Draw the Permutation OS1 Marshal ablation speedup and NIC-level OOD."""

import csv
import os
from pathlib import Path

os.environ.setdefault("MPLCONFIGDIR", "/tmp/matplotlib")

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

import draw_nsdi27_eval_summary as summary


REPO_ROOT = Path(__file__).resolve().parent.parent
EXPERIMENT = REPO_ROOT / "simulation/mix/mpeval_nsdi27/h320_permutation_os1_s1"
OUTPUT_BASE = (
    REPO_ROOT
    / "simulation/mix/mpeval_nsdi27/figures"
    / "nsdi27_permutation_os1_ablation_speedup_nic_ood"
)
SCENARIO = "h320_permutation_os1_s1"
VARIANTS = [
    ("falcon", "Falcon", "#9D755D", "///"),
    ("arcc_random", "Random PS", "#4C78A8", ""),
    ("fpcc_deficit", "Deficit PS", "#E45756", "\\\\\\"),
    (
        "fpcc_deficit_ssprobe_pru_rateopt",
        "+ Probing",
        "#72B7B2",
        "--",
    ),
    ("marshal", "Marshal", "#F58518", "++"),
]


def read_permutation_jct_ms(path):
    starts = []
    finishes = []
    with path.open() as stream:
        for line in stream:
            if not line.strip() or line.startswith("#"):
                continue
            fields = line.split()
            if len(fields) < 7:
                continue
            start_ns = int(fields[5])
            starts.append(start_ns)
            finishes.append(start_ns + int(fields[6]))
    if len(starts) != 320:
        raise RuntimeError(f"expected 320 completed flows in {path}, got {len(starts)}")
    return (max(finishes) - min(starts)) / 1e6


def collect():
    result_dir = EXPERIMENT / "result"
    ecmp_jct = read_permutation_jct_ms(
        result_dir / f"fct_{SCENARIO}_ecmp.txt"
    )
    rows = []
    for algorithm, label, color, hatch in VARIANTS:
        jct_ms = read_permutation_jct_ms(
            result_dir / f"fct_{SCENARIO}_{algorithm}.txt"
        )
        histogram = summary.read_reorder_hist(
            result_dir / f"ooostat_{SCENARIO}_{algorithm}.txt",
            "# degree_hist",
        )
        rows.append(
            {
                "algorithm": algorithm,
                "label": label,
                "color": color,
                "hatch": hatch,
                "jct_ms": jct_ms,
                "speedup": ecmp_jct / jct_ms,
                "nic_ood_avg": (
                    sum(value * count for value, count in histogram.items())
                    / sum(histogram.values())
                ),
                "nic_ood_p99": summary.hist_percentile(histogram, 0.99),
                "nic_ood_max": float(
                    max(value for value, count in histogram.items() if count)
                ),
            }
        )
    return rows


def write_csv(rows):
    OUTPUT_BASE.parent.mkdir(parents=True, exist_ok=True)
    with OUTPUT_BASE.with_suffix(".csv").open("w", newline="") as stream:
        writer = csv.DictWriter(
            stream,
            fieldnames=(
                "algorithm",
                "label",
                "jct_ms",
                "speedup",
                "nic_ood_avg",
                "nic_ood_p99",
                "nic_ood_max",
            ),
            extrasaction="ignore",
        )
        writer.writeheader()
        writer.writerows(rows)


def style_axis(ax):
    ax.grid(axis="y", color="#dddddd", linewidth=0.45, zorder=0)
    ax.set_axisbelow(True)
    ax.tick_params(axis="x", length=0)
    for spine in ("top", "right"):
        ax.spines[spine].set_visible(False)


def variant_handles(rows):
    return [
        plt.Rectangle(
            (0, 0), 1, 1,
            facecolor=row["color"], edgecolor="black", linewidth=0.35,
            hatch=row["hatch"],
        )
        for row in rows
    ]


def statistic_handles():
    return [
        plt.Rectangle(
            (0, 0), 1, 1, facecolor="#777777", alpha=0.95,
            edgecolor="black",
        ),
        plt.Rectangle(
            (0, 0), 1, 1, facecolor="#777777", alpha=0.62,
            edgecolor="black",
        ),
        plt.Rectangle(
            (0, 0), 1, 1, facecolor="#777777", alpha=0.30,
            edgecolor="black",
        ),
    ]


def draw(rows):
    summary.set_plot_style()
    plt.rcParams.update(
        {
            "font.size": 8.0,
            "axes.labelsize": 9.5,
            "legend.fontsize": 7.2,
            "xtick.labelsize": 7.7,
            "ytick.labelsize": 8.0,
        }
    )
    fig, axes = plt.subplots(2, 1, figsize=(3.7, 3.35), sharex=True)
    x = np.arange(len(rows))
    width = 0.64

    for index, row in enumerate(rows):
        axes[0].bar(
            x[index], row["speedup"], width,
            color=row["color"], edgecolor="black", linewidth=0.35,
            hatch=row["hatch"], zorder=3,
        )
    axes[0].axhline(
        1.0, color="#666666", linestyle="--", linewidth=0.65, zorder=2
    )
    axes[0].set_ylim(0, 3.5)
    axes[0].set_yticks([0, 1, 2, 3])
    axes[0].set_ylabel("Speedup")

    for index, row in enumerate(rows):
        axes[1].bar(
            x[index], row["nic_ood_max"], width,
            color=row["color"], alpha=0.30, edgecolor="black",
            linewidth=0.35, hatch=row["hatch"], zorder=3,
        )
        axes[1].bar(
            x[index], row["nic_ood_p99"], width,
            color=row["color"], alpha=0.62, edgecolor="black",
            linewidth=0.35, hatch=row["hatch"], zorder=4,
        )
        axes[1].bar(
            x[index], row["nic_ood_avg"], width,
            color=row["color"], alpha=0.95, edgecolor="black",
            linewidth=0.35, hatch=row["hatch"], zorder=5,
        )
    axes[1].set_ylim(0, 120)
    axes[1].set_yticks([0, 30, 60, 90, 120])
    axes[1].set_ylabel("NIC-level OOD")
    axes[1].set_xticks(x)
    axes[1].set_xticklabels([row["label"] for row in rows])

    for axis in axes:
        style_axis(axis)

    variants = variant_handles(rows)
    statistics = statistic_handles()
    fig.legend(
        variants, [row["label"] for row in rows],
        loc="upper center", ncol=5, frameon=False,
        bbox_to_anchor=(0.5, 1.0), columnspacing=0.62,
        handlelength=1.0, handletextpad=0.35,
    )
    fig.legend(
        statistics, ["avg", "p99", "max"],
        loc="upper center", ncol=3, frameon=False,
        bbox_to_anchor=(0.5, 0.935), columnspacing=0.85,
        handlelength=1.0, handletextpad=0.35,
    )
    fig.subplots_adjust(
        left=0.15, right=0.99, bottom=0.13, top=0.79, hspace=0.30,
    )
    summary.save_figure(fig, OUTPUT_BASE)


def main():
    rows = collect()
    write_csv(rows)
    draw(rows)
    for row in rows:
        print(
            f"{row['label']}: JCT={row['jct_ms']:.6f} ms, "
            f"speedup={row['speedup']:.4f}, "
            f"avg/p99/max OOD={row['nic_ood_avg']:.2f}/"
            f"{row['nic_ood_p99']:.0f}/{row['nic_ood_max']:.0f}"
        )
    print(OUTPUT_BASE.with_suffix(".pdf"))
    print(OUTPUT_BASE.with_suffix(".png"))
    print(OUTPUT_BASE.with_suffix(".csv"))


if __name__ == "__main__":
    main()
