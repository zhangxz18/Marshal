#!/usr/bin/env python3
"""Validate and plot the OS1 transport recovery experiment, including AR ER8."""
import argparse
import csv
from pathlib import Path
import numpy as np
from draw_marshal_recovery import collect_one, write_csv, common, plt

ALGORITHMS = ["marshal", "ecmp", "mprdma", "falcon", "nscc", "adaptive"]
LABELS = ["Marshal", "ECMP", "MP-RDMA", "Falcon", "UET", "AR"]
METHODS = dict(marshal="ER4", ecmp="single-retx SR", mprdma="ACK-gap64 recovery",
               falcon="path RACK-TLP", nscc="dynamic OOO+RTO", adaptive="ER8")
DEFAULT = common.REPO_ROOT / "simulation/mix/mpeval_nsdi27/h320_alltoall_os1_transport_recovery_rto100"


def collect(root, algo, count=2560, allow_incomplete=False):
    row, samples = collect_one(root, "alltoall", count, algorithm=algo, allow_incomplete=allow_incomplete)
    row.update(algorithm=algo, method=METHODS[algo])
    if algo == "ecmp":
        log = root / "alltoall/result/log_ecmp.txt"
        with log.open() as stream:
            for line in stream:
                if line.startswith("[IRN_SUMMARY]"):
                    fields = dict(common.KV_RE.findall(line))
                    row["method"] = f"IRN ACK-bitmap ({int(fields['rto_ns']) / 1000:g}us RTO)"
                    break
    for reason in ("early", "rto", "rack", "tlp", "nack"):
        values = [int(s["retx_delay_ns"]) / 1000 for s in samples if s["reason"] == reason]
        row[f"lost_original_{reason}_count"] = len(values)
        row[f"lost_original_{reason}_mean_us"] = float(np.mean(values)) if values else float("nan")
    if row["actual_loss_retx"] and not samples:
        raise RuntimeError(f"missing true-loss retransmission delay samples: {algo}")
    if row["nack_sent"] and algo != "adaptive":
        raise RuntimeError(f"unexpected NACK recovery: {algo}")
    return row


def draw(root, count=2560, allow_incomplete_uet=False):
    # Old five-transport folders remain redrawable without inventing AR data.
    algorithms = ALGORITHMS if (root / "alltoall/config/config_alltoall_adaptive.txt").exists() else ALGORITHMS[:-1]
    rows = [collect(root, algo, count, allow_incomplete=allow_incomplete_uet and algo == "nscc") for algo in algorithms]
    figures = root / "figures"
    figures.mkdir(parents=True, exist_ok=True)
    csv = figures / "nsdi27_transport_recovery_os1.csv"
    write_csv(rows, csv)
    draw_combined(rows, figures)
    print(csv.resolve())

def draw_combined(rows, figures):
    """Single panel: delay bars on the left, unconnected ratio dots on the right."""
    plt.rcParams.update({"font.family": "DejaVu Sans", "pdf.fonttype": 42, "ps.fonttype": 42})
    # Match the ER reference's actual PDF MediaBox (its 3.75x2.58 canvas
    # expands with bbox_inches='tight'). Keep this output canvas fixed.
    fig, left = plt.subplots(figsize=(283.22876 / 72, 199.50513 / 72))
    fig.subplots_adjust(left=.145, right=.85, bottom=.20, top=.86)
    right = left.twinx()
    orange, blue = "#e67e22", "#1685b2"
    x = np.arange(len(rows))
    delays = [float(r["mean_retx_us"]) for r in rows]
    ratios = [float(r["spurious_ratio"]) * 100 for r in rows]
    style = {algo: (common.summary.COLORS[i], common.summary.HATCHES[i])
             for i, (algo, _) in enumerate(common.summary.ALGOS)}
    delay = left.bar(x, delays, width=.58,
                     color=[style[r["algorithm"]][0] for r in rows],
                     edgecolor="#333333", linewidth=.45, zorder=3)
    from matplotlib.patches import Patch
    delay_key = Patch(facecolor="#bbbbbb", edgecolor="black", linewidth=.45,
                      label="Mean retx. delay")
    # White fill keeps the independent ratio markers readable on every bar.
    spurious = right.scatter(x, ratios, s=31, facecolor="white", edgecolor="#202020",
                             linewidth=1.15, label="Spurious retx. ratio", zorder=4, clip_on=False)
    labels = dict(zip(ALGORITHMS, LABELS))
    left.set_xticks(x)
    recovery_labels = {"marshal": "ER-4", "ecmp": "SR", "mprdma": "Bitmap",
                       "falcon": "RACK-TLP", "nscc": "ER", "adaptive": "ER-8"}
    left.set_xticklabels([labels[r["algorithm"]] for r in rows], fontsize=8,
                        fontfamily="DejaVu Sans", fontweight="normal", fontstyle="normal")
    for position, row in zip(x, rows):
        left.annotate(recovery_labels[row["algorithm"]],
                      xy=(position, 0), xycoords=left.get_xaxis_transform(),
                      xytext=(0, -20), textcoords="offset points",
                      ha="center", va="top", fontsize=7, fontfamily="DejaVu Sans",
                      fontweight="normal", fontstyle="normal", annotation_clip=False)
    left.tick_params(axis="x", length=0, pad=8)
    left.set_xlim(-.55, len(rows) - .45)
    left.set_ylabel("Mean retx. delay (µs)", fontsize=10.5, labelpad=4)
    ordered = sorted(delays)
    reference = ordered[-2] if len(rows) > 1 and ordered[-1] > 3 * ordered[-2] else ordered[-1]
    target = max(reference * 1.15, .01)
    step = 10 ** np.floor(np.log10(target)) / 2
    upper = np.ceil(target / step) * step
    left.set_ylim(0, upper)
    left.yaxis.set_major_locator(plt.MaxNLocator(nbins=3, min_n_ticks=2))
    for i, value in enumerate(delays):
        if value <= upper:
            continue
        for offset in (-.04, .01):
            left.plot([i-.275, i+.275], [upper*(.90+offset), upper*(.96+offset)],
                      color="white", linewidth=2, zorder=4)
        left.annotate(f"{value:,.1f}", (i, upper), xytext=(0, 4),
                      textcoords="offset points", ha="center", va="bottom",
                      fontsize=10, color=blue, annotation_clip=False)
    right.set_ylim(0, 105)
    right.set_yticks([0, 50, 100])
    right.set_ylabel("Spurious retx. (%)", fontsize=10.5, labelpad=4)
    left.tick_params(axis="y", labelsize=9, width=.7, length=3)
    right.tick_params(axis="y", labelsize=9, width=.7, length=3)
    for ax in (left, right):
        ax.spines["top"].set_visible(False)
        for spine in ax.spines.values():
            spine.set_linewidth(.7)
    right.spines["left"].set_visible(False)
    left.grid(axis="y", color="#e2e2e2", linewidth=.55)
    left.set_axisbelow(True)
    fig.legend(handles=[delay_key, spurious], loc="upper center", bbox_to_anchor=(.5, .985),
               frameon=False, fontsize=9.5, handlelength=1.2, ncol=2, columnspacing=1.0)
    for ext in ("pdf", "png"):
        path = figures / f"nsdi27_transport_recovery_combined_os1.{ext}"
        fig.savefig(path, dpi=300)
        print(path.resolve())
    plt.close(fig)


