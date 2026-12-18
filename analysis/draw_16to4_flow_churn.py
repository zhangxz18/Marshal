#!/usr/bin/env python3
"""Draw the bottleneck response to a temporary fixed-rate single-path flow."""

import argparse
import csv
import os
import re
from pathlib import Path

os.environ.setdefault("MPLCONFIGDIR", "/tmp/fap-matplotlib")

import matplotlib.pyplot as plt
import numpy as np


PATH_MAP_RE = re.compile(
    r"^\[PATH_MAP\]\s+(\d+)\s+Node(\d+)\s+flow=(\d+)->(\d+)\s+"
    r"path=(\d+)\s+outPort=(\d+)\s+nextHop=(\d+)"
)
QUEUE_RE = re.compile(
    r"^\[PrintQueue\]\s+(\d+)\s+Node(\d+)\s+EgressPort(\d+)\s+"
    r"NextHop(\d+)\s+Qindex(\d+)\s+QueueSize:\s+(\d+)"
)
UTIL_DATA_RE = re.compile(
    r"^\[PRINT_UTIL_DATA\]\s+(\d+)\s+Node(\d+)\s+Port(\d+)\s+"
    r"util\s+([0-9.eE+-]+)"
)


def parse_log(path, cross_src, cross_dst, start_ns, end_ns):
    lines = Path(path).read_text(errors="ignore").splitlines()
    target_port = None
    target_next_hop = None
    for line in lines:
        match = PATH_MAP_RE.match(line)
        if not match:
            continue
        _, node, src, dst, path_id, port, next_hop = map(int, match.groups())
        if node == 0 and src == cross_src and dst == cross_dst and path_id == 0:
            target_port = port
            target_next_hop = next_hop
            break
    if target_port is None:
        raise ValueError(f"no path mapping for flow {cross_src}->{cross_dst} in {path}")

    queue = []
    util = []
    for line in lines:
        match = QUEUE_RE.match(line)
        if match:
            ts, node, port, next_hop, qindex, size = map(int, match.groups())
            if (start_ns <= ts <= end_ns and node == 0 and
                    port == target_port and next_hop == target_next_hop and
                    qindex == 3):
                queue.append(((ts - start_ns) / 1e6, size / 1000.0))
            continue
        match = UTIL_DATA_RE.match(line)
        if match:
            ts, node, port = map(int, match.groups()[:3])
            value = float(match.group(4))
            if start_ns <= ts <= end_ns and node == 0 and port == target_port:
                util.append(((ts - start_ns) / 1e6, min(value, 100.0)))

    if not queue:
        raise ValueError(
            f"no periodic queue samples for Node0->{target_next_hop} in {path}"
        )
    if not util:
        raise ValueError(f"no data-utilization samples for port {target_port} in {path}")
    return target_port, target_next_hop, queue, util


def moving_average(values, width=5):
    if len(values) < width:
        return np.asarray(values)
    kernel = np.ones(width) / width
    left = width // 2
    right = width - 1 - left
    padded = np.pad(np.asarray(values), (left, right), mode="edge")
    return np.convolve(padded, kernel, mode="valid")


def interval_mean(series, begin_ms, end_ms):
    values = [value for time_ms, value in series if begin_ms <= time_ms < end_ms]
    return float(np.mean(values)) if values else float("nan")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--result-dir",
        default="simulation/mix/MultipathTest/16to4_4eq_path_flow_churn/result",
    )
    parser.add_argument("--algorithms", nargs="+", default=["marshal", "falcon"])
    parser.add_argument("--cross-src", type=int, default=29)
    parser.add_argument("--cross-dst", type=int, default=14)
    parser.add_argument("--start-ns", type=int, default=2_050_000_000)
    parser.add_argument("--cross-start-ms", type=float, default=5.0)
    parser.add_argument("--cross-stop-ms", type=float, default=7.0)
    parser.add_argument("--plot-start-ms", type=float, default=4.0)
    parser.add_argument("--end-ms", type=float, default=10.0)
    parser.add_argument("--output-base", default=None)
    args = parser.parse_args()

    result_dir = Path(args.result_dir)
    output_base = (
        Path(args.output_base)
        if args.output_base
        else result_dir / "flow_churn_queue_util"
    )
    end_ns = args.start_ns + int(args.end_ms * 1e6)
    colors = {"marshal": "#0072B2", "falcon": "#D55E00"}
    labels = {"marshal": "Marshal", "falcon": "Falcon"}
    parsed = {}
    target = None

    for algorithm in args.algorithms:
        log_path = result_dir / f"log_{algorithm}.txt"
        port, next_hop, queue, util = parse_log(
            log_path, args.cross_src, args.cross_dst, args.start_ns, end_ns
        )
        if target is None:
            target = (port, next_hop)
        elif target != (port, next_hop):
            raise ValueError(
                f"cross flow maps differently: expected {target}, got {(port, next_hop)}"
            )
        parsed[algorithm] = (queue, util)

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
        2, 1, figsize=(3.45, 3.25), sharex=True, constrained_layout=True
    )
    for algorithm, (queue, util) in parsed.items():
        color = colors.get(algorithm)
        label = labels.get(algorithm, algorithm)
        plot_queue = [item for item in queue if item[0] >= args.plot_start_ms]
        plot_util = [item for item in util if item[0] >= args.plot_start_ms]
        qx, qy = zip(*plot_queue)
        ux, uy = zip(*plot_util)
        ax_queue.plot(qx, qy, color=color, linewidth=1.15, label=label)
        ax_util.plot(
            ux, moving_average(uy), color=color, linewidth=1.15, label=label
        )

    for axis in (ax_queue, ax_util):
        axis.axvspan(
            args.cross_start_ms,
            args.cross_stop_ms,
            color="#999999",
            alpha=0.12,
            linewidth=0,
        )
        axis.axvline(args.cross_start_ms, color="#555555", linestyle="--", linewidth=0.7)
        axis.axvline(args.cross_stop_ms, color="#555555", linestyle="--", linewidth=0.7)
        axis.grid(True, color="#dddddd", linewidth=0.5)
        axis.set_xlim(args.plot_start_ms, args.end_ms)

    ax_queue.set_ylabel("Queue (KB)")
    ax_queue.legend(frameon=False, ncol=2, loc="upper right")
    ax_util.set_ylabel("Data utilization (%)")
    ax_util.set_ylim(0, 105)
    ax_util.set_xlabel("Time since foreground start (ms)")
    fig.savefig(output_base.with_suffix(".pdf"), bbox_inches="tight")
    fig.savefig(output_base.with_suffix(".png"), dpi=300, bbox_inches="tight")

    port, next_hop = target
    print(f"target bottleneck: Node0 port {port} -> Node{next_hop}")
    for algorithm, (_, util) in parsed.items():
        before = interval_mean(util, args.cross_start_ms - 1.0, args.cross_start_ms)
        during = interval_mean(util, args.cross_stop_ms - 1.0, args.cross_stop_ms)
        after = interval_mean(util, args.cross_stop_ms, args.cross_stop_ms + 1.0)
        print(
            f"{algorithm}: data utilization before={before:.2f}% "
            f"during={during:.2f}% after={after:.2f}%"
        )
    print(output_base.with_suffix(".csv"))
    print(output_base.with_suffix(".pdf"))
    print(output_base.with_suffix(".png"))


if __name__ == "__main__":
    main()
