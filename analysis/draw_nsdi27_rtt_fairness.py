#!/usr/bin/env python3
"""Draw per-flow throughput under unequal RTTs for the six paper schemes."""

from __future__ import annotations

import argparse
import os
import re
from pathlib import Path

os.environ.setdefault("MPLCONFIGDIR", "/tmp/matplotlib")

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np


REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_INPUT = REPO_ROOT / "simulation/mix/mpeval_nsdi27_rtt_fairness"
DEFAULT_EXPERIMENT = "h250_incast_rtt_fairness_os1_s1"
REVERSE_EXPERIMENT = "h250_incast_rtt_fairness_reverse_os1_s1"
DEPARTURES_EXPERIMENT = "h250_incast_rtt_fairness_departures_os1_s1"
REVERSE_DEPARTURES_EXPERIMENT = (
    "h250_incast_rtt_fairness_reverse_departures_os1_s1"
)
ALGORITHMS = [
    ("marshal", "Marshal"),
    ("ecmp", "ECMP"),
    ("mprdma", "MP-RDMA"),
    ("falcon", "Falcon"),
    ("nscc", "UET"),
    ("adaptive", "AR"),
]
FLOWS = [
    (1, "Same ToR", "#F58518", "-"),
    (5, "Via spine", "#4C78A8", "--"),
    (25, "Via core", "#54A24B", "-."),
]
START_NS = 2_000_000_000
END_MS = 80.0
SMOOTH_SAMPLES = 25  # 0.5 ms at the simulator's 20-us output interval.
TPUT_RE = re.compile(
    r"^\[PRINT_THROUGHPUT\]\s+(\d+)\s+Node(\d+)\s+QP\s+.*?"
    r"throughput\s+([0-9.eE+-]+)\s+Gbps$"
)


def read_log(path: Path, end_ms: float) -> dict[int, tuple[np.ndarray, np.ndarray]]:
    samples: dict[int, list[tuple[float, float]]] = {node: [] for node, *_ in FLOWS}
    text = path.read_text(errors="replace")
    if "Duration:" not in text:
        raise RuntimeError(f"simulation did not finish normally: {path}")
    for line in text.splitlines():
        match = TPUT_RE.match(line)
        if not match:
            continue
        timestamp, node, throughput = match.groups()
        node_id = int(node)
        if node_id in samples:
            time_ms = (int(timestamp) - START_NS) / 1e6
            if 0 <= time_ms <= end_ms:
                samples[node_id].append((time_ms, float(throughput)))

    result = {}
    for node, values in samples.items():
        if not values:
            raise RuntimeError(f"missing throughput samples for Node{node} in {path}")
        array = np.asarray(values, dtype=float)
        result[node] = (array[:, 0], array[:, 1])
    return result


