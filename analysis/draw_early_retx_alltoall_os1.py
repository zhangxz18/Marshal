#!/usr/bin/env python3
"""Validate and draw the All-to-All OS1 early-retransmission threshold sweep."""

from __future__ import annotations

import argparse
import csv
import os
import re
import sys
from pathlib import Path

os.environ.setdefault("MPLCONFIGDIR", "/tmp/matplotlib")

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import matplotlib.ticker as mticker


REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT / "analysis"))
import draw_nsdi27_eval_summary as summary


DEFAULT_INPUT = (
    REPO_ROOT / "simulation/mix/mpeval_nsdi27/h320_alltoall_os_er"
)
ALGORITHMS = [algorithm for algorithm, _label in summary.ALGOS]
LABELS = dict(summary.ALGOS)
MARKERS = ["o", "s", "^", "D", "v", "P"]
SUMMARY_PREFIX = "[RETX_SUMMARY]"
KV_RE = re.compile(r"\b([a-z_]+)=([^\s]+)")
FATAL_RE = re.compile(
    r"fatal|assert(?:ion)?(?: failed)?|aborted|terminate called|"
    r"segmentation fault|simulation ended early",
    re.IGNORECASE,
)
COUNT_FIELDS = [
    "early_triggered",
    "early_sent",
    "early_cancelled",
    "rto_triggered",
    "rto_sent",
    "nack_triggered",
    "nack_sent",
    "all_retx",
    "ignored_repeat_spurious_retx",
    "total_retx",
    "actual_loss_retx",
    "spurious_retx",
    "link_loss_retx",
    "receiver_drop_retx",
]


def read_jct(path: Path, expected_flows: int = 2560) -> dict:
    rows = [
        line.split()
        for line in path.read_text().splitlines()
        if line.strip() and not line.startswith("#")
    ]
    if len(rows) != 1 or len(rows[0]) < 7:
        raise RuntimeError(f"expected exactly one complete JCT row in {path}")
    row = rows[0]
    total_flows = int(row[1])
    done_flows = int(row[2])
    if total_flows != expected_flows or done_flows != total_flows:
        raise RuntimeError(
            f"incomplete JCT in {path}: {done_flows}/{total_flows}"
        )
    return {
        "total_flows": total_flows,
        "done_flows": done_flows,
        "jct_ms": int(row[6]) / 1e6,
    }


def read_average_goodput(path: Path, expected_flows: int = 2560) -> dict:
    goodputs_gbps = []
    for line in path.read_text().splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        fields = line.split()
        if len(fields) < 7:
            raise RuntimeError(f"malformed FCT row in {path}: {line}")
        size_bytes = int(fields[4])
        fct_ns = int(fields[6])
        if fct_ns <= 0:
            raise RuntimeError(f"non-positive FCT in {path}: {line}")
        # bits/ns is numerically equal to Gb/s.
        goodputs_gbps.append(size_bytes * 8.0 / fct_ns)
    if len(goodputs_gbps) != expected_flows:
        raise RuntimeError(
            f"expected {expected_flows} FCT rows in {path}, got {len(goodputs_gbps)}"
        )
    return {
        "average_goodput_gbps": sum(goodputs_gbps) / len(goodputs_gbps),
    }


def read_ooostat(path: Path) -> dict:
    lines = path.read_text().splitlines()
    required_sections = {
        "# degree_hist value count",
        "# buffer_hist value count",
        "# qp_degree_hist value count",
    }
    missing = required_sections - set(lines)
    if missing:
        raise RuntimeError(f"incomplete OOD histogram in {path}: {sorted(missing)}")
    if len(lines) < 2:
        raise RuntimeError(f"missing OOD summary in {path}")
    header = lines[0].split()
    values = lines[1].split()
    if len(header) != len(values):
        raise RuntimeError(f"malformed OOD summary in {path}")
    record = dict(zip(header, values))
    degree_start = lines.index("# degree_hist value count") + 1
    degree_end = lines.index("# buffer_hist value count")
    maximum = 0
    for line in lines[degree_start:degree_end]:
        fields = line.split()
        if len(fields) == 2 and int(fields[1]) > 0:
            maximum = max(maximum, int(fields[0]))
    return {
        "p99_ood": float(record["ooo_degree_p99"]),
        "max_ood": maximum,
    }


