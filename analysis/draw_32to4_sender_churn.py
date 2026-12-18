#!/usr/bin/env python3
"""Draw aggregate core queue and utilization during 8-to-64-to-8 flow churn."""

import argparse
import csv
import os
import re
from pathlib import Path

os.environ.setdefault("MPLCONFIGDIR", "/tmp/fap-matplotlib")

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
from matplotlib.ticker import MultipleLocator


QUEUE_RE = re.compile(
    r"^\[PrintQueue\]\s+(\d+)\s+Node(\d+)\s+EgressPort(\d+)\s+"
    r"NextHop(\d+)\s+Qindex(\d+)\s+QueueSize:\s+(\d+)"
)
UTIL_RE = re.compile(
    r"^\[PRINT_UTIL_DATA\]\s+(\d+)\s+Node(\d+)\s+Port(\d+)\s+"
    r"util\s+([0-9.eE+-]+)"
)
PRU_TRIGGER_RE = re.compile(r"^\[PRU_TRIGGER\]\s+(\d+)\s+Node(\d+)\s+")

ALGORITHMS = (
    ("marshal", "Marshal", "#F58518"),
    ("falcon", "Falcon", "#4C78A8"),
)


def moving_average(values, width=5):
    values = np.asarray(values, dtype=float)
    if len(values) < width:
        return values
    left = width // 2
    right = width - 1 - left
    padded = np.pad(values, (left, right), mode="edge")
    return np.convolve(padded, np.ones(width) / width, mode="valid")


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
                    queue.append(((ts - start_ns) / 1e6, size / 1_000_000.0))
                continue
            match = UTIL_RE.match(line)
            if match:
                ts, node, port = map(int, match.groups()[:3])
                if (
                    start_ns <= ts <= end_ns
                    and node == target_node
                    and port == target_port
                ):
                    util.append(((ts - start_ns) / 1e6, min(float(match.group(4)), 100.0)))
    if not queue or not util:
        raise ValueError(f"missing queue/utilization samples in {path}")
    return queue, util


def first_pru_after(path, threshold_ns, start_ns, end_ns, allowed_nodes):
    with Path(path).open(errors="ignore") as handle:
        for line in handle:
            match = PRU_TRIGGER_RE.match(line)
            if match:
                timestamp_ns = int(match.group(1))
                node = int(match.group(2))
                if (
                    node in allowed_nodes
                    and threshold_ns <= timestamp_ns <= end_ns
                ):
                    return (timestamp_ns - start_ns) / 1e6
    raise ValueError(f"no PRU trigger after {threshold_ns} ns in {path}")


