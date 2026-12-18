#!/usr/bin/env python3
"""Draw a double-column motivation figure for 16to4_4eq_path.

Layout:
  top row:    convergence window
  bottom row: startup window
  columns:    MP-RDMA per-path queue, Falcon per-path queue,
              Ideal per-path queue, OOD
"""

import argparse
import os
import re
from collections import defaultdict

os.environ.setdefault("MPLCONFIGDIR", "/tmp/fap_mplconfig")

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np


DEFAULT_RESULT_DIR = "simulation/mix/MultipathTest/16to4_4eq_path/result"
QUEUE_ALGOS = [
    ("mprdma", "MP-RDMA", "log_mprdma.txt", "#B07AA1", "-."),
    ("falcon", "Falcon", "log_falcon.txt", "#59A14F", "--"),
    ("ideal", "Ideal", "log_ideal.txt", "#E15759", "-"),
]
OOO_ALGOS = QUEUE_ALGOS
PATH_STYLE = [
    ("Path 1", "#4E79A7", "-"),
    ("Path 2", "#F28E2B", "--"),
    ("Path 3", "#59A14F", "-."),
    ("Path 4", "#B07AA1", ":"),
]

WINDOWS = [
    ("Convergence", 7.0, 10.0, 0.010, 7),
    ("Startup", 0.0, 0.30, 0.002, 3),
]
QUEUE_SMOOTH_BINS = 1

QUEUE_RE = re.compile(
    r"^\[PrintQueue\]\s+(\d+)\s+Node(\d+)\s+EgressPort(\d+)\s+"
    r"(?:NextHop(\d+)\s+)?Qindex(\d+)\s+QueueSize:\s+(\d+)"
)
OOO_RE = re.compile(
    r"^\[RECV_OOO\]\s+(\d+)\s+Node(\d+)\s+OOO: QP "
    r"\(sip, sport, qpgroup, dip, dport\): "
    r"\(([^,]+),\s*(\d+),\s*(\d+),\s*([^,]+),\s*(\d+)\) "
    r"max_ooo_degree=(\d+)pkts max_recv_buffer=(\d+)pkts"
)

plt.rcParams.update({
    "font.size": 6.9,
    "font.family": "serif",
    "font.serif": ["Times New Roman", "DejaVu Serif"],
    "axes.labelsize": 7.2,
    "axes.titlesize": 7.8,
    "axes.linewidth": 0.72,
    "axes.grid": True,
    "axes.axisbelow": True,
    "xtick.labelsize": 6.5,
    "ytick.labelsize": 6.5,
    "legend.fontsize": 6.4,
    "lines.linewidth": 1.15,
    "grid.linewidth": 0.30,
    "grid.linestyle": "-",
    "grid.alpha": 0.30,
    "pdf.fonttype": 42,
    "ps.fonttype": 42,
    "savefig.dpi": 600,
    "savefig.bbox": "tight",
    "savefig.pad_inches": 0.018,
})


def moving_average(y, width):
    if width <= 1 or len(y) <= 2:
        return y
    width = min(width, len(y))
    kernel = np.ones(width, dtype=float) / width
    pad_left = width // 2
    pad_right = width - 1 - pad_left
    padded = np.pad(y, (pad_left, pad_right), mode="edge")
    return np.convolve(padded, kernel, mode="valid")


def resample_step(values, grid):
    if not values:
        return np.zeros_like(grid)
    times = np.array([v[0] for v in values], dtype=float)
    queues = np.array([v[1] for v in values], dtype=float)
    idx = np.searchsorted(times, grid, side="right") - 1
    return np.where(idx >= 0, queues[np.maximum(idx, 0)], 0.0)


def parse_path_queues(path, node, qindex, next_hops, base_ns):
    hop_filter = {str(h) for h in next_hops}
    hop_to_label = {str(h): f"Path {idx + 1}" for idx, h in enumerate(next_hops)}
    series = defaultdict(list)

    with open(path, "r", errors="ignore") as f:
        for line in f:
            match = QUEUE_RE.match(line)
            if not match:
                continue
            ts_ns = int(match.group(1))
            cur_node = int(match.group(2))
            next_hop = match.group(4)
            qi = int(match.group(5))
            qbytes = int(match.group(6))

            if cur_node != node or qi != qindex:
                continue
            if next_hop is None or next_hop not in hop_filter:
                continue
            rel_ms = (ts_ns - base_ns) / 1e6
            series[hop_to_label[next_hop]].append((rel_ms, qbytes / 1000.0))

    return {k: sorted(v) for k, v in series.items()}


