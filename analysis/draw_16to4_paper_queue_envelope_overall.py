#!/usr/bin/env python3
"""Draw the 0--1.5 ms per-path queue envelopes for three transport schemes.

The queue source and sampling semantics intentionally match the ``Overall``
row of ``draw_16to4_paper_wide_combined_queue_ooo.py``: Qindex 3 on the four
Node-0 uplinks, relative to 2020 ms.  Each colored band is bounded by the
minimum and maximum queue across those four paths at each sample time.
"""

import argparse
import os
from pathlib import Path

os.environ.setdefault("MPLCONFIGDIR", "/tmp/fap_mplconfig")

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.lines import Line2D
from matplotlib.patches import Patch
import numpy as np

import draw_16to4_paper_wide_queue_ooo as base
from draw_16to4_paper_wide_queue_minmax_ooo import queue_minmax


ALGORITHMS = [
    ("marshal", "Marshal", "log_fpcc_deficit_ssprobe_pru_ooo_send_rateopt.txt", "#F58518", 4),
    ("mprdma", "MP-RDMA", "log_mprdma.txt", "#E45756", 2),
    ("falcon", "Falcon", "log_falcon.txt", "#4C78A8", 3),
]

START_MS = 0.0
END_MS = 1.5
STEP_MS = 0.002


plt.rcParams.update({
    "font.size": 9.0,
    "font.family": "sans-serif",
    "axes.labelsize": 10.0,
    "axes.titlesize": 9.0,
    "axes.linewidth": 0.85,
    "axes.grid": True,
    "axes.axisbelow": True,
    "xtick.labelsize": 9.0,
    "ytick.labelsize": 9.0,
    "legend.fontsize": 9.0,
    "grid.linewidth": 0.35,
    "grid.alpha": 0.32,
    "pdf.fonttype": 42,
    "ps.fonttype": 42,
    "savefig.dpi": 600,
    "savefig.bbox": "tight",
    "savefig.pad_inches": 0.02,
})


def style_axis(ax):
    ax.spines["top"].set_visible(False)
    ax.spines["right"].set_visible(False)
    ax.tick_params(direction="out", length=3, width=0.8)
    ax.grid(axis="y")


def draw_envelopes(ax, data, start_ms, end_ms, inset=False):
    # Draw the broad baseline envelopes first and Marshal last so its narrow
    # envelope remains visible near the bottom of the plot.
    plot_order = ["mprdma", "falcon", "marshal"]
    by_key = {item[0]: item for item in ALGORITHMS}
    for key in plot_order:
        _key, _label, _log_name, color, zorder = by_key[key]
        x, min_q, max_q = queue_minmax(
            data[key], start_ms, end_ms, STEP_MS, base.QUEUE_SMOOTH_BINS
        )
        fill_alpha = 0.20 if key == "marshal" else 0.13
        ax.fill_between(
            x, min_q, max_q, color=color, alpha=fill_alpha,
            linewidth=0, zorder=zorder,
        )
        linewidth = 1.35 if key == "marshal" else 1.05
        ax.plot(
            x, max_q, color=color, linestyle="-", linewidth=linewidth,
            alpha=0.98, zorder=zorder + 0.2,
        )
        ax.plot(
            x, min_q, color=color, linestyle="--", linewidth=linewidth,
            alpha=0.98, zorder=zorder + 0.2,
        )

    ax.set_xlim(start_ms, end_ms)
    style_axis(ax)
    if inset:
        ax.set_ylim(0, 200)
        ax.set_xticks([1.5, 2.0, 2.5])
        ax.set_yticks([0, 100, 200])
        ax.tick_params(labelsize=7.5, length=2.2)
        ax.set_title("Steady-state zoom", pad=2.0, fontsize=8.0)


def draw_marshal_zoom(ax, data):
    color = next(item[3] for item in ALGORITHMS if item[0] == "marshal")
    x, min_q, max_q = queue_minmax(
        data["marshal"], START_MS, END_MS, STEP_MS, base.QUEUE_SMOOTH_BINS
    )
    ax.fill_between(x, min_q, max_q, color=color, alpha=0.20, linewidth=0)
    ax.plot(x, max_q, color=color, linestyle="-", linewidth=1.25)
    ax.plot(x, min_q, color=color, linestyle="--", linewidth=1.25)
    ax.set_xlim(START_MS, END_MS)
    ax.set_ylim(0, 40)
    ax.set_xticks([0, 0.5, 1.0, 1.5])
    ax.set_yticks([0, 20, 40])
    ax.tick_params(labelsize=7.5, length=2.2)
    ax.set_title("Marshal (zoom)", pad=2.0, fontsize=8.0)
    style_axis(ax)
    for spine in ax.spines.values():
        spine.set_visible(True)
        spine.set_linewidth(0.75)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--result-dir", default=base.DEFAULT_RESULT_DIR)
    parser.add_argument("--output-dir", default=None)
    parser.add_argument("--base-ns", type=int, default=2020000000)
    parser.add_argument("--queue-node", type=int, default=0)
    parser.add_argument("--qindex", type=int, default=3)
    parser.add_argument("--next-hops", nargs="+", type=int, default=[2, 3, 4, 5])
    args = parser.parse_args()

    result_dir = Path(args.result_dir)
    output_dir = Path(args.output_dir) if args.output_dir else result_dir / "paper_ooo_figures"
    output_dir.mkdir(parents=True, exist_ok=True)

    queue_data = {}
    for key, label, log_name, _color, _zorder in ALGORITHMS:
        log_path = result_dir / log_name
        if not log_path.exists():
            raise SystemExit(f"[error] missing log: {log_path}")
        queue_data[key] = base.parse_path_queues(
            str(log_path), args.queue_node, args.qindex,
            args.next_hops, args.base_ns,
        )
        print(
            f"{label}: {sum(len(v) for v in queue_data[key].values())} "
            "queue samples"
        )

    fig, ax = plt.subplots(figsize=(3.8, 2.55))
    fig.subplots_adjust(left=0.15, right=0.985, bottom=0.19, top=0.73)
    draw_envelopes(ax, queue_data, START_MS, END_MS)
    ax.set_ylim(0, 800)
    ax.set_xticks([0, 0.5, 1.0, 1.5])
    ax.set_yticks([0, 200, 400, 600, 800])
    ax.set_xlabel("Time (ms)")
    ax.set_ylabel("Per-path queue (KB)")

    inset = ax.inset_axes([0.51, 0.50, 0.465, 0.43])
    draw_marshal_zoom(inset, queue_data)

    algo_handles = [
        Patch(facecolor=color, edgecolor=color, alpha=0.35, label=label)
        for _key, label, _log_name, color, _zorder in ALGORITHMS
    ]
    bound_handles = [
        Line2D([0], [0], color="#333333", linestyle="-", linewidth=1.2,
               label="max queue"),
        Line2D([0], [0], color="#333333", linestyle="--", linewidth=1.2,
               label="min queue"),
    ]
    legend_handles = [
        algo_handles[0], bound_handles[0],
        algo_handles[1], bound_handles[1],
        algo_handles[2],
    ]
    fig.legend(
        handles=legend_handles,
        loc="upper center", bbox_to_anchor=(0.5, 0.985), ncol=3,
        frameon=False, handlelength=1.15, handletextpad=0.32,
        columnspacing=0.65,
    )

    out_prefix = output_dir / "paper_16to4_queue_envelope_overall"
    fig.savefig(f"{out_prefix}.pdf")
    fig.savefig(f"{out_prefix}.png")
    plt.close(fig)
    print(f"saved {out_prefix}.pdf and .png")


if __name__ == "__main__":
    main()
