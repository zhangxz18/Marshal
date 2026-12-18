#!/usr/bin/env python3
"""Draw ASTRA STAGE task, communication, and QP reorder summaries.

Inputs live in one ASTRA-FAP result directory:

  iteration_summary_<exp>_<algo>.csv
  log_<algo>.txt
  ooostat_<exp>_<algo>.txt

Outputs:

  <exp>_task_time_summary.csv
  <exp>_task_time.png
  <exp>_comm_time_summary.csv
  <exp>_comm_time.png
  <exp>_qp_reorder_summary.csv
  <exp>_qp_reorder.png
"""

import argparse
import csv
import math
import os
import re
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

ITER_RE = re.compile(r"Starting ASTRA workload iteration\s+(\d+)/(\d+)")
FINISH_RE = re.compile(
    r"sys\[(\d+)\] finished,\s+(\d+) cycles,\s+exposed communication\s+(\d+) cycles"
)
STAT_RE = re.compile(r"sys\[(\d+)\],\s+(Wall time|Comm time|GPU time):\s+(\d+)")
OVERLAP_RE = re.compile(
    r"sys\[(\d+)\],\s+Total compute-communication overlap:\s+(\d+)"
)


def short_label(algo):
    labels = {
        "fpcc_deficit": "FAP",
        "fpcc_deficit_ssprobe_pru_rateopt": "FAP+PRU",
        "fpcc_deficit_ssprobe_pru_timeprobe_rateopt": "FAP+probe",
        "fpcc_deficit_ssprobe_pru_ooo_send_rateopt": "FAP-full",
        "falcon": "Falcon",
        "nscc": "NSCC",
        "mprdma": "MPRDMA",
        "strack": "STRACK",
        "adaptive": "Adaptive",
        "ecmp": "ECMP",
    }
    return labels.get(algo, algo)


def percentile(values, p):
    clean = [v for v in values if np.isfinite(v)]
    if not clean:
        return float("nan")
    return float(np.percentile(np.asarray(clean, dtype=float), p))


def discover_algorithms(result_dir, exp):
    result_dir = Path(result_dir)
    prefix = f"iteration_summary_{exp}_"
    algos = []
    for path in sorted(result_dir.glob(f"{prefix}*.csv")):
        name = path.name
        algos.append(name[len(prefix):-4])
    if algos:
        return algos
    prefix = f"fct_{exp}_"
    for path in sorted(result_dir.glob(f"{prefix}*.txt")):
        name = path.name
        algos.append(name[len(prefix):-4])
    return algos


def infer_exp(result_dir):
    result_dir = Path(result_dir)
    if result_dir.name == "result":
        return result_dir.parent.name
    return result_dir.name


def read_iteration_summary(path):
    rows = []
    if not path.exists():
        return rows
    with path.open(newline="") as f:
        reader = csv.DictReader(f)
        for row in reader:
            rows.append({
                "iteration": int(row["iteration"]),
                "start_ns": int(row["start_ns"]),
                "finish_ns": int(row["finish_ns"]),
                "duration_ns": int(row["duration_ns"]),
                "duration_ms": float(row["duration_ms"]),
                "ranks": int(row["ranks"]),
            })
    return rows


def summarize_task(algo, rows):
    durations = [r["duration_ms"] for r in rows]
    ranks = rows[0]["ranks"] if rows else ""
    return {
        "algorithm": algo,
        "label": short_label(algo),
        "iterations": len(rows),
        "ranks": ranks,
        "task_mean_ms": float(np.mean(durations)) if durations else float("nan"),
        "task_p50_ms": percentile(durations, 50),
        "task_p95_ms": percentile(durations, 95),
        "task_max_ms": max(durations) if durations else float("nan"),
    }