def moving_average(values: np.ndarray, window: int) -> np.ndarray:
    if len(values) < window:
        return values.copy()
    cumulative = np.cumsum(np.insert(values, 0, 0.0))
    averaged = (cumulative[window:] - cumulative[:-window]) / window
    left = window // 2
    right = len(values) - len(averaged) - left
    return np.pad(averaged, (left, right), mode="edge")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", type=Path, default=DEFAULT_INPUT)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--reverse", action="store_true")
    parser.add_argument("--with-departures", action="store_true")
    parser.add_argument(
        "--interval-ms",
        type=float,
        default=10.0,
        help="gap between consecutive join/leave events (default: 10 ms)",
    )
    args = parser.parse_args()
    if args.interval_ms <= 0:
        parser.error("--interval-ms must be positive")

    if args.reverse:
        experiment = (
            REVERSE_DEPARTURES_EXPERIMENT
            if args.with_departures
            else REVERSE_EXPERIMENT
        )
    else:
        experiment = DEPARTURES_EXPERIMENT if args.with_departures else DEFAULT_EXPERIMENT
    end_ms = 5.0 * args.interval_ms if args.with_departures else END_MS
    event_times = tuple(args.interval_ms * index for index in range(1, 6))
    result_dir = args.input / experiment / "result"
    figure_dir = args.input / "figures"
    figure_dir.mkdir(parents=True, exist_ok=True)
    if args.with_departures:
        default_name = (
            "nsdi27_rtt_fairness_reverse_departures_throughput.pdf"
            if args.reverse
            else "nsdi27_rtt_fairness_departures_throughput.pdf"
        )
    else:
        default_name = (
            "nsdi27_rtt_fairness_reverse_throughput.pdf"
            if args.reverse
            else "nsdi27_rtt_fairness_throughput.pdf"
        )
    output = args.output or figure_dir / default_name
    output.parent.mkdir(parents=True, exist_ok=True)

    all_data = {}
    for algorithm, label in ALGORITHMS:
        data = read_log(result_dir / f"log_{algorithm}.txt", end_ms)
        all_data[algorithm] = data

    departure_font_scale = 1.15 if args.with_departures else 1.0
    plt.rcParams.update(
        {
            "font.family": "serif",
            "font.size": 10.5 * departure_font_scale,
            "axes.labelsize": 11.5 * departure_font_scale,
            "axes.titlesize": 11.5 * departure_font_scale,
            "xtick.labelsize": 9.5 * departure_font_scale,
            "ytick.labelsize": 9.5 * departure_font_scale,
            "legend.fontsize": 10.5 * departure_font_scale,
            "axes.linewidth": 0.8,
        }
    )
    if args.with_departures:
        fig, axes = plt.subplots(1, 6, figsize=(15.8, 2.9), sharex=True, sharey=True)
    else:
        fig, axes = plt.subplots(2, 3, figsize=(10.2, 5.1), sharex=True, sharey=True)
    axes_flat = np.asarray(axes).reshape(-1)
    legend_handles = []
    for axis, (algorithm, label) in zip(axes_flat, ALGORITHMS):
        for node, path_class, color, style in FLOWS:
            times, throughputs = all_data[algorithm][node]
            line, = axis.plot(
                times,
                moving_average(throughputs, SMOOTH_SAMPLES),
                color=color,
                linestyle=style,
                linewidth=1.7,
                label=path_class,
            )
            if len(legend_handles) < len(FLOWS):
                legend_handles.append(line)
        if args.with_departures:
            for event_ms in event_times:
                axis.axvline(
                    event_ms,
                    color="#777777",
                    linestyle=":",
                    linewidth=0.8,
                    zorder=0,
                )
        else:
            axis.axvline(10, color="#777777", linestyle=":", linewidth=0.8, zorder=0)
            axis.axvline(20, color="#777777", linestyle=":", linewidth=0.8, zorder=0)
        axis.set_title(label, pad=3)
        axis.set_xlim(0, end_ms)
        axis.set_ylim(0, 105)
        axis.set_xticks(
            tuple(args.interval_ms * index for index in range(6))
            if args.with_departures
            else (0, 10, 20, 40, 60, 80)
        )
        axis.set_yticks((0, 25, 50, 75, 100))
        axis.grid(axis="y", color="#D9D9D9", linewidth=0.6)
        axis.set_axisbelow(True)
        axis.spines["top"].set_visible(False)
        axis.spines["right"].set_visible(False)

    if args.with_departures:
        axes_flat[0].set_ylabel("Throughput (Gbps)")
        fig.supxlabel("Time (ms)", y=0.025)
    else:
        for axis in axes[:, 0]:
            axis.set_ylabel("Throughput (Gbps)")
        for axis in axes[-1, :]:
            axis.set_xlabel("Time since first flow start (ms)")

    fig.legend(
        legend_handles,
        (
            ["Flow 1 (same ToR)", "Flow 2 (via spine)", "Flow 3 (via core)"]
            if args.with_departures
            else [flow[1] for flow in FLOWS]
        ),
        loc="upper center",
        bbox_to_anchor=(0.5, 1.005),
        ncol=3,
        frameon=False,
        handlelength=2.8,
        columnspacing=1.5,
    )
    if args.with_departures:
        fig.subplots_adjust(
            left=0.045, right=0.997, bottom=0.22, top=0.78, wspace=0.13
        )
    else:
        fig.subplots_adjust(
            left=0.075,
            right=0.995,
            bottom=0.11,
            top=0.91,
            wspace=0.18,
            hspace=0.28,
        )
    fig.savefig(output, bbox_inches="tight", pad_inches=0.025)
    fig.savefig(output.with_suffix(".png"), dpi=300, bbox_inches="tight", pad_inches=0.025)
    print(output)


if __name__ == "__main__":
    main()
