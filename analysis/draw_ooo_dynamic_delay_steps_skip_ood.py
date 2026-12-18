#!/usr/bin/env python3
"""Draw skip distance and OOD as forward-delay heterogeneity increases."""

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


SKIP_RE = re.compile(
    r"^\[OOO_SEND_SKIP\]\s+(\d+)\s+Node\d+\s+"
    r"flow=(\d+)->(\d+)\s+path=\d+\s+skipPkts=(\d+)"
)
OOD_RE = re.compile(
    r"^\[RECV_OOO\]\s+(\d+)\s+Node(\d+)\s+.*?"
    r"max_ooo_degree=(\d+)pkts"
)
EVENT_RE = re.compile(
    r"\[LINK_EVENT\].*?time=([\d.]+).*?action=delay_oneway.*?delay=([\d.]+)us"
)

ALGORITHMS = (
    ("marshal_skiptrace", "Marshal", "#F58518"),
    ("marshal_wo_skip", "w/o Packet Scheduler", "#B279A2"),
)


def bin_mean(points, start_ms, end_ms, bin_us):
    bin_ms = bin_us / 1000.0
    edges = np.arange(start_ms, end_ms + bin_ms * 1.01, bin_ms)
    centers = edges[:-1] + bin_ms / 2.0
    sums = np.zeros(len(centers), dtype=float)
    counts = np.zeros(len(centers), dtype=np.int64)
    for time_ms, value in points:
        index = int((time_ms - start_ms) / bin_ms)
        if 0 <= index < len(centers):
            sums[index] += value
            counts[index] += 1
    means = np.divide(sums, counts, out=np.zeros_like(sums), where=counts > 0)
    return list(zip(centers, means))