def read_log(path: Path, expected_threshold: int, expected_flows: int = 2560) -> dict:
    text = path.read_text()
    fatal = FATAL_RE.search(text)
    if fatal:
        raise RuntimeError(f"fatal marker {fatal.group(0)!r} in {path}")
    if not any(line.startswith("Duration:") for line in text.splitlines()):
        raise RuntimeError(f"missing normal Duration footer in {path}")
    totals = {field: 0 for field in COUNT_FIELDS}
    summaries = 0
    for line in text.splitlines():
        if not line.startswith(SUMMARY_PREFIX):
            continue
        values = dict(KV_RE.findall(line))
        if int(values["threshold_pkts"]) != expected_threshold:
            raise RuntimeError(f"threshold mismatch in {path}: {line}")
        for field in COUNT_FIELDS:
            totals[field] += int(values[field])
        summaries += 1
    if summaries != expected_flows:
        raise RuntimeError(f"expected {expected_flows} RETX summaries in {path}, got {summaries}")
    if totals["all_retx"] != (
        totals["early_sent"] + totals["rto_sent"] + totals["nack_sent"]
    ):
        raise RuntimeError(f"retransmission reason totals disagree in {path}")
    if totals["all_retx"] != (
        totals["total_retx"] + totals["ignored_repeat_spurious_retx"]
    ):
        raise RuntimeError(f"excluded retransmission totals disagree in {path}")
    if totals["total_retx"] != (
        totals["actual_loss_retx"] + totals["spurious_retx"]
    ):
        raise RuntimeError(f"ground-truth retransmission totals disagree in {path}")
    totals["summary_flows"] = summaries
    totals["spurious_ratio"] = (
        totals["spurious_retx"] / totals["total_retx"]
        if totals["total_retx"]
        else 0.0
    )
    return totals


def collect(input_dir: Path, thresholds: list[int], expected_flows: int = 2560) -> list[dict]:
    rows = []
    for threshold in thresholds:
        name = f"threshold{threshold}"
        result_dir = input_dir / name / "result"
        for algorithm in ALGORITHMS:
            row = {
                "threshold_pkts": threshold,
                "algorithm": algorithm,
                "label": LABELS[algorithm],
            }
            row.update(
                read_jct(result_dir / f"jct_{name}_{algorithm}.txt", expected_flows)
            )
            row.update(
                read_average_goodput(
                    result_dir / f"fct_{name}_{algorithm}.txt", expected_flows
                )
            )
            row.update(
                read_ooostat(result_dir / f"ooostat_{name}_{algorithm}.txt")
            )
            row.update(read_log(result_dir / f"log_{algorithm}.txt", threshold, expected_flows))
            rows.append(row)

    for threshold in thresholds:
        threshold_rows = [
            row for row in rows if row["threshold_pkts"] == threshold
        ]
        ecmp_jct = next(
            row["jct_ms"]
            for row in threshold_rows
            if row["algorithm"] == "ecmp"
        )
        ecmp_goodput = next(
            row["average_goodput_gbps"]
            for row in threshold_rows
            if row["algorithm"] == "ecmp"
        )
        for row in threshold_rows:
            row["speedup"] = ecmp_jct / row["jct_ms"]
            row["relative_goodput"] = (
                row["average_goodput_gbps"] / ecmp_goodput
            )
    return rows


def write_csv(rows: list[dict], path: Path) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    fields = [
        "threshold_pkts",
        "algorithm",
        "label",
        "jct_ms",
        "speedup",
        "average_goodput_gbps",
        "relative_goodput",
        "p99_ood",
        "max_ood",
        "total_flows",
        "done_flows",
        "summary_flows",
        *COUNT_FIELDS,
        "spurious_ratio",
    ]
    with path.open("w", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=fields, extrasaction="ignore")
        writer.writeheader()
        writer.writerows(rows)


def write_reference_os1_os4_metrics(path: Path) -> None:
    """Record the untouched paper-reference metrics requested for handoff."""
    reference_root = REPO_ROOT / "simulation/mix/mpeval_nsdi27"
    scenarios = [
        ("OS1", "h320_alltoall_os1_s1"),
        ("OS4", "h320_alltoall_os4_prune_s1"),
    ]
    rows = []
    for topology, scenario in scenarios:
        result_dir = reference_root / scenario / "result"
        scenario_rows = []
        for algorithm in ALGORITHMS:
            jct = read_jct(result_dir / f"jct_{scenario}_{algorithm}.txt")
            ood = read_ooostat(
                result_dir / f"ooostat_{scenario}_{algorithm}.txt"
            )
            scenario_rows.append(
                {
                    "source": "existing_reference_without_early_retx_loss",
                    "topology": topology,
                    "scenario": scenario,
                    "algorithm": algorithm,
                    "label": LABELS[algorithm],
                    "jct_ms": jct["jct_ms"],
                    "p99_ood": ood["p99_ood"],
                    "max_ood": ood["max_ood"],
                }
            )
        ecmp_jct = next(
            row["jct_ms"]
            for row in scenario_rows
            if row["algorithm"] == "ecmp"
        )
        for row in scenario_rows:
            row["speedup"] = ecmp_jct / row["jct_ms"]
        rows.extend(scenario_rows)

    fields = [
        "source",
        "topology",
        "scenario",
        "algorithm",
        "label",
        "jct_ms",
        "speedup",
        "p99_ood",
        "max_ood",
    ]
    with path.open("w", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=fields)
        writer.writeheader()
        writer.writerows(rows)


