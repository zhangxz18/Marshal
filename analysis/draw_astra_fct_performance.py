#!/usr/bin/env python3
"""Summarize and plot ASTRA-sim + FAP FCT outputs.

Input files are the FAP FCT files:

    sip dip sport dport size start_ns fct_ns standalone_fct_ns

For ASTRA/STAGE workloads, the preferred end-to-end metric is the
iteration summary written by astra_fap:

    iteration,start_ns,finish_ns,duration_ns,duration_ms,ranks

If that file is missing, the script falls back to the communication window:

    max(start_ns + fct_ns) - min(start_ns)

The script also reports FCT percentiles, slowdown percentiles, aggregate
application throughput, and speedup versus a baseline algorithm.
"""

import argparse
import csv
import math
import os
from pathlib import Path

Path("/tmp/fap_matplotlib").mkdir(parents=True, exist_ok=True)
os.environ.setdefault("MPLCONFIGDIR", "/tmp/fap_matplotlib")

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np


DEFAULT_ALGORITHMS = [
    "fpcc_deficit",
    "fpcc_deficit_ssprobe_pru_ooo_send_rateopt",
    "falcon",
    "nscc",
]


def short_label(algo):
    labels = {
        "fpcc_deficit": "fpcc_deficit",
        "fpcc_deficit_ssprobe_pru_ooo_send_rateopt": "fpcc_full",
        "fpcc_deficit_ssprobe_pru_timeprobe_rateopt": "fpcc_timeprobe",
        "fpcc_deficit_ssprobe_pru_rateopt": "fpcc_rateopt",
    }
    return labels.get(algo, algo)


def percentile(values, p):
    if not values:
        return float("nan")
    return float(np.percentile(np.asarray(values, dtype=float), p))


def infer_exp(result_dir):
    result_dir = Path(result_dir)
    if result_dir.name == "result":
        return result_dir.parent.name
    return result_dir.name


def discover_algorithms(result_dir, exp):
    prefix = f"fct_{exp}_"
    algos = []
    for path in sorted(Path(result_dir).glob(f"{prefix}*.txt")):
        name = path.name
        if not name.startswith(prefix) or not name.endswith(".txt"):
            continue
        algos.append(name[len(prefix):-4])
    return algos


def read_fct(path, dport=None):
    rows = []
    with open(path) as f:
        for line_no, line in enumerate(f, 1):
            parts = line.split()
            if not parts or parts[0].startswith("#"):
                continue
            if len(parts) < 8:
                raise ValueError(f"{path}:{line_no}: expected 8 columns, got {len(parts)}")
            row = {
                "sip": parts[0],
                "dip": parts[1],
                "sport": int(parts[2]),
                "dport": int(parts[3]),
                "size_bytes": int(parts[4]),
                "start_ns": int(parts[5]),
                "fct_ns": int(parts[6]),
                "standalone_ns": int(parts[7]),
            }
            if dport is not None and row["dport"] != dport:
                continue
            rows.append(row)
    return rows


def read_iteration_summary(path):
    rows = []
    if not path.exists():
        return rows
    with open(path, newline="") as f:
        reader = csv.DictReader(f)
        for row in reader:
            rows.append(
                {
                    "iteration": int(row["iteration"]),
                    "start_ns": int(row["start_ns"]),
                    "finish_ns": int(row["finish_ns"]),
                    "duration_ns": int(row["duration_ns"]),
                    "duration_ms": float(row["duration_ms"]),
                    "ranks": int(row["ranks"]),
                }
            )
    return rows


def add_iteration_metrics(summary, iteration_rows):
    if not iteration_rows:
        return summary
    durations = [r["duration_ms"] for r in iteration_rows]
    summary.update(
        {
            "iterations": len(iteration_rows),
            "training_step_mean_ms": float(np.mean(durations)),
            "training_step_p50_ms": percentile(durations, 50),
            "training_step_p95_ms": percentile(durations, 95),
            "training_step_max_ms": max(durations),
        }
    )
    return summary


