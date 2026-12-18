#!/usr/bin/env python3
import argparse
import csv
import os
from pathlib import Path

os.environ.setdefault("MPLCONFIGDIR", "/tmp/matplotlib")

import matplotlib.ticker as mticker
import matplotlib.pyplot as plt
import numpy as np


ALGOS = [
    ("fpcc_deficit", "FAP"),
    ("fpcc_deficit_ssprobe_pru_rateopt", "PRU"),
    ("fpcc_deficit_ssprobe_pru_ooo_send_rateopt", "PRU+OOO"),
    ("ecmp", "ECMP"),
    ("falcon", "Falcon"),
    ("mprdma", "MPRDMA"),
    ("nscc", "NSCC"),
    ("strack", "STRACK"),
    ("adaptive", "Adaptive"),
]

SCENARIOS = [
    ("cachefollower", "os1", 50, "CacheFollower\nOS1 50%"),
    ("cachefollower", "os1", 80, "CacheFollower\nOS1 80%"),
    ("cachefollower", "os4_prune", 50, "CacheFollower\nOS4-prune 50%"),
    ("cachefollower", "os4_prune", 80, "CacheFollower\nOS4-prune 80%"),
    ("websearch", "os1", 50, "WebSearch\nOS1 50%"),
    ("websearch", "os1", 80, "WebSearch\nOS1 80%"),
    ("websearch", "os4_prune", 50, "WebSearch\nOS4-prune 50%"),
    ("websearch", "os4_prune", 80, "WebSearch\nOS4-prune 80%"),
]


def percentile(values, p):
    if not values:
        return float("nan")
    arr = np.sort(np.asarray(values, dtype=float))
    idx = int(np.ceil(p / 100.0 * len(arr))) - 1
    idx = min(max(idx, 0), len(arr) - 1)
    return float(arr[idx])


def read_slowdowns(path):
    slowdowns = []
    with path.open() as f:
        for line in f:
            if not line.strip() or line.startswith("#"):
                continue
            parts = line.split()
            if len(parts) < 8:
                continue
            fct_ns = float(parts[6])
            standalone_ns = float(parts[7])
            if standalone_ns <= 0:
                continue
            slowdowns.append(max(1.0, fct_ns / standalone_ns))
    return slowdowns


def collect(input_dir):
    rows = []
    for workload, topo, load, _title in SCENARIOS:
        suffix = f"h320_{workload}_{topo}_load{load}_s1"
        result_dir = input_dir / suffix / "result"
        for algo, label in ALGOS:
            path = result_dir / f"fct_{suffix}_{algo}.txt"
            if not path.exists():
                rows.append({
                    "scenario": suffix,
                    "algo": algo,
                    "label": label,
                    "flows": 0,
                    "avg": float("nan"),
                    "p50": float("nan"),
                    "p95": float("nan"),
                    "p99": float("nan"),
                })
                continue
            slowdowns = read_slowdowns(path)
            rows.append({
                "scenario": suffix,
                "algo": algo,
                "label": label,
                "flows": len(slowdowns),
                "avg": float(np.mean(slowdowns)) if slowdowns else float("nan"),
                "p50": percentile(slowdowns, 50),
                "p95": percentile(slowdowns, 95),
                "p99": percentile(slowdowns, 99),
            })
    return rows