def draw(rows: list[dict], output_base: Path, thresholds: list[int]) -> None:
    summary.set_plot_style()
    font_multiplier = 1.2
    threshold_positions = {
        threshold: position for position, threshold in enumerate(thresholds)
    }
    plt.rcParams.update(
        {
            "font.size": 7.75 * font_multiplier,
            "axes.labelsize": 12.5 * font_multiplier,
            "legend.fontsize": 9.75 * font_multiplier,
            "xtick.labelsize": 10.5 * font_multiplier,
            "ytick.labelsize": 10.5 * font_multiplier,
        }
    )
    fig, ax = plt.subplots(figsize=(3.75, 2.58))
    for index, (algorithm, label) in enumerate(summary.ALGOS):
        points = sorted(
            (row for row in rows if row["algorithm"] == algorithm),
            key=lambda row: row["threshold_pkts"],
        )
        plot_style = {
            "linestyle": "-",
            "markersize": 5.8,
            "markerfacecolor": summary.COLORS[index],
            "markeredgecolor": "black",
            "markeredgewidth": 0.45,
            "linewidth": 1.7,
            "zorder": 3 + index,
        }
        if algorithm == "marshal":
            # Marshal and ECMP can both be exactly zero.  A larger orange
            # circle remains visible around the smaller ECMP square.
            plot_style.update(markersize=8.0, linewidth=2.5, zorder=5)
        elif algorithm == "ecmp":
            # The hollow dashed overlay exposes both coincident series without
            # moving either data point away from its true value.
            plot_style.update(
                linestyle=(0, (3.0, 2.0)),
                markersize=5.6,
                markerfacecolor="none",
                markeredgecolor=summary.COLORS[index],
                markeredgewidth=1.1,
                linewidth=1.7,
                zorder=6,
            )
        ax.plot(
            [threshold_positions[row["threshold_pkts"]] for row in points],
            [100.0 * row["spurious_ratio"] for row in points],
            color=summary.COLORS[index],
            marker=MARKERS[index],
            label=label,
            **plot_style,
        )
    ax.set_xlabel("Retx. threshold (pkts)")
    ax.set_ylabel("Spurious retx. (%)")
    ax.set_xticks(range(len(thresholds)))
    ax.set_xticklabels([str(threshold) for threshold in thresholds])
    ax.grid(axis="both", color="#dddddd", linewidth=0.45, zorder=0)
    ax.set_axisbelow(True)
    for spine in ax.spines.values():
        spine.set_visible(True)
    handles, labels = ax.get_legend_handles_labels()
    fig.legend(
        handles,
        labels,
        loc="upper center",
        bbox_to_anchor=(0.56, 0.995),
        ncol=3,
        frameon=False,
        columnspacing=1.0,
        handlelength=1.8,
    )
    fig.subplots_adjust(left=0.18, right=0.985, bottom=0.17, top=0.79)
    output_base.parent.mkdir(parents=True, exist_ok=True)
    fig.savefig(output_base.with_suffix(".pdf"), bbox_inches="tight")
    fig.savefig(output_base.with_suffix(".png"), dpi=300, bbox_inches="tight")
    plt.close(fig)


def write_speedup_csv(rows: list[dict], path: Path) -> None:
    fields = ["threshold_pkts", "algorithm", "label", "jct_ms", "speedup"]
    with path.open("w", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=fields, extrasaction="ignore")
        writer.writeheader()
        writer.writerows(rows)


def write_goodput_csv(rows: list[dict], path: Path) -> None:
    fields = [
        "threshold_pkts",
        "algorithm",
        "label",
        "average_goodput_gbps",
        "relative_goodput",
    ]
    with path.open("w", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=fields, extrasaction="ignore")
        writer.writeheader()
        writer.writerows(rows)