def summarize(algo, rows, iteration_rows=None):
    iteration_rows = iteration_rows or []
    if not rows:
        return add_iteration_metrics({
            "algorithm": algo,
            "flows": 0,
        }, iteration_rows)

    starts = [r["start_ns"] for r in rows]
    finishes = [r["start_ns"] + r["fct_ns"] for r in rows]
    fct_ns = [r["fct_ns"] for r in rows]
    sizes = [r["size_bytes"] for r in rows]
    slowdowns = [
        max(1.0, r["fct_ns"] / r["standalone_ns"])
        for r in rows
        if r["standalone_ns"] > 0
    ]

    first_start_ns = min(starts)
    last_finish_ns = max(finishes)
    makespan_ns = max(1, last_finish_ns - first_start_ns)
    total_bytes = sum(sizes)

    summary = {
        "algorithm": algo,
        "flows": len(rows),
        "total_bytes": total_bytes,
        "first_start_ns": first_start_ns,
        "last_finish_ns": last_finish_ns,
        "comm_window_ms": makespan_ns / 1e6,
        "makespan_ms": makespan_ns / 1e6,
        "aggregate_throughput_gbps": total_bytes * 8.0 / makespan_ns,
        "mean_fct_us": float(np.mean(fct_ns)) / 1e3,
        "p50_fct_us": percentile(fct_ns, 50) / 1e3,
        "p95_fct_us": percentile(fct_ns, 95) / 1e3,
        "p99_fct_us": percentile(fct_ns, 99) / 1e3,
        "mean_slowdown": float(np.mean(slowdowns)) if slowdowns else float("nan"),
        "p50_slowdown": percentile(slowdowns, 50),
        "p95_slowdown": percentile(slowdowns, 95),
        "p99_slowdown": percentile(slowdowns, 99),
    }
    return add_iteration_metrics(summary, iteration_rows)