def draw(rows, output_base, linear_y=False):
    by_key = {(row["scenario"], row["algo"]): row for row in rows}
    colors = [
        "#4C78A8",
        "#F58518",
        "#E45756",
        "#72B7B2",
        "#54A24B",
        "#B279A2",
        "#9D755D",
        "#7F7F7F",
        "#EECA3B",
    ]
    hatches = ["", "///", "\\\\\\", "--", "xx", "..", "++", "oo", ""]

    plt.rcParams.update({
        "font.size": 8,
        "axes.labelsize": 8,
        "axes.titlesize": 8,
        "legend.fontsize": 7,
        "xtick.labelsize": 6,
        "ytick.labelsize": 7,
        "pdf.fonttype": 42,
        "ps.fonttype": 42,
        "axes.linewidth": 0.7,
        "hatch.linewidth": 0.5,
    })

    fig, axes = plt.subplots(2, 4, figsize=(7.2, 3.15), sharey=True)
    x = np.arange(len(ALGOS))
    width = 0.72

    max_y = 1.0
    for ax, (workload, topo, load, title) in zip(axes.flat, SCENARIOS):
        suffix = f"h320_{workload}_{topo}_load{load}_s1"
        avg = [by_key[(suffix, algo)]["avg"] for algo, _ in ALGOS]
        p99 = [by_key[(suffix, algo)]["p99"] for algo, _ in ALGOS]
        max_y = max(max_y, np.nanmax(avg), np.nanmax(p99))

        for i, ((_algo, _label), value) in enumerate(zip(ALGOS, p99)):
            if np.isnan(value):
                continue
            bottom = 0.0 if linear_y else 1.0
            height = value if linear_y else max(value - 1.0, 1e-6)
            ax.bar(
                x[i],
                height,
                width,
                bottom=bottom,
                color=colors[i],
                alpha=0.45,
                edgecolor="black",
                linewidth=0.35,
                hatch=hatches[i],
                zorder=2,
            )
        for i, ((_algo, _label), value) in enumerate(zip(ALGOS, avg)):
            if np.isnan(value):
                continue
            bottom = 0.0 if linear_y else 1.0
            height = value if linear_y else max(value - 1.0, 1e-6)
            ax.bar(
                x[i],
                height,
                width,
                bottom=bottom,
                color=colors[i],
                alpha=0.95,
                edgecolor="black",
                linewidth=0.35,
                hatch=hatches[i],
                zorder=3,
            )
        ax.set_title(title, pad=2)
        if not linear_y:
            ax.set_yscale("log")
        ax.grid(axis="y", which="major", color="#dddddd", linewidth=0.45, zorder=0)
        ax.set_axisbelow(True)
        ax.set_xticks(x)
        ax.set_xticklabels([])
        ax.tick_params(axis="x", length=0)
        for spine in ("top", "right"):
            ax.spines[spine].set_visible(False)

    for ax in axes[:, 0]:
        ax.set_ylabel("FCT slowdown")

    if linear_y:
        for ax in axes.flat:
            ax.set_ylim(0, max(10.0, max_y * 1.12))
            ax.yaxis.set_major_locator(mticker.MaxNLocator(5))
    else:
        for ax in axes.flat:
            ax.set_ylim(1.0, max(150.0, max_y * 1.15))
            ax.set_yticks([1, 2, 5, 10, 20, 50, 100])
            ax.set_yticklabels(["1", "2", "5", "10", "20", "50", "100"])

    handles = [
        plt.Rectangle((0, 0), 1, 1, facecolor=colors[i], edgecolor="black",
                      linewidth=0.35, hatch=hatches[i])
        for i in range(len(ALGOS))
    ]
    handles.append(plt.Rectangle((0, 0), 1, 1, facecolor="#777777",
                                  alpha=0.95, edgecolor="black", linewidth=0.35))
    handles.append(plt.Rectangle((0, 0), 1, 1, facecolor="#777777",
                                  alpha=0.45, edgecolor="black", linewidth=0.35))
    labels = [label for _algo, label in ALGOS] + ["avg", "p99"]
    fig.legend(handles, labels, loc="upper center", ncol=11, frameon=False,
               bbox_to_anchor=(0.5, 1.02), columnspacing=0.65, handlelength=1.1)
    fig.tight_layout(rect=(0, 0, 1, 0.91), w_pad=0.35, h_pad=0.50)

    output_base.parent.mkdir(parents=True, exist_ok=True)
    fig.savefig(output_base.with_suffix(".pdf"), bbox_inches="tight", pad_inches=0.02)
    fig.savefig(output_base.with_suffix(".png"), dpi=300, bbox_inches="tight", pad_inches=0.02)
    plt.close(fig)


def write_csv(rows, path):
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", newline="") as f:
        writer = csv.DictWriter(
            f, fieldnames=["scenario", "algo", "label", "flows", "avg", "p50", "p95", "p99"]
        )
        writer.writeheader()
        for row in rows:
            writer.writerow(row)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--input-dir",
        default="simulation/mix/MultipathEvalRemote",
        help="MultipathEval result root",
    )
    parser.add_argument(
        "--output",
        default="simulation/mix/MultipathEvalRemote/figures/nsdi_fct_slowdown_summary",
        help="output path without extension",
    )
    parser.add_argument(
        "--linear-y",
        action="store_true",
        help="use a linear y-axis instead of the default log scale",
    )
    args = parser.parse_args()

    rows = collect(Path(args.input_dir))
    output_base = Path(args.output)
    draw(rows, output_base, linear_y=args.linear_y)
    write_csv(rows, output_base.with_suffix(".csv"))
    print(output_base.with_suffix(".pdf"))
    print(output_base.with_suffix(".png"))
    print(output_base.with_suffix(".csv"))


if __name__ == "__main__":
    main()
