#!/usr/bin/env python3
"""Validate Marshal recovery runs and plot retransmission delay and spurious ratio."""

import argparse
import csv
import re
from pathlib import Path
import numpy as np
import draw_early_retx_alltoall_os1 as common
import matplotlib.pyplot as plt
from matplotlib.patches import Patch

ROOT = common.REPO_ROOT / "simulation/mix/mpeval_nsdi27/h320_alltoall_os1_marshal_recovery"
VARIANTS = [("er8", "ER\nOOD=8"), ("er16", "ER\nOOD=16"),
            ("rack_flow", "Flow\nRACK-TLP"), ("rack_path", "Path\nRACK-TLP"),
            ("rto", "RTO\n4 RTT")]
COUNTS = common.COUNT_FIELDS + ["rack_triggered", "rack_sent", "tlp_triggered", "tlp_sent"]
COLORS = dict(zip(dict(VARIANTS), ["#ff7f0e", "#ffbb78", "#4c78a8", "#72b7b2", "#a9a9a9"]))
HATCHES = dict(zip(dict(VARIANTS), ["", "//", "\\\\", "xx", ".."]))
VARIANTS.append(("er4", "ER\nOOD=4"))
COLORS["er4"] = "#ff7f0e"
HATCHES["er4"] = ""


def collect_one(root, name, expected_flows=2560, algorithm="marshal", allow_incomplete=False):
    folder = root / name / "result"
    row = dict(method=name)
    jct = folder / f"jct_{name}_{algorithm}.txt"
    if allow_incomplete:
        records = [l.split() for l in jct.read_text().splitlines() if l.strip() and not l.startswith("#")]
        if len(records) != 1 or len(records[0]) < 7:
            raise RuntimeError(f"malformed JCT: {jct}")
        total, done = map(int, records[0][1:3])
        if total != expected_flows or not 0 < done <= total:
            raise RuntimeError(f"unexpected flow counts: {jct}")
        row.update(total_flows=total, done_flows=done,
                   jct_ms=int(records[0][6]) / 1e6 if done == total else float("nan"))
    else:
        row.update(common.read_jct(jct, expected_flows))
    row.update(common.read_average_goodput(folder / f"fct_{name}_{algorithm}.txt", row["done_flows"]))
    row.update(common.read_ooostat(folder / f"ooostat_{name}_{algorithm}.txt"))
    text = (folder / f"log_{algorithm}.txt").read_text()
    if common.FATAL_RE.search(text) or not re.search(r"^Duration:", text, re.M):
        raise RuntimeError(f"abnormal log: {folder}")
    summaries = [dict(common.KV_RE.findall(l)) for l in text.splitlines() if l.startswith("[RETX_SUMMARY]")]
    if len(summaries) != row["done_flows"]:
        raise RuntimeError(f"missing flow summaries: {folder}")
    row.update({k: sum(int(s.get(k, 0)) for s in summaries) for k in COUNTS})
    assert row["all_retx"] == sum(row[k] for k in ("early_sent", "rack_sent", "tlp_sent", "rto_sent", "nack_sent"))
    assert row["all_retx"] == row["total_retx"] + row["ignored_repeat_spurious_retx"]
    assert row["total_retx"] == row["actual_loss_retx"] + row["spurious_retx"]
    if name == "rto":
        assert row["all_retx"] == row["rto_sent"]
    if name.startswith("rack"):
        assert row["early_sent"] == 0
    samples = []
    for line in text.splitlines():
        if not line.startswith("[RECOVERY_SAMPLE]"):
            continue
        s = dict(common.KV_RE.findall(line))
        assert int(s["first_tx_ns"]) <= int(s["first_retx_ns"]) <= int(s["ack_ns"])
        assert int(s["drop_reason"]) > 0
        assert int(s["retx_delay_ns"]) == int(s["first_retx_ns"]) - int(s["first_tx_ns"])
        samples.append(dict(method=name, **s))
    assert len({(s['flow'],s['sport'],s['seq']) for s in samples}) == len(samples)
    assert len(samples) <= row["actual_loss_retx"]
    if name == "rto":
        assert all(int(s["retx_delay_ns"]) >= 4 * int(s["base_rtt_ns"]) for s in samples)
    row["lost_original_packets"] = len(samples)
    for key, source in (("retx", "retx_delay_ns"), ("recovery", "recovery_delay_ns")):
        values = np.array([int(s[source]) / 1000 for s in samples])
        row[f"mean_{key}_us"] = float(values.mean()) if len(values) else float("nan")
        row[f"p99_{key}_us"] = float(np.percentile(values, 99)) if len(values) else float("nan")
    row["mean_retx_base_rtts"] = float(np.mean([int(s["retx_delay_ns"])/int(s["base_rtt_ns"]) for s in samples])) if samples else float("nan")
    row["spurious_ratio"] = row["spurious_retx"] / row["total_retx"] if row["total_retx"] else 0
    row["raw_spurious_ratio"] = (row["spurious_retx"] + row["ignored_repeat_spurious_retx"]) / row["all_retx"] if row["all_retx"] else 0
    return row, samples