def queue_paths(series, start_ms, end_ms, step_ms, smooth_bins):
    grid = np.arange(start_ms, end_ms + step_ms * 0.5, step_ms)
    paths = []
    for path_label in sorted(series.keys(), key=lambda s: int(s.split()[-1])):
        y = resample_step(series[path_label], grid)
        paths.append((path_label, moving_average(y, smooth_bins)))
    return grid, paths


def parse_ooo(path, receiver_nodes, base_ns):
    node_filter = set(receiver_nodes)
    per_node_qp = defaultdict(dict)
    samples = []

    with open(path, "r", errors="ignore") as f:
        for line in f:
            match = OOO_RE.match(line)
            if not match:
                continue
            ts_ns = int(match.group(1))
            node = int(match.group(2))
            if node_filter and node not in node_filter:
                continue

            qp_key = (
                match.group(3).strip(),
                int(match.group(4)),
                int(match.group(5)),
                match.group(6).strip(),
                int(match.group(7)),
            )
            degree = int(match.group(8))
            per_node_qp[node][qp_key] = degree
            nic_totals = [sum(qps.values()) for qps in per_node_qp.values()]
            if nic_totals:
                samples.append(((ts_ns - base_ns) / 1e6, max(nic_totals)))

    return samples


def ooo_points(samples, start_ms, end_ms, max_points):
    points = [(t, v) for t, v in samples if start_ms <= t <= end_ms]
    if max_points <= 0 or len(points) <= max_points:
        return points

    buckets = max(1, max_points // 2)
    step = len(points) / buckets
    keep = {0, len(points) - 1}
    for bucket in range(buckets):
        lo = int(round(bucket * step))
        hi = int(round((bucket + 1) * step))
        chunk = points[lo:hi]
        if not chunk:
            continue
        values = [p[1] for p in chunk]
        keep.add(lo + int(np.argmin(values)))
        keep.add(lo + int(np.argmax(values)))
    return [points[i] for i in sorted(keep)]


def style_axis(ax):
    ax.spines["top"].set_visible(False)
    ax.spines["right"].set_visible(False)
    ax.tick_params(direction="out", length=2.2, width=0.62, pad=1.2)
    ax.grid(axis="y")
    ax.margins(x=0)


def queue_window_ymax(series, start_ms, end_ms, step_ms, smooth_bins):
    _x, paths = queue_paths(series, start_ms, end_ms, step_ms, smooth_bins)
    ymax = 0.0
    for _path_label, y in paths:
        if len(y):
            ymax = max(ymax, float(np.max(y)))
    return ymax


def queue_step_ms(algo_key, row_label, default_step_ms):
    if algo_key == "ideal" and row_label == "Startup":
        return 0.010
    return default_step_ms


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--result-dir", default=DEFAULT_RESULT_DIR)
    parser.add_argument("--output-dir", default=None)
    parser.add_argument("--base-ns", type=int, default=2020000000)
    parser.add_argument("--queue-node", type=int, default=0)
    parser.add_argument("--qindex", type=int, default=3)
    parser.add_argument("--next-hops", nargs="+", type=int, default=[2, 3, 4, 5])
    parser.add_argument("--receiver-nodes", nargs="+", type=int, default=[10, 11, 12, 13])
    parser.add_argument("--max-ooo-points", type=int, default=700)
    args = parser.parse_args()

    output_dir = args.output_dir or os.path.join(args.result_dir, "paper_ooo_figures")
    os.makedirs(output_dir, exist_ok=True)

    queue_data = {}
    ooo_data = {}
    for key, label, log_name, _color, _algo_linestyle in QUEUE_ALGOS:
        log_path = os.path.join(args.result_dir, log_name)
        if not os.path.exists(log_path):
            raise SystemExit(f"[error] missing log: {log_path}")
        queue_data[key] = parse_path_queues(
            log_path, args.queue_node, args.qindex, args.next_hops, args.base_ns
        )
        ooo_data[key] = parse_ooo(log_path, args.receiver_nodes, args.base_ns)
        print(
            f"{label}: {sum(len(v) for v in queue_data[key].values())} queue samples, "
            f"{len(ooo_data[key])} OOO samples"
        )

    fig, axes = plt.subplots(
        2, 4, figsize=(7.16, 2.48),
        gridspec_kw={"width_ratios": [1.0, 1.0, 1.0, 1.18],
                     "hspace": 0.42, "wspace": 0.40},
    )
    fig.subplots_adjust(left=0.075, right=0.992, bottom=0.17, top=0.82)

    queue_ylim = {}
    for row_idx, (row_label, start_ms, end_ms, step_ms, _smooth_bins) in enumerate(WINDOWS):
        row_peaks = {}
        for key, _label, _log_name, _color, _algo_linestyle in QUEUE_ALGOS:
            q_step_ms = queue_step_ms(key, row_label, step_ms)
            row_peaks[key] = queue_window_ymax(
                queue_data[key], start_ms, end_ms, q_step_ms, QUEUE_SMOOTH_BINS
            )
        shared_high = max(row_peaks["mprdma"], row_peaks["falcon"])
        queue_ylim[(row_idx, "mprdma")] = max(1.0, shared_high * 1.10)
        queue_ylim[(row_idx, "falcon")] = max(1.0, shared_high * 1.10)
        queue_ylim[(row_idx, "ideal")] = max(1.0, row_peaks["ideal"] * 1.10)

    path_handles = []
    ooo_handles = []
    for row_idx, (row_label, start_ms, end_ms, step_ms, _smooth_bins) in enumerate(WINDOWS):
        for col_idx, (key, label, _log_name, _color, _algo_linestyle) in enumerate(QUEUE_ALGOS):
            ax = axes[row_idx][col_idx]
            q_step_ms = queue_step_ms(key, row_label, step_ms)
            x, paths = queue_paths(
                queue_data[key], start_ms, end_ms, q_step_ms, QUEUE_SMOOTH_BINS
            )
            ymax = 0.0
            for path_idx, (_path_label, y) in enumerate(paths):
                legend_label, path_color, linestyle = PATH_STYLE[path_idx % len(PATH_STYLE)]
                line_alpha = 0.78 if row_label == "Convergence" else 0.92
                line_width = 0.88 if row_label == "Convergence" else 1.08
                line, = ax.plot(
                    x, y, color=path_color, linestyle=linestyle,
                    alpha=line_alpha, linewidth=line_width,
                    label=legend_label, solid_capstyle="round",
                )
                ymax = max(ymax, float(np.max(y)) if len(y) else 0.0)
                if row_idx == 0 and col_idx == 0:
                    path_handles.append(line)
            ax.set_xlim(start_ms, end_ms)
            ax.set_ylim(0, queue_ylim[(row_idx, key)])
            if row_idx == 0:
                ax.set_title(label, pad=2.0)
            if col_idx == 0:
                ax.set_ylabel("Queue (KB)", labelpad=0.6)
            if row_idx == 1:
                ax.set_xlabel("Time (ms)", labelpad=0.5)
            style_axis(ax)

        ax = axes[row_idx][3]
        for key, label, _log_name, color, algo_linestyle in OOO_ALGOS:
            points = ooo_points(ooo_data[key], start_ms, end_ms, args.max_ooo_points)
            if not points:
                continue
            xs, ys = zip(*points)
            line, = ax.plot(
                xs, ys, color=color, linestyle=algo_linestyle,
                label=label, solid_capstyle="round",
            )
            if row_idx == 0:
                ooo_handles.append(line)
        ax.set_xlim(start_ms, end_ms)
        ax.set_ylim(bottom=-6)
        if row_idx == 0:
            ax.set_title("OOD", pad=2.0)
        ax.set_ylabel("OOD (pkts)", labelpad=0.6)
        if row_idx == 1:
            ax.set_xlabel("Time (ms)", labelpad=0.5)
        style_axis(ax)

    row_centers = [
        (axes[row][0].get_position().y0 + axes[row][0].get_position().y1) / 2.0
        for row in range(2)
    ]
    fig.text(0.014, row_centers[0], "Convergence", rotation=90,
             ha="center", va="center", fontsize=7.2, fontweight="bold")
    fig.text(0.014, row_centers[1], "Startup", rotation=90,
             ha="center", va="center", fontsize=7.2, fontweight="bold")

    queue_legend_x = (
        axes[0][0].get_position().x0 + axes[0][2].get_position().x1
    ) / 2.0
    ood_legend_x = (
        axes[0][3].get_position().x0 + axes[0][3].get_position().x1
    ) / 2.0

    if path_handles:
        fig.legend(
            handles=path_handles,
            labels=[h.get_label() for h in path_handles],
            loc="upper center",
            bbox_to_anchor=(queue_legend_x, 0.988),
            ncol=4,
            frameon=False,
            handlelength=1.7,
            columnspacing=0.7,
        )
    fig.legend(
        handles=ooo_handles,
        labels=[h.get_label() for h in ooo_handles],
        loc="upper center",
        bbox_to_anchor=(ood_legend_x, 0.988),
        ncol=3,
        frameon=False,
        handlelength=1.6,
        columnspacing=0.65,
    )

    out_prefix = os.path.join(output_dir, "paper_16to4_wide_queue_ooo")
    fig.savefig(f"{out_prefix}.pdf")
    fig.savefig(f"{out_prefix}.png")
    plt.close(fig)
    print(f"saved {out_prefix}.pdf and .png")


if __name__ == "__main__":
    main()