def write_summary_csv(path, summaries, baseline):
    fieldnames = [
        "algorithm",
        "flows",
        "total_bytes",
        "first_start_ns",
        "last_finish_ns",
        "iterations",
        "training_step_mean_ms",
        "training_step_p50_ms",
        "training_step_p95_ms",
        "training_step_max_ms",
        "training_speedup_vs_baseline",
        "normalized_training_step",
        "comm_window_ms",
        "makespan_ms",
        "comm_window_speedup_vs_baseline",
        "normalized_comm_window",
        "aggregate_throughput_gbps",
        "mean_fct_us",
        "p50_fct_us",
        "p95_fct_us",
        "p99_fct_us",
        "mean_slowdown",
        "p50_slowdown",
        "p95_slowdown",
        "p99_slowdown",
    ]
    with open(path, "w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=fieldnames)
        writer.writeheader()
        for row in summaries:
            out = {k: row.get(k, "") for k in fieldnames}
            writer.writerow(out)


def annotate_bars(ax, bars, fmt):
    for bar in bars:
        height = bar.get_height()
        if math.isnan(height):
            continue
        ax.annotate(
            fmt.format(height),
            xy=(bar.get_x() + bar.get_width() / 2, height),
            xytext=(0, 3),
            textcoords="offset points",
            ha="center",
            va="bottom",
            fontsize=8,
        )


def primary_perf_key(summaries):
    if any("training_step_mean_ms" in s for s in summaries):
        return "training_step_mean_ms", "Training step time", "ms, lower is better"
    return "comm_window_ms", "Communication window", "ms, lower is better"


def plot_performance(out_path, summaries, baseline):
    labels = [short_label(s["algorithm"]) for s in summaries]
    x = np.arange(len(summaries))
    metric_key, title, ylabel = primary_perf_key(summaries)
    speedup_key = (
        "training_speedup_vs_baseline"
        if metric_key == "training_step_mean_ms"
        else "comm_window_speedup_vs_baseline"
    )
    values = [s.get(metric_key, float("nan")) for s in summaries]
    speedup = [s.get(speedup_key, float("nan")) for s in summaries]

    fig, axes = plt.subplots(1, 2, figsize=(10.5, 3.8))

    bars0 = axes[0].bar(x, values, color="#4C78A8")
    axes[0].set_title(title)
    axes[0].set_ylabel(ylabel)
    axes[0].set_xticks(x)
    axes[0].set_xticklabels(labels, rotation=18, ha="right")
    axes[0].grid(axis="y", alpha=0.25)
    annotate_bars(axes[0], bars0, "{:.2f}")

    bars1 = axes[1].bar(x, speedup, color="#59A14F")
    axes[1].axhline(1.0, color="black", linewidth=1, alpha=0.5)
    axes[1].set_title(f"Speedup vs {short_label(baseline)}")
    axes[1].set_ylabel("x, higher is better")
    axes[1].set_xticks(x)
    axes[1].set_xticklabels(labels, rotation=18, ha="right")
    axes[1].grid(axis="y", alpha=0.25)
    annotate_bars(axes[1], bars1, "{:.2f}x")

    fig.tight_layout()
    fig.savefig(out_path, dpi=200)
    plt.close(fig)


def plot_slowdown(out_path, summaries):
    labels = [short_label(s["algorithm"]) for s in summaries]
    x = np.arange(len(summaries))
    width = 0.24
    metrics = [
        ("p50_slowdown", "p50", "#4C78A8"),
        ("p95_slowdown", "p95", "#F58518"),
        ("p99_slowdown", "p99", "#E45756"),
    ]

    fig, ax = plt.subplots(figsize=(8.5, 3.8))
    for i, (key, label, color) in enumerate(metrics):
        vals = [s.get(key, float("nan")) for s in summaries]
        ax.bar(x + (i - 1) * width, vals, width, label=label, color=color)

    ax.set_title("FCT slowdown")
    ax.set_ylabel("fct / standalone, lower is better")
    ax.set_xticks(x)
    ax.set_xticklabels(labels, rotation=18, ha="right")
    ax.grid(axis="y", alpha=0.25)
    ax.legend(frameon=False, ncol=3)
    fig.tight_layout()
    fig.savefig(out_path, dpi=200)
    plt.close(fig)


def main():
    parser = argparse.ArgumentParser(description="Draw ASTRA-FAP FCT performance figures.")
    parser.add_argument(
        "-d", "--result-dir",
        default="simulation/mix/AstraSimStage/stage_llama_tp2_dp2_r4_it1_smoke/result",
        help="Directory containing fct_<exp>_<algorithm>.txt files.",
    )
    parser.add_argument("-e", "--exp", default=None, help="Experiment name. Default: infer from result dir.")
    parser.add_argument(
        "-c", "--algorithms",
        nargs="+",
        default=None,
        help="Algorithms to include. Default: discover from result dir.",
    )
    parser.add_argument(
        "-b", "--baseline",
        default=None,
        help="Baseline for speedup. Default: falcon if present, otherwise first algorithm.",
    )
    parser.add_argument("--dport", type=int, default=None, help="Optional dport filter, e.g. 100.")
    parser.add_argument("-o", "--out-dir", default=None, help="Output directory. Default: result dir.")
    args = parser.parse_args()

    result_dir = Path(args.result_dir)
    exp = args.exp or infer_exp(result_dir)
    algorithms = args.algorithms or discover_algorithms(result_dir, exp)
    if not algorithms:
        algorithms = DEFAULT_ALGORITHMS

    baseline = args.baseline or ("falcon" if "falcon" in algorithms else algorithms[0])
    out_dir = Path(args.out_dir) if args.out_dir else result_dir
    out_dir.mkdir(parents=True, exist_ok=True)

    summaries = []
    for algo in algorithms:
        path = result_dir / f"fct_{exp}_{algo}.txt"
        if not path.exists():
            print(f"[warn] missing {path}, skip")
            continue
        iteration_path = result_dir / f"iteration_summary_{exp}_{algo}.csv"
        rows = read_fct(path, dport=args.dport)
        iteration_rows = read_iteration_summary(iteration_path)
        summaries.append(summarize(algo, rows, iteration_rows))

    if not summaries:
        raise SystemExit("No FCT files were found.")

    baseline_row = next((s for s in summaries if s["algorithm"] == baseline), summaries[0])
    baseline = baseline_row["algorithm"]
    baseline_training = baseline_row.get("training_step_mean_ms", float("nan"))
    baseline_comm = baseline_row.get("comm_window_ms", baseline_row.get("makespan_ms", float("nan")))
    for row in summaries:
        training = row.get("training_step_mean_ms", float("nan"))
        comm = row.get("comm_window_ms", row.get("makespan_ms", float("nan")))
        if training and not math.isnan(training) and baseline_training and not math.isnan(baseline_training):
            row["training_speedup_vs_baseline"] = baseline_training / training
            row["normalized_training_step"] = training / baseline_training
        else:
            row["training_speedup_vs_baseline"] = float("nan")
            row["normalized_training_step"] = float("nan")
        if comm and not math.isnan(comm) and baseline_comm and not math.isnan(baseline_comm):
            row["comm_window_speedup_vs_baseline"] = baseline_comm / comm
            row["normalized_comm_window"] = comm / baseline_comm
        else:
            row["comm_window_speedup_vs_baseline"] = float("nan")
            row["normalized_comm_window"] = float("nan")

    csv_path = out_dir / f"{exp}_fct_performance_summary.csv"
    perf_png = out_dir / f"{exp}_fct_performance.png"
    slowdown_png = out_dir / f"{exp}_fct_slowdown.png"

    write_summary_csv(csv_path, summaries, baseline)
    plot_performance(perf_png, summaries, baseline)
    plot_slowdown(slowdown_png, summaries)

    print(f"Wrote {csv_path}")
    print(f"Wrote {perf_png}")
    print(f"Wrote {slowdown_png}")


if __name__ == "__main__":
    main()