def parse_log(path, start_ns, end_ns, src, dst, receiver):
    skips = []
    ood = []
    events = []
    with Path(path).open(errors="ignore") as handle:
        for line in handle:
            event = EVENT_RE.search(line)
            if event:
                absolute_s, delay_us = map(float, event.groups())
                events.append(((absolute_s * 1e9 - start_ns) / 1e6, delay_us))
                continue
            match = SKIP_RE.match(line)
            if match:
                ts, flow_src, flow_dst, skip = map(int, match.groups())
                if start_ns <= ts <= end_ns and flow_src == src and flow_dst == dst:
                    skips.append(((ts - start_ns) / 1e6, skip))
                continue
            match = OOD_RE.match(line)
            if match:
                ts, node, degree = map(int, match.groups())
                if start_ns <= ts <= end_ns and node == receiver:
                    ood.append(((ts - start_ns) / 1e6, degree))
    if not ood:
        raise ValueError(f"no Node{receiver} OOD samples in {path}")
    if len(events) != 3:
        raise ValueError(f"expected three delay events in {path}, found {events}")
    return skips, ood, events


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--result-dir",
        default=(
            "simulation/mix/MultipathTest/"
            "ooo_dynamic_forward_delay_motivation/result"
        ),
    )
    parser.add_argument("--start-ns", type=int, default=2_020_000_000)
    parser.add_argument("--end-ns", type=int, default=2_100_000_000)
    parser.add_argument("--src", type=int, default=7)
    parser.add_argument("--dst", type=int, default=11)
    parser.add_argument("--receiver", type=int, default=11)
    parser.add_argument("--output-base", default=None)
    parser.add_argument("--figure-height", type=float, default=2.55)
    args = parser.parse_args()

    result_dir = Path(args.result_dir)
    output_base = (
        Path(args.output_base)
        if args.output_base
        else result_dir / "delay_steps_marshal_skip_ood_timeseries"
    )
    duration_ms = (args.end_ns - args.start_ns) / 1e6
    parsed = {}
    event_sets = []
    for key, label, color in ALGORITHMS:
        log_path = result_dir / f"log_delay_steps_{key}.txt"
        skips, ood, events = parse_log(
            log_path, args.start_ns, args.end_ns, args.src, args.dst, args.receiver
        )
        parsed[key] = {
            "label": label,
            "color": color,
            "skip_raw": skips,
            "skip_binned": bin_mean(skips, 0.0, duration_ms, 100.0),
            "ood_raw": ood,
            "ood_binned": bin_mean(ood, 0.0, duration_ms, 100.0),
        }
        event_sets.append(events)
    if event_sets[0] != event_sets[1]:
        raise ValueError(f"inconsistent delay events: {event_sets}")
    events = event_sets[0]

    output_base.parent.mkdir(parents=True, exist_ok=True)
    with output_base.with_suffix(".csv").open("w", newline="") as handle:
        writer = csv.writer(handle)
        writer.writerow(["algorithm", "metric", "time_ms", "value"])
        for key, payload in parsed.items():
            for time_ms, value in payload["skip_binned"]:
                writer.writerow([key, "skip_pkts_100us_mean", f"{time_ms:.6f}", f"{value:.6f}"])
            for time_ms, value in payload["ood_binned"]:
                writer.writerow([key, "interval_max_ood_100us_mean", f"{time_ms:.6f}", f"{value:.6f}"])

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
    fig, (ax_skip, ax_ood) = plt.subplots(
        2, 1, figsize=(3.45, args.figure_height), sharex=True, gridspec_kw={"hspace": 0.14}
    )
    handles = []
    for key, payload in parsed.items():
        skip_x, skip_y = zip(*payload["skip_binned"])
        raw_x, raw_y = zip(*payload["ood_raw"])
        ood_x, ood_y = zip(*payload["ood_binned"])
        zorder = 3 if key == "marshal_skiptrace" else 2
        line, = ax_skip.plot(
            skip_x, skip_y, color=payload["color"], linewidth=1.35,
            label=payload["label"], zorder=zorder,
        )
        handles.append(line)
        ax_ood.plot(
            raw_x, raw_y, color=payload["color"], linewidth=0.35,
            alpha=0.16, zorder=1,
        )
        ax_ood.plot(
            ood_x, ood_y, color=payload["color"], linewidth=1.35, zorder=zorder,
        )

    transition_ms = [time_ms for time_ms, _ in events]
    boundaries = [0.0] + transition_ms + [duration_ms]
    extra_delays = [0.0] + [delay_us - 2.0 for _, delay_us in events]
    for index, (left, right) in enumerate(zip(boundaries[:-1], boundaries[1:])):
        if index % 2:
            for axis in (ax_skip, ax_ood):
                axis.axvspan(left, right, color="#777777", alpha=0.045, zorder=0)
        ax_skip.text(
            (left + right) / 2.0, 0.965, rf"$+{extra_delays[index]:g}\,\mu$s",
            transform=ax_skip.get_xaxis_transform(), ha="center", va="top",
            color="#444444", fontsize=7.8,
        )
    for event_ms in transition_ms:
        for axis in (ax_skip, ax_ood):
            axis.axvline(event_ms, color="#666666", linestyle="--", linewidth=0.7)

    for axis in (ax_skip, ax_ood):
        axis.grid(True, axis="y", color="#dddddd", linewidth=0.5)
        axis.set_xlim(0, duration_ms)
    ax_skip.set_ylim(-2, 55)
    ax_skip.set_yticks([0, 15, 30, 45])
    ax_skip.set_ylabel("Skip (pkts)")
    ax_ood.set_ylim(0, 60)
    ax_ood.set_yticks([0, 20, 40, 60])
    ax_ood.set_ylabel("OOD (pkts)")
    ax_ood.set_xlabel("Time (ms)")
    time_ticks = np.arange(0.0, duration_ms + 0.1, 20.0)
    ax_ood.set_xticks(time_ticks)
    ax_ood.set_xticklabels([f"{int(value)}" for value in time_ticks])
    fig.legend(
        handles=handles,
        labels=[payload["label"] for payload in parsed.values()],
        frameon=False, ncol=2, loc="upper center", bbox_to_anchor=(0.5, 0.985),
        handlelength=2.0, columnspacing=1.0,
    )
    fig.subplots_adjust(left=0.17, right=0.985, bottom=0.18, top=0.84, hspace=0.14)

    fig.savefig(output_base.with_suffix(".pdf"))
    fig.savefig(output_base.with_suffix(".png"), dpi=300)
    plt.close(fig)

    print("delay stages:", [(0.0, 0.0)] + [(round(t, 3), d - 2.0) for t, d in events])
    for stage_index, (left, right) in enumerate(zip(boundaries[:-1], boundaries[1:])):
        print(f"stage +{extra_delays[stage_index]:g}us [{left:.1f}, {right:.1f}) ms")
        for key, payload in parsed.items():
            skips = [v for t, v in payload["skip_raw"] if left <= t < right]
            ood = [v for t, v in payload["ood_raw"] if left <= t < right]
            print(
                f"  {payload['label']}: skip_events={len(skips)} "
                f"skip_mean={np.mean(skips) if skips else 0:.3f} "
                f"OOD_mean={np.mean(ood):.3f} OOD_p99={np.percentile(ood, 99):.3f} "
                f"OOD_max={max(ood)}"
            )
    print(output_base.with_suffix(".csv"))
    print(output_base.with_suffix(".pdf"))
    print(output_base.with_suffix(".png"))


if __name__ == "__main__":
    main()