def write_csv(rows, path):
    with path.open("w", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=list(rows[0]), lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)


def draw_spurious_ratio(rows, figures, colors):
    stem = figures / "nsdi27_marshal_recovery_spurious_ratio_os1"
    fields = ("method", "spurious_retx", "actual_loss_retx", "total_retx",
              "ignored_repeat_spurious_retx", "all_retx", "spurious_ratio", "raw_spurious_ratio")
    records = [dict((key, row[key]) for key in fields) for row in rows]
    for record in records:
        record["spurious_percent"] = 100 * record["spurious_ratio"]
    write_csv(records, stem.with_suffix(".csv"))
    values = [record["spurious_percent"] for record in records]
    fig, ax = plt.subplots(figsize=(3.75, 2.58))
    bars = ax.bar(range(len(rows)), values, color=colors, edgecolor="black",
                  linewidth=.6, width=.65)
    for bar, hatch, value in zip(bars, [HATCHES[r["method"]] for r in rows], values):
        bar.set_hatch(hatch)
        ax.annotate(f"{value:.3g}%", (bar.get_x()+bar.get_width()/2, value),
                    xytext=(0, 3), textcoords="offset points",
                    ha="center", va="bottom", fontsize=9)
    ax.set_xticks(range(len(rows)))
    ax.set_xticklabels([dict(VARIANTS)[r["method"]] for r in rows])
    ax.set_ylabel("Spurious retx. (%)")
    ax.set_ylim(0, max(max(values)*1.25, 0.1))
    ax.grid(axis="y", color="#dddddd", linewidth=.5)
    ax.set_axisbelow(True)
    fig.subplots_adjust(left=.18, right=.99, top=.95, bottom=.24)
    fig.savefig(stem.with_suffix(".pdf"), bbox_inches="tight")
    fig.savefig(stem.with_suffix(".png"), dpi=300, bbox_inches="tight")
    plt.close(fig)
    for suffix in (".pdf", ".png", ".csv"):
        print(stem.with_suffix(suffix).resolve())