def interval_mean(series, begin_ms, end_ms):
    values = [value for time_ms, value in series if begin_ms <= time_ms < end_ms]
    return float(np.mean(values)) if values else float("nan")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--result-dir",
        default="simulation/mix/MultipathTest/32to4_4eq_path_sender_churn/result",
    )
    parser.add_argument("--start-ns", type=int, default=2_050_000_000)
    parser.add_argument("--target-node", type=int, default=0)
    parser.add_argument("--target-port", type=int, default=2)
    parser.add_argument("--target-next-hop", type=int, default=3)
    parser.add_argument("--log-suffix", default="")
    parser.add_argument("--transient-flows", type=int, default=56)
    parser.add_argument(
        "--pru-nodes",
        nargs="+",
        type=int,
        default=[6, 7, 8, 9, 17, 20, 23, 26],
    )
    parser.add_argument("--join-ms", type=float, default=5.0)
    parser.add_argument("--leave-ms", type=float, default=7.0)
    parser.add_argument("--plot-start-ms", type=float, default=4.0)
    parser.add_argument("--end-ms", type=float, default=8.0)
    parser.add_argument("--output-base", default=None)
    args = parser.parse_args()

    result_dir = Path(args.result_dir)
    output_base = (
        Path(args.output_base)
        if args.output_base
        else result_dir / "sender_churn_queue_util"
    )
    end_ns = args.start_ns + int(args.end_ms * 1e6)
    parsed = {}
    for key, label, color in ALGORITHMS:
        queue, util = parse_log(
            result_dir / f"log_{key}{args.log_suffix}.txt",
            args.target_node,
            args.target_port,
            args.target_next_hop,
            args.start_ns,
            end_ns,
        )
        parsed[key] = {"label": label, "color": color, "queue": queue, "util": util}

    marshal_pru_ms = first_pru_after(
        result_dir / f"log_marshal{args.log_suffix}.txt",
        args.start_ns + int(args.leave_ms * 1e6),
        args.start_ns,
        end_ns,
        set(args.pru_nodes),
    )

    output_base.parent.mkdir(parents=True, exist_ok=True)
    with output_base.with_suffix(".csv").open("w", newline="") as handle:
        writer = csv.writer(handle)
        writer.writerow(["algorithm", "metric", "time_ms", "value"])
        for key, payload in parsed.items():
            for time_ms, value in payload["queue"]:
                writer.writerow([key, "queue_mb", f"{time_ms:.6f}", f"{value:.6f}"])
            for time_ms, value in payload["util"]:
                writer.writerow([key, "mean_core_util_pct", f"{time_ms:.6f}", f"{value:.6f}"])

    plt.rcParams.update(
        {
            "font.size": 8.5,
            "font.family": "sans-serif",
            "axes.labelsize": 9.5,
            "axes.linewidth": 0.8,
            "xtick.labelsize": 8.5,
            "ytick.labelsize": 8.5,
            "legend.fontsize": 8.0,
            "pdf.fonttype": 42,
            "ps.fonttype": 42,
        }
    )
    fig, (ax_queue, ax_util) = plt.subplots(
        2, 1, figsize=(3.45, 2.55), sharex=True,
        gridspec_kw={"hspace": 0.14},
    )
    join_x = args.join_ms - args.plot_start_ms
    leave_x = args.leave_ms - args.plot_start_ms
    plot_end_x = args.end_ms - args.plot_start_ms
    plotted_util = {}
    for key, payload in parsed.items():
        qx, qy = zip(*[
            (t - args.plot_start_ms, v)
            for t, v in payload["queue"]
            if t >= args.plot_start_ms
        ])
        ux, uy = zip(*[
            (t - args.plot_start_ms, v)
            for t, v in payload["util"]
            if t >= args.plot_start_ms
        ])
        zorder = 3 if key == "marshal" else 2
        ax_queue.plot(qx, qy, color=payload["color"], linewidth=1.15,
                      label=payload["label"], zorder=zorder)
        smoothed = moving_average(uy)
        ax_util.plot(ux, smoothed, color=payload["color"], linewidth=1.15,
                     zorder=zorder)
        plotted_util[key] = (np.asarray(ux), smoothed)

    for axis in (ax_queue, ax_util):
        axis.axvspan(join_x, leave_x, color="#999999", alpha=0.12, linewidth=0)
        axis.axvline(join_x, color="#555555", linestyle="--", linewidth=0.7)
        axis.axvline(leave_x, color="#555555", linestyle="--", linewidth=0.7)
        axis.grid(True, color="#dddddd", linewidth=0.5)
        axis.set_xlim(0, plot_end_x)
    ax_queue.text(
        join_x - 0.03,
        0.52,
        f"{args.transient_flows} flows join",
        transform=ax_queue.get_xaxis_transform(), ha="right", va="center",
        color="#444444", fontsize=7.8,
    )
    ax_queue.text(
        leave_x - 0.08,
        0.52,
        f"{args.transient_flows} flows leave",
        transform=ax_queue.get_xaxis_transform(), ha="right", va="center",
        color="#444444", fontsize=7.8,
    )

    marshal_x, marshal_y = plotted_util["marshal"]
    marshal_pru_x = marshal_pru_ms - args.plot_start_ms
    pru_index = int(np.argmin(np.abs(marshal_x - marshal_pru_x)))
    pru_point = (marshal_x[pru_index], marshal_y[pru_index])
    ax_util.annotate(
        "Probing\ntriggers",
        xy=pru_point,
        xytext=(plot_end_x - 0.33, 18),
        ha="center",
        va="bottom",
        fontsize=7.8,
        color="#333333",
        arrowprops={
            "arrowstyle": "-|>",
            "color": "#333333",
            "linewidth": 0.7,
            "connectionstyle": "arc3,rad=0.04",
            "shrinkB": 0,
        },
        zorder=5,
    )
    ax_queue.set_ylabel("Queue (MB)")
    ax_queue.set_ylim(-0.05, 1.65)
    ax_queue.set_yticks([0, 0.5, 1.0, 1.5])
    ax_util.set_ylim(0, 105)
    ax_util.set_ylabel("Utilization (%)")
    ax_util.set_xlabel("Time (ms)")
    ax_util.xaxis.set_major_locator(MultipleLocator(1.0))
    handles, labels = ax_queue.get_legend_handles_labels()
    fig.legend(
        handles, labels, frameon=False, ncol=2, loc="upper center",
        bbox_to_anchor=(0.5, 0.985), handlelength=2.0, columnspacing=1.0,
    )
    fig.subplots_adjust(
        left=0.17, right=0.985, bottom=0.18, top=0.84, hspace=0.14,
    )
    fig.savefig(output_base.with_suffix(".pdf"))
    fig.savefig(output_base.with_suffix(".png"), dpi=300)
    plt.close(fig)

    for key, payload in parsed.items():
        queue = payload["queue"]
        util = payload["util"]
        print(
            f"{payload['label']}: "
            f"queue before/during/after="
            f"{interval_mean(queue, 4.0, 5.0):.3f}/"
            f"{interval_mean(queue, 6.0, 7.0):.3f}/"
            f"{interval_mean(queue, 7.0, 8.0):.3f} MB; "
            f"util before/during/after="
            f"{interval_mean(util, 4.0, 5.0):.2f}/"
            f"{interval_mean(util, 6.0, 7.0):.2f}/"
            f"{interval_mean(util, 7.0, 8.0):.2f}%"
        )
    print(output_base.with_suffix(".csv"))
    print(output_base.with_suffix(".pdf"))
    print(output_base.with_suffix(".png"))


if __name__ == "__main__":
    main()
