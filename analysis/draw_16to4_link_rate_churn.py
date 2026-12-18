#!/usr/bin/env python3
"""Draw queue and utilization during a temporary bottleneck-rate reduction."""

import argparse
import csv
import os
import re
from pathlib import Path

os.environ.setdefault("MPLCONFIGDIR", "/tmp/fap-matplotlib")

import matplotlib.pyplot as plt
import numpy as np
from matplotlib.ticker import MultipleLocator

from draw_16to4_flow_churn import (
    QUEUE_RE,
    UTIL_DATA_RE,
    interval_mean,
    moving_average,
)


PRU_TRIGGER_RE = re.compile(r"^\[PRU_TRIGGER\]\s+(\d+)\s+")


def parse_log(path, target_node, target_port, target_next_hop, start_ns, end_ns):
    queue = []
    util = []
    with Path(path).open(errors="ignore") as handle:
        for line in handle:
            match = QUEUE_RE.match(line)
            if match:
                ts, node, port, next_hop, qindex, size = map(int, match.groups())
                if (
                    start_ns <= ts <= end_ns
                    and node == target_node
                    and port == target_port
                    and next_hop == target_next_hop
                    and qindex == 3
                ):
                    queue.append(((ts - start_ns) / 1e6, size / 1000.0))
                continue
            match = UTIL_DATA_RE.match(line)
            if match:
                ts, node, port = map(int, match.groups()[:3])
                value = float(match.group(4))
                if (
                    start_ns <= ts <= end_ns
                    and node == target_node
                    and port == target_port
                ):
                    util.append(((ts - start_ns) / 1e6, min(value, 100.0)))

    if not queue:
        raise ValueError(
            f"no queue samples for Node{target_node} port {target_port} in {path}"
        )
    if not util:
        raise ValueError(
            f"no utilization samples for Node{target_node} port {target_port} in {path}"
        )
    return queue, util