def draw_delay_spurious_combined(rows, figures, colors):
    stem = figures / "nsdi27_marshal_recovery_delay_spurious_os1"
    records = [dict(method=r["method"], mean_retx_us=r["mean_retx_us"],
                    spurious_retx=r["spurious_retx"], total_retx=r["total_retx"],
                    spurious_ratio=r["spurious_ratio"],
                    spurious_percent=100*r["spurious_ratio"]) for r in rows]
    write_csv(records, stem.with_suffix(".csv"))
    fig, ax = plt.subplots(figsize=(3.75, 2.58))
    right = ax.twinx()
    x = np.arange(len(rows))
    delays = [r["mean_retx_us"] for r in rows]
    ratios = [r["spurious_percent"] for r in records]
    bars = ax.bar(x, delays, color=colors, edgecolor="black", linewidth=.6, width=.62)
    for bar, row in zip(bars, rows):
        bar.set_hatch(HATCHES[row["method"]])
    ratio_color = "#8b1e3f"
    line, = right.plot(x, ratios, color=ratio_color, linestyle="--", linewidth=1.3,
                       marker="o", markersize=4.5, markerfacecolor="white",
                       markeredgewidth=1.1, clip_on=False, label="Spurious (right)")
    ax.set_xticks(x)
    ax.set_xticklabels([dict(VARIANTS)[r["method"]] for r in rows], fontsize=7)
    ax.set_ylabel("Mean retx. delay (µs)", fontsize=10)
    right.set_ylabel("Spurious retx. (%)", fontsize=10, color=ratio_color)
    right.tick_params(axis="y", colors=ratio_color, labelsize=9)
    right.spines["right"].set_color(ratio_color)
    ax.tick_params(axis="y", labelsize=9)
    # Align 1.5% on the right with 50 us on the left, keeping zero aligned.
    ratio_per_us = 1.5 / 50.0
    delay_top = max(max(delays)*1.2, max(ratios)*1.25/ratio_per_us)
    ax.set_ylim(0, delay_top)
    right.set_ylim(0, delay_top*ratio_per_us)
    ax.set_xlim(-.55, len(rows)-.45)
    ax.grid(axis="y", color="#dddddd", linewidth=.5)
    ax.set_axisbelow(True)
    right.grid(False)
    fig.legend(handles=[Patch(facecolor="#bbbbbb", edgecolor="black", label="Delay (left)"), line],
               loc="upper center", bbox_to_anchor=(.5, 1.0), ncol=2,
               frameon=False, fontsize=8, handlelength=1.8, columnspacing=1.4)
    fig.subplots_adjust(left=.16, right=.84, top=.84, bottom=.25)
    fig.savefig(stem.with_suffix(".pdf"), bbox_inches="tight")
    fig.savefig(stem.with_suffix(".png"), dpi=300, bbox_inches="tight")
    plt.close(fig)
    for suffix in (".pdf", ".png", ".csv"):
        print(stem.with_suffix(suffix).resolve())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input-dir", type=Path, default=ROOT)
    parser.add_argument("--er4-input-dir", type=Path,
                        help="separate experiment root containing er4/result")
    parser.add_argument("--expected-flows", type=int, default=2560)
    parser.add_argument("--delay-only", action="store_true", help="redraw only the retransmission-delay figure")
    parser.add_argument("--combined", action="store_true", help="also draw delay and spurious ratio with two y axes")
    parser.add_argument("--methods", nargs="+", choices=list(dict(VARIANTS)),
                        default=["er8", "er16", "rack_flow", "rack_path", "rto"])
    args = parser.parse_args()
    rows = []
    for name in args.methods:
        source = args.er4_input_dir if name == "er4" and args.er4_input_dir else args.input_dir
        row, _ = collect_one(source, name, args.expected_flows)
        rows.append(row)
    if "er4" in args.methods and "er8" in args.methods:
        COLORS["er8"] = "#ffbb78"
        HATCHES["er8"] = "//"
    figures = args.input_dir / "figures"
    figures.mkdir(exist_ok=True)
    stem = figures / "nsdi27_marshal_recovery_retx_delay_os1"
    write_csv(rows, stem.with_suffix(".csv"))
    common.summary.set_plot_style()
    plt.rcParams.update({"font.size": 9, "axes.labelsize": 12, "xtick.labelsize": 8,
                         "ytick.labelsize": 10, "pdf.fonttype": 42})
    fig, ax = plt.subplots(figsize=(3.75, 2.58))
    values = [r["mean_retx_us"] for r in rows]
    colors = [COLORS[r["method"]] for r in rows]
    bars = ax.bar(range(len(rows)), values, color=colors, edgecolor="black", linewidth=.6, width=.65)
    for bar, row, value in zip(bars, rows, values):
        hatch = HATCHES[row["method"]]
        bar.set_hatch(hatch)
        ax.annotate(f"{value:.1f}",
                    (bar.get_x()+bar.get_width()/2, value),
                    xytext=(0, 4), textcoords="offset points",
                    ha="center", va="bottom", fontsize=11,
                    annotation_clip=False)
    ax.set_xticks(range(len(rows)))
    delay_labels = dict(VARIANTS, rack_flow="RACK-TLP\nflow", rack_path="RACK-TLP\npath")
    ax.set_xticklabels([delay_labels[r["method"]].replace("OOD=", "OOD ")
                        for r in rows], fontsize=8.5)
    ax.set_ylabel("Mean retx. delay (µs)", fontsize=15)
    ax.tick_params(axis="y", labelsize=12.6)
    ax.set_ylim(0, 50)
    ax.set_yticks([0, 20, 40])
    ax.grid(axis="y", color="#dddddd", linewidth=.5)
    ax.set_axisbelow(True)
    fig.subplots_adjust(left=.20, right=.99, top=.89, bottom=.23)
    fig.savefig(stem.with_suffix(".pdf"), bbox_inches="tight")
    fig.savefig(stem.with_suffix(".png"), dpi=300, bbox_inches="tight")
    plt.close(fig)
    for suffix in (".pdf", ".png", ".csv"):
        print(stem.with_suffix(suffix).resolve())
    if not args.delay_only:
        draw_spurious_ratio(rows, figures, colors)
    if args.combined:
        draw_delay_spurious_combined(rows, figures, colors)


if __name__ == "__main__":
    main()