def parse_astra_log(path):
    """Return per-iteration rank statistics parsed from log_<algo>.txt."""
    iterations = {}
    current_iter = 1
    saw_iter_marker = False
    if not path.exists():
        return iterations
    with path.open(errors="replace") as f:
        for line in f:
            m = ITER_RE.search(line)
            if m:
                current_iter = int(m.group(1))
                saw_iter_marker = True
                iterations.setdefault(current_iter, {})
                continue
            if not saw_iter_marker:
                iterations.setdefault(current_iter, {})
            m = FINISH_RE.search(line)
            if m:
                rank = int(m.group(1))
                rec = iterations.setdefault(current_iter, {}).setdefault(rank, {})
                rec["wall_finish_cycles"] = int(m.group(2))
                rec["exposed_comm_cycles"] = int(m.group(3))
                continue
            m = STAT_RE.search(line)
            if m:
                rank = int(m.group(1))
                key = m.group(2)
                value = int(m.group(3))
                rec = iterations.setdefault(current_iter, {}).setdefault(rank, {})
                if key == "Wall time":
                    rec["wall_time_cycles"] = value
                elif key == "Comm time":
                    rec["comm_time_cycles"] = value
                elif key == "GPU time":
                    rec["gpu_time_cycles"] = value
                continue
            m = OVERLAP_RE.search(line)
            if m:
                rank = int(m.group(1))
                rec = iterations.setdefault(current_iter, {}).setdefault(rank, {})
                rec["comp_comm_overlap_cycles"] = int(m.group(2))
    return iterations


def summarize_comm(algo, iterations):
    rows = []
    for iteration in sorted(iterations):
        ranks = iterations[iteration]
        comm = [r["comm_time_cycles"] / 1e6 for r in ranks.values()
                if "comm_time_cycles" in r]
        exposed = [r["exposed_comm_cycles"] / 1e6 for r in ranks.values()
                   if "exposed_comm_cycles" in r]
        wall = [r["wall_time_cycles"] / 1e6 for r in ranks.values()
                if "wall_time_cycles" in r]
        gpu = [r["gpu_time_cycles"] / 1e6 for r in ranks.values()
               if "gpu_time_cycles" in r]
        overlap = [r["comp_comm_overlap_cycles"] / 1e6 for r in ranks.values()
                   if "comp_comm_overlap_cycles" in r]
        rows.append({
            "algorithm": algo,
            "label": short_label(algo),
            "iteration": iteration,
            "rank_samples": len(ranks),
            "comm_max_ms": max(comm) if comm else float("nan"),
            "comm_mean_rank_ms": float(np.mean(comm)) if comm else float("nan"),
            "exposed_comm_max_ms": max(exposed) if exposed else float("nan"),
            "wall_max_ms": max(wall) if wall else float("nan"),
            "gpu_mean_rank_ms": float(np.mean(gpu)) if gpu else float("nan"),
            "overlap_mean_rank_ms": float(np.mean(overlap)) if overlap else float("nan"),
        })
    return rows


def aggregate_comm(algo, rows):
    vals = [r["comm_max_ms"] for r in rows]
    exposed = [r["exposed_comm_max_ms"] for r in rows]
    return {
        "algorithm": algo,
        "label": short_label(algo),
        "iterations": len(rows),
        "rank_samples_min": min([r["rank_samples"] for r in rows], default=0),
        "rank_samples_max": max([r["rank_samples"] for r in rows], default=0),
        "comm_mean_ms": float(np.mean(vals)) if vals else float("nan"),
        "comm_p50_ms": percentile(vals, 50),
        "comm_p95_ms": percentile(vals, 95),
        "comm_max_ms": max(vals) if vals else float("nan"),
        "exposed_comm_mean_ms": float(np.mean(exposed)) if exposed else float("nan"),
        "exposed_comm_max_ms": max(exposed) if exposed else float("nan"),
    }


def read_qp_hist(path):
    if not path.exists():
        return None
    hist = {}
    section = None
    with path.open() as f:
        for line in f:
            text = line.strip()
            if not text:
                continue
            if text.startswith("#"):
                section = "qp" if text.startswith("# qp_degree_hist") else None
                continue
            if section != "qp" or text[0].isalpha():
                continue
            parts = text.split()
            if len(parts) == 2:
                hist[int(parts[0])] = int(parts[1])
    return hist if hist else None


def hist_metric(hist, metric):
    total = sum(hist.values())
    if total == 0:
        return float("nan")
    if metric == "avg":
        return sum(value * count for value, count in hist.items()) / total
    if metric == "max":
        return float(max(value for value, count in hist.items() if count > 0))
    pct = {"p50": 0.50, "p90": 0.90, "p95": 0.95, "p99": 0.99, "p999": 0.999}[metric]
    target = pct * total
    cumulative = 0
    for value in sorted(hist):
        cumulative += hist[value]
        if cumulative >= target:
            return float(value)
    return float(max(hist))