def draw_relative_metric(
    rows: list[dict], output_base: Path, thresholds: list[int],
    value_key: str, ylabel: str, baseline: float | None = 1.0,
    note: str = "",
) -> None:
    summary.set_plot_style()
    font_multiplier = 1.2
    threshold_positions = {
        threshold: position for position, threshold in enumerate(thresholds)
    }
    plt.rcParams.update(
        {
            "font.size": 7.75 * font_multiplier,
            "axes.labelsize": 12.5 * font_multiplier,
            "legend.fontsize": 9.75 * font_multiplier,
            "xtick.labelsize": 10.5 * font_multiplier,
            "ytick.labelsize": 10.5 * font_multiplier,
        }
    )
    fig, ax = plt.subplots(figsize=(3.75, 2.58))
    for index, (algorithm, label) in enumerate(summary.ALGOS):
        points = sorted(
            (row for row in rows if row["algorithm"] == algorithm),
            key=lambda row: row["threshold_pkts"],
        )
        if not points:
            continue
        ax.plot(
            [threshold_positions[row["threshold_pkts"]] for row in points],
            [row[value_key] for row in points],
            color=summary.COLORS[index],
            marker=MARKERS[index],
            markersize=5.8,
            markerfacecolor=summary.COLORS[index],
            markeredgecolor="black",
            markeredgewidth=0.45,
            linewidth=1.7,
            label=label,
            zorder=3 + index,
        )
    if baseline is not None:
        ax.axhline(baseline, color="#666666", linewidth=0.8, linestyle="--", zorder=1)
    values = [row[value_key] for row in rows]
    padding = max(0.04, (max(values) - min(values)) * 0.10)
    ax.set_ylim(min(values) - padding, max(values) + padding)
    ax.yaxis.set_major_locator(mticker.MaxNLocator(nbins=5, min_n_ticks=4))
    ax.set_xlabel("OOD threshold (packets)")
    ax.set_ylabel(ylabel)
    ax.set_xticks(range(len(thresholds)))
    ax.set_xticklabels([str(threshold) for threshold in thresholds])
    ax.grid(axis="both", color="#dddddd", linewidth=0.45, zorder=0)
    ax.set_axisbelow(True)
    for spine in ax.spines.values():
        spine.set_visible(True)
    handles, labels = ax.get_legend_handles_labels()
    fig.legend(
        handles,
        labels,
        loc="upper center",
        bbox_to_anchor=(0.56, 0.995),
        ncol=3,
        frameon=False,
        columnspacing=1.0,
        handlelength=1.8,
    )
    fig.subplots_adjust(left=0.18, right=0.985, bottom=0.17, top=0.79)
    if note:
        fig.text(0.5, -0.055, note, ha="center", va="top", fontsize=7)
    output_base.parent.mkdir(parents=True, exist_ok=True)
    fig.savefig(output_base.with_suffix(".pdf"), bbox_inches="tight")
    fig.savefig(output_base.with_suffix(".png"), dpi=300, bbox_inches="tight")
    plt.close(fig)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input-dir", type=Path, default=DEFAULT_INPUT)
    parser.add_argument("--thresholds", nargs="+", type=int, default=[8, 16, 32])
    parser.add_argument(
        "--output-base",
        type=Path,
        default=DEFAULT_INPUT / "figures/nsdi27_early_retx_spurious_ratio_os1",
    )
    args = parser.parse_args()
    rows = collect(args.input_dir, args.thresholds)
    csv_path = args.output_base.with_suffix(".csv")
    speedup_output_base = (
        args.output_base.parent / "nsdi27_early_retx_jct_speedup_os1"
    )
    speedup_csv_path = speedup_output_base.with_suffix(".csv")
    goodput_output_base = (
        args.output_base.parent / "nsdi27_early_retx_relative_goodput_os1"
    )
    goodput_csv_path = goodput_output_base.with_suffix(".csv")
    reference_csv_path = (
        args.output_base.parent / "nsdi27_alltoall_os1_os4_reference_metrics.csv"
    )
    write_csv(rows, csv_path)
    write_speedup_csv(rows, speedup_csv_path)
    write_goodput_csv(rows, goodput_csv_path)
    write_reference_os1_os4_metrics(reference_csv_path)
    draw(rows, args.output_base, args.thresholds)
    draw_relative_metric(
        rows, speedup_output_base, args.thresholds, "speedup", "JCT speedup"
    )
    draw_relative_metric(
        rows,
        goodput_output_base,
        args.thresholds,
        "relative_goodput",
        "Relative goodput",
    )
    for path in (
        args.output_base.with_suffix(".pdf"),
        args.output_base.with_suffix(".png"),
        csv_path,
        speedup_output_base.with_suffix(".pdf"),
        speedup_output_base.with_suffix(".png"),
        speedup_csv_path,
        goodput_output_base.with_suffix(".pdf"),
        goodput_output_base.with_suffix(".png"),
        goodput_csv_path,
        reference_csv_path,
    ):
        print(path.resolve())


if __name__ == "__main__":
    main()