def first_pru_after(path, restore_ns, start_ns, end_ns):
    with Path(path).open(errors="ignore") as handle:
        for line in handle:
            match = PRU_TRIGGER_RE.match(line)
            if match:
                timestamp_ns = int(match.group(1))
                if restore_ns <= timestamp_ns <= end_ns:
                    return (timestamp_ns - start_ns) / 1e6
    raise ValueError(f"no PRU trigger after rate restoration in {path}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--result-dir",
        default="simulation/mix/MultipathTest/16to4_4eq_path_link_rate_churn/result",
    )
    parser.add_argument("--algorithms", nargs="+", default=["marshal", "falcon"])
    parser.add_argument("--target-node", type=int, default=0)
    parser.add_argument("--target-port", type=int, default=2)
    parser.add_argument("--target-next-hop", type=int, default=3)
    parser.add_argument("--start-ns", type=int, default=2_050_000_000)
    parser.add_argument("--rate-drop-ms", type=float, default=5.0)
    parser.add_argument("--rate-restore-ms", type=float, default=7.0)
    parser.add_argument("--plot-start-ms", type=float, default=4.5)
    parser.add_argument("--end-ms", type=float, default=8.0)
    parser.add_argument("--output-base", default=None)
    args = parser.parse_args()

    result_dir = Path(args.result_dir)
    output_base = (
        Path(args.output_base)
        if args.output_base
        else result_dir / "link_rate_churn_queue_util"
    )
    end_ns = args.start_ns + int(args.end_ms * 1e6)
    colors = {"marshal": "#F58518", "falcon": "#4C78A8"}
    line_zorders = {"marshal": 3, "falcon": 2}
    labels = {"marshal": "Marshal", "falcon": "Falcon"}
    parsed = {}

    for algorithm in args.algorithms:
        parsed[algorithm] = parse_log(
            result_dir / f"log_{algorithm}.txt",
            args.target_node,
            args.target_port,
            args.target_next_hop,
            args.start_ns,
            end_ns,
        )

    marshal_pru_ms = first_pru_after(
        result_dir / "log_marshal.txt",
        args.start_ns + int(args.rate_restore_ms * 1e6),
        args.start_ns,
        end_ns,
    )

    output_base.parent.mkdir(parents=True, exist_ok=True)
    with output_base.with_suffix(".csv").open("w", newline="") as handle:
        writer = csv.writer(handle)
        writer.writerow(["algorithm", "metric", "time_ms", "value"])
        for algorithm, (queue, util) in parsed.items():
            for time_ms, value in queue:
                writer.writerow([algorithm, "queue_kb", f"{time_ms:.6f}", f"{value:.6f}"])
            for time_ms, value in util:
                writer.writerow(
                    [algorithm, "data_util_pct", f"{time_ms:.6f}", f"{value:.6f}"]
                )

    plt.rcParams.update(
        {
            "font.size": 8,
            "font.family": "sans-serif",
            "axes.labelsize": 9,
            "axes.linewidth": 0.8,
            "xtick.labelsize": 8,
            "ytick.labelsize": 8,
            "legend.fontsize": 8,
            "pdf.fonttype": 42,
            "ps.fonttype": 42,
        }
    )
    fig, (ax_queue, ax_util) = plt.subplots(
        2, 1, figsize=(3.45, 2.55), sharex=True, constrained_layout=True
    )
    plotted_util = {}
    rate_drop_x = args.rate_drop_ms - args.plot_start_ms
    rate_restore_x = args.rate_restore_ms - args.plot_start_ms
    plot_end_x = args.end_ms - args.plot_start_ms
    for algorithm, (queue, util) in parsed.items():
        color = colors.get(algorithm)
        label = labels.get(algorithm, algorithm)
        plot_queue = [
            (time_ms - args.plot_start_ms, value)
            for time_ms, value in queue
            if time_ms >= args.plot_start_ms
        ]
        plot_util = [
            (time_ms - args.plot_start_ms, value)
            for time_ms, value in util
            if time_ms >= args.plot_start_ms
        ]
        qx, qy = zip(*plot_queue)
        ux, uy = zip(*plot_util)
        zorder = line_zorders.get(algorithm, 2)
        ax_queue.plot(
            qx, qy, color=color, linewidth=1.15, label=label, zorder=zorder
        )
        smoothed = moving_average(uy)
        ax_util.plot(ux, smoothed, color=color, linewidth=1.15, zorder=zorder)
        plotted_util[algorithm] = (np.asarray(ux), smoothed)

    for axis in (ax_queue, ax_util):
        axis.axvspan(
            rate_drop_x,
            rate_restore_x,
            color="#999999",
            alpha=0.12,
            linewidth=0,
        )
        axis.axvline(rate_drop_x, color="#555555", linestyle="--", linewidth=0.7)
        axis.axvline(
            rate_restore_x, color="#555555", linestyle="--", linewidth=0.7
        )
        axis.grid(True, color="#dddddd", linewidth=0.5)
        axis.set_xlim(0, plot_end_x)

    ax_util.xaxis.set_major_locator(MultipleLocator(1.0))
    ax_queue.text(
        (rate_drop_x + rate_restore_x) / 2,
        0.63,
        "Bandwidth reduced\nto 1/4",
        ha="center",
        va="center",
        color="#444444",
        fontsize=7,
        linespacing=0.95,
        transform=ax_queue.get_xaxis_transform(),
    )

    marshal_x, marshal_y = plotted_util["marshal"]
    marshal_pru_x = marshal_pru_ms - args.plot_start_ms
    pru_index = int(np.argmin(np.abs(marshal_x - marshal_pru_x)))
    pru_point = (marshal_x[pru_index], marshal_y[pru_index])
    ax_util.annotate(
        "Probing\ntriggers",
        xy=pru_point,
        xytext=(plot_end_x - 0.24, 5),
        ha="center",
        va="bottom",
        fontsize=7,
        color="#333333",
        arrowprops={
            "arrowstyle": "-|>",
            "color": "#333333",
            "linewidth": 0.7,
            "connectionstyle": "arc3,rad=0.08",
            "shrinkB": 0,
        },
        zorder=5,
    )

    ax_queue.set_ylabel("Queue (KB)")
    ax_queue.legend(frameon=False, ncol=2, loc="upper right")
    ax_util.set_ylabel("Utilization (%)")
    ax_util.set_ylim(0, 105)
    ax_util.set_xlabel("Time (ms)")
    fig.savefig(output_base.with_suffix(".pdf"), bbox_inches="tight")
    fig.savefig(output_base.with_suffix(".png"), dpi=300, bbox_inches="tight")

    print(
        f"target bottleneck: Node{args.target_node} port {args.target_port} "
        f"-> Node{args.target_next_hop}"
    )
    print(f"marshal first PRU after restoration: {marshal_pru_ms:.6f} ms")
    for algorithm, (_, util) in parsed.items():
        before = interval_mean(util, args.rate_drop_ms - 1.0, args.rate_drop_ms)
        during = interval_mean(util, args.rate_restore_ms - 1.0, args.rate_restore_ms)
        after = interval_mean(util, args.rate_restore_ms, args.rate_restore_ms + 1.0)
        print(
            f"{algorithm}: data utilization before={before:.2f}% "
            f"during={during:.2f}% after={after:.2f}%"
        )
    print(output_base.with_suffix(".csv"))
    print(output_base.with_suffix(".pdf"))
    print(output_base.with_suffix(".png"))


if __name__ == "__main__":
    main()