def summarize_reorder(algo, path):
    hist = read_qp_hist(path)
    if hist is None:
        return {
            "algorithm": algo,
            "label": short_label(algo),
            "samples": 0,
            "avg": float("nan"),
            "p50": float("nan"),
            "p90": float("nan"),
            "p95": float("nan"),
            "p99": float("nan"),
            "p999": float("nan"),
            "max": float("nan"),
        }
    return {
        "algorithm": algo,
        "label": short_label(algo),
        "samples": sum(hist.values()),
        "avg": hist_metric(hist, "avg"),
        "p50": hist_metric(hist, "p50"),
        "p90": hist_metric(hist, "p90"),
        "p95": hist_metric(hist, "p95"),
        "p99": hist_metric(hist, "p99"),
        "p999": hist_metric(hist, "p999"),
        "max": hist_metric(hist, "max"),
    }


def add_speedup(rows, metric_key, baseline):
    baseline_row = next((r for r in rows if r["algorithm"] == baseline), None)
    if baseline_row is None and rows:
        baseline_row = rows[0]
    if baseline_row is None:
        return baseline
    baseline = baseline_row["algorithm"]
    base = baseline_row.get(metric_key, float("nan"))
    for row in rows:
        val = row.get(metric_key, float("nan"))
        if val and np.isfinite(val) and base and np.isfinite(base):
            row["speedup_vs_baseline"] = base / val
            row["normalized_time"] = val / base
        else:
            row["speedup_vs_baseline"] = float("nan")
            row["normalized_time"] = float("nan")
    return baseline


def write_csv(path, rows, fieldnames):
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=fieldnames)
        writer.writeheader()
        for row in rows:
            writer.writerow({k: row.get(k, "") for k in fieldnames})


def annotate_bars(ax, bars, fmt):
    for bar in bars:
        height = bar.get_height()
        if not np.isfinite(height):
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


def plot_time(out_path, rows, metric_key, title, ylabel, baseline):
    labels = [r["label"] for r in rows]
    x = np.arange(len(rows))
    values = [r.get(metric_key, float("nan")) for r in rows]
    speedup = [r.get("speedup_vs_baseline", float("nan")) for r in rows]

    fig, axes = plt.subplots(1, 2, figsize=(10.5, 3.8))
    colors = ["#4C78A8", "#E45756", "#59A14F", "#F58518", "#B279A2", "#72B7B2"]

    bars0 = axes[0].bar(x, values, color=[colors[i % len(colors)] for i in range(len(rows))])
    axes[0].set_title(title)
    axes[0].set_ylabel(ylabel)
    axes[0].set_xticks(x)
    axes[0].set_xticklabels(labels, rotation=18, ha="right")
    axes[0].grid(axis="y", alpha=0.25)
    annotate_bars(axes[0], bars0, "{:.1f}")

    bars1 = axes[1].bar(x, speedup, color="#59A14F")
    axes[1].axhline(1.0, color="black", linewidth=1, alpha=0.5)
    axes[1].set_title(f"Speedup vs {short_label(baseline)}")
    axes[1].set_ylabel("x, higher is better")
    axes[1].set_xticks(x)
    axes[1].set_xticklabels(labels, rotation=18, ha="right")
    axes[1].grid(axis="y", alpha=0.25)
    annotate_bars(axes[1], bars1, "{:.2f}x")

    fig.tight_layout()
    fig.savefig(out_path, dpi=250)
    plt.close(fig)