def draw_stacked(rows, figures):
    """Alternative layout: aligned metric panels sharing transport positions."""
    plt.rcParams.update({"font.family": "DejaVu Sans", "pdf.fonttype": 42, "ps.fonttype": 42})
    colors = dict(zip(ALGORITHMS, ["#ff7f0e", "#4c78a8", "#e45756", "#9d755d", "#72b7b2", "#b279a2"]))
    labels = dict(zip(ALGORITHMS, LABELS))
    x = np.arange(len(rows))
    fig, (top, bottom) = plt.subplots(2, 1, sharex=True, figsize=(4.8, 3.5))
    fig.subplots_adjust(left=.19, right=.97, bottom=.14, top=.97, hspace=.28)
    ratios = [float(r["spurious_ratio"]) * 100 for r in rows]
    delays = [float(r["mean_retx_us"]) for r in rows]
    ordered = sorted(delays)
    reference = ordered[-2] if len(rows) > 1 and ordered[-1] > 3 * ordered[-2] else ordered[-1]
    target = max(reference * 1.15, .01)
    step = 10 ** np.floor(np.log10(target)) / 2
    upper = np.ceil(target / step) * step
    for ax, values in ((top, ratios), (bottom, delays)):
        ax.bar(x, values, width=.58, color=[colors[r["algorithm"]] for r in rows],
               edgecolor="black", linewidth=.6, zorder=3)
        ax.set_xlim(-.55, len(rows) - .45)
        ax.grid(axis="y", linestyle=":", alpha=.35)
        ax.set_axisbelow(True)
        ax.tick_params(axis="y", labelsize=11)
        ax.spines["top"].set_visible(False)
        ax.spines["right"].set_visible(False)
    top.set_ylim(0, 105)
    top.set_yticks([0, 50, 100])
    top.set_ylabel("Spurious\nretx. (%)", fontsize=12)
    top.tick_params(axis="x", bottom=False)
    bottom.set_ylim(0, upper)
    bottom.yaxis.set_major_locator(plt.MaxNLocator(nbins=3, min_n_ticks=2))
    bottom.set_ylabel("Mean retx.\ndelay (µs)", fontsize=12)
    bottom.set_xticks(x)
    bottom.set_xticklabels([labels[r["algorithm"]] for r in rows], fontsize=10)
    for i, value in enumerate(delays):
        if value <= upper:
            continue
        for offset in (-.04, .01):
            bottom.plot([i - .29, i + .29],
                        [upper * (.90 + offset), upper * (.96 + offset)],
                        color="white", linewidth=2, zorder=4)
        bottom.annotate(f"{value:,.1f}", (i, upper), xytext=(0, 3),
                        textcoords="offset points", ha="center", va="bottom",
                        fontsize=10, annotation_clip=False)
    for ext in ("pdf", "png"):
        path = figures / f"nsdi27_transport_recovery_stacked_os1.{ext}"
        fig.savefig(path, dpi=300)
        print(path.resolve())
    plt.close(fig)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input-dir", type=Path, default=DEFAULT)
    parser.add_argument("--expected-flows", type=int, default=2560)
    parser.add_argument("--plot-only", action="store_true",
                        help="redraw the existing summary CSV without recollecting or replacing its data")
    parser.add_argument("--allow-incomplete-uet", action="store_true",
                        help="use available UET results, retaining actual completion counts and NaN for incomplete JCT")
    args = parser.parse_args()
    if args.plot_only:
        figures = args.input_dir.resolve() / "figures"
        with (figures / "nsdi27_transport_recovery_os1.csv").open() as stream:
            draw_combined(list(csv.DictReader(stream)), figures)
    else:
        draw(args.input_dir.resolve(), args.expected_flows, args.allow_incomplete_uet)