def plot_reorder(out_path, rows):
    labels = [r["label"] for r in rows]
    x = np.arange(len(rows))
    avg = [r["avg"] for r in rows]
    p99 = [r["p99"] for r in rows]
    maxv = [r["max"] for r in rows]
    colors = ["#4C78A8", "#E45756", "#59A14F", "#F58518", "#B279A2", "#72B7B2"]

    fig, ax = plt.subplots(figsize=(8.2, 3.8))
    width = 0.36
    bars0 = ax.bar(
        x - width / 2, avg, width, label="avg",
        color=[colors[i % len(colors)] for i in range(len(rows))],
        alpha=0.95, edgecolor="black", linewidth=0.35,
    )
    bars1 = ax.bar(
        x + width / 2, p99, width, label="p99",
        color=[colors[i % len(colors)] for i in range(len(rows))],
        alpha=0.50, edgecolor="black", linewidth=0.35, hatch="//",
    )
    ax.scatter(
        x, maxv, marker="o", s=28, color="black", edgecolor="white",
        linewidth=0.4, label="max", zorder=5,
    )
    ax.set_title("QP-level reorder distance")
    ax.set_ylabel("packets, lower is better")
    ax.set_xticks(x)
    ax.set_xticklabels(labels, rotation=18, ha="right")
    ax.grid(axis="y", alpha=0.25)
    ax.legend(frameon=False, ncol=3)

    finite = [v for vals in (avg, p99, maxv) for v in vals if np.isfinite(v)]
    if finite and max(finite) > 20:
        ax.set_yscale("symlog", linthresh=1.0, linscale=0.8)
        top = max(finite) * 1.25
        ticks = [0, 1, 10, 100]
        if top > 1000:
            ticks.append(1000)
        ax.set_yticks(ticks)
        ax.set_yticklabels([str(t) for t in ticks])

    annotate_bars(ax, bars0, "{:.1f}")
    annotate_bars(ax, bars1, "{:.1f}")
    fig.tight_layout()
    fig.savefig(out_path, dpi=250)
    plt.close(fig)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("-d", "--result-dir", required=True)
    parser.add_argument("-e", "--exp", default=None)
    parser.add_argument("-c", "--algorithms", nargs="+", default=None)
    parser.add_argument("-b", "--baseline", default=None)
    parser.add_argument("-o", "--out-dir", default=None)
    args = parser.parse_args()

    result_dir = Path(args.result_dir)
    exp = args.exp or infer_exp(result_dir)
    algorithms = args.algorithms or discover_algorithms(result_dir, exp) or DEFAULT_ALGORITHMS
    baseline = args.baseline or ("falcon" if "falcon" in algorithms else algorithms[0])
    out_dir = Path(args.out_dir) if args.out_dir else result_dir
    out_dir.mkdir(parents=True, exist_ok=True)

    task_rows = []
    comm_rows = []
    per_iter_comm_rows = []
    reorder_rows = []

    for algo in algorithms:
        task_rows.append(
            summarize_task(
                algo,
                read_iteration_summary(result_dir / f"iteration_summary_{exp}_{algo}.csv"),
            )
        )
        iter_comm = summarize_comm(algo, parse_astra_log(result_dir / f"log_{algo}.txt"))
        per_iter_comm_rows.extend(iter_comm)
        comm_rows.append(aggregate_comm(algo, iter_comm))
        reorder_rows.append(
            summarize_reorder(algo, result_dir / f"ooostat_{exp}_{algo}.txt")
        )

    baseline = add_speedup(task_rows, "task_mean_ms", baseline)
    add_speedup(comm_rows, "comm_mean_ms", baseline)

    task_csv = out_dir / f"{exp}_task_time_summary.csv"
    comm_csv = out_dir / f"{exp}_comm_time_summary.csv"
    comm_iter_csv = out_dir / f"{exp}_comm_time_per_iteration.csv"
    reorder_csv = out_dir / f"{exp}_qp_reorder_summary.csv"
    task_png = out_dir / f"{exp}_task_time.png"
    comm_png = out_dir / f"{exp}_comm_time.png"
    reorder_png = out_dir / f"{exp}_qp_reorder.png"

    write_csv(task_csv, task_rows, [
        "algorithm", "label", "iterations", "ranks",
        "task_mean_ms", "task_p50_ms", "task_p95_ms", "task_max_ms",
        "speedup_vs_baseline", "normalized_time",
    ])
    write_csv(comm_csv, comm_rows, [
        "algorithm", "label", "iterations", "rank_samples_min", "rank_samples_max",
        "comm_mean_ms", "comm_p50_ms", "comm_p95_ms", "comm_max_ms",
        "speedup_vs_baseline", "normalized_time",
        "exposed_comm_mean_ms", "exposed_comm_max_ms",
    ])
    write_csv(comm_iter_csv, per_iter_comm_rows, [
        "algorithm", "label", "iteration", "rank_samples",
        "comm_max_ms", "comm_mean_rank_ms", "exposed_comm_max_ms",
        "wall_max_ms", "gpu_mean_rank_ms", "overlap_mean_rank_ms",
    ])
    write_csv(reorder_csv, reorder_rows, [
        "algorithm", "label", "samples", "avg", "p50", "p90", "p95",
        "p99", "p999", "max",
    ])

    plot_time(task_png, task_rows, "task_mean_ms", "Training task completion time",
              "ms, lower is better", baseline)
    plot_time(comm_png, comm_rows, "comm_mean_ms", "Communication time",
              "ASTRA Comm time ms, lower is better", baseline)
    plot_reorder(reorder_png, reorder_rows)

    for path in (task_csv, task_png, comm_csv, comm_iter_csv, comm_png, reorder_csv, reorder_png):
        print(f"Wrote {path}")


if __name__ == "__main__":
    main()
