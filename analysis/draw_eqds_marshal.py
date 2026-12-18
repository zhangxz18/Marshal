#!/usr/bin/env python3
"""Plot validated EQDS RTS versus Marshal JCT and NIC-level OOD."""
import argparse
import csv
import io
import os
from pathlib import Path
import sys
os.environ.setdefault("MPLCONFIGDIR", "/tmp/matplotlib")
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.ticker import MaxNLocator
import numpy as np
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from tools.run_eqds import SCENARIOS, DEFAULT_OUTPUT, collect_one, write_new


def draw_compact(rows, eqds_label):
    """Stacked panels matching the link-rate churn PDF's physical height."""
    fig, axes = plt.subplots(2, 1, sharex=True, figsize=(4.4, 191.99952697753906 / 72))
    colors = ["#F58518", "#4C78A8"]
    x = np.array([0, 1, 2.4, 3.4, 4.8, 5.8])
    width = .32
    for j, algo in enumerate(("marshal", "eqds")):
        data = [next(r for r in rows if r["scenario"] == s and r["algorithm"] == algo)
                for s in SCENARIOS]
        pos = x + (j - .5) * width
        axes[0].bar(pos, [r["relative_jct"] for r in data], width,
                    color=colors[j], edgecolor="black", linewidth=.35)
        axes[1].bar(pos, [r["ood_max"] for r in data], width,
                    color=colors[j], alpha=.3, edgecolor="black", linewidth=.35)
        axes[1].bar(pos, [r["ood_p99"] for r in data], width,
                    color=colors[j], edgecolor="black", linewidth=.35)
    axes[0].set_ylim(0, max(r["relative_jct"] for r in rows) * 1.15)
    axes[0].yaxis.set_major_locator(MaxNLocator(nbins=4))
    axes[0].set_ylabel("Relative JCT", fontsize=11)
    axes[0].axhline(1, color="#666666", linestyle="--", linewidth=.7)
    axes[1].set_ylabel("NIC OOD\n(packets)", fontsize=10)
    axes[1].set_ylim(0, max(1, max(r["ood_max"] for r in rows) * 1.08))
    axes[1].yaxis.set_major_locator(MaxNLocator(nbins=4, integer=True))
    axes[1].text(.98, .97, "solid: p99 / pale: max", transform=axes[1].transAxes,
                 ha="right", va="top", fontsize=8)
    for ax in axes:
        ax.set_xticks(x)
        ax.set_xticklabels(["OS1", "OS4"] * 3, fontsize=9)
        ax.tick_params(axis="x", length=0, pad=3)
        ax.tick_params(axis="y", labelsize=10)
        for boundary in (1.7, 4.1):
            ax.axvline(boundary, color="#dddddd", linewidth=.5)
        ax.set_xlim(-.65, 6.45)
        ax.spines["top"].set_visible(False)
        ax.spines["right"].set_visible(False)
        ax.grid(axis="y", alpha=.25, linewidth=.5)
        ax.set_axisbelow(True)
    axes[0].tick_params(axis="x", labelbottom=False)
    for center, label in zip((.5, 2.9, 5.3), ("All-to-All", "Incast", "Permutation")):
        axes[1].annotate(label, (center, 0), xycoords=axes[1].get_xaxis_transform(),
                         xytext=(0, -22), textcoords="offset points",
                         ha="center", va="top", fontsize=9)
    fig.align_ylabels(axes)
    fig.legend([plt.Rectangle((0, 0), 1, 1, color=c) for c in colors],
               ["Marshal", eqds_label], loc="upper center", ncol=2,
               frameon=False, fontsize=10, bbox_to_anchor=(.56, 1.01))
    fig.subplots_adjust(left=.20, right=.98, bottom=.20, top=.86, hspace=.24)
    return fig


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input-dir", type=Path, default=DEFAULT_OUTPUT)
    parser.add_argument("--output-base", type=Path)
    parser.add_argument("--compact", action="store_true", help="two-panel compact layout")
    args = parser.parse_args()
    stem = "eqds_rts_marshal_jct_ood" + ("_compact" if args.compact else "")
    base = args.output_base or args.input_dir / "figures" / stem
    targets = [base.with_suffix(ext) for ext in (".pdf", ".png", ".csv")]
    if any(p.exists() for p in targets):
        raise FileExistsError("Figure exists; choose a new --output-base to redraw")
    rows = [collect_one(args.input_dir, s, a) for s in SCENARIOS for a in ("marshal", "eqds")]
    plt.rcParams.update({"font.family": "DejaVu Sans", "font.size": 9,
                         "pdf.fonttype": 42, "ps.fonttype": 42, "axes.linewidth": .6})
    eqds_config = args.input_dir / SCENARIOS[0] / "config" / f"config_{SCENARIOS[0]}_eqds.txt"
    settings = dict(line.split(None, 1) for line in eqds_config.read_text().splitlines()
                    if line.strip() and not line.lstrip().startswith("#") and len(line.split()) >= 2)
    eqds_label = "EQDS (RTS, htsim spray)" if settings.get("MULTIPATH_PATH_SELECTION") == "101" else "EQDS (RTS)"
    if args.compact:
        baselines = {r["scenario"]: r["jct_ms"] for r in rows if r["algorithm"] == "eqds"}
        for row in rows:
            baseline = baselines[row["scenario"]]
            if baseline <= 0:
                raise ValueError(f"Invalid EQDS JCT: {row['scenario']}")
            row["eqds_jct_ms"] = baseline
            row["relative_jct"] = row["jct_ms"] / baseline
        fig = draw_compact(rows, eqds_label)
    else:
        fig, axes = plt.subplots(2, 6, figsize=(12, 3.7))
        colors = ["#F58518", "#4C78A8"]
        for col, scenario in enumerate(SCENARIOS):
            data = [r for r in rows if r["scenario"] == scenario]
            x = np.arange(2)
            axes[0, col].bar(x, [r["jct_ms"] for r in data], color=colors, edgecolor="black", linewidth=.4)
            axes[1, col].bar(x, [r["ood_max"] for r in data], color=colors, alpha=.35, edgecolor="black", linewidth=.4)
            axes[1, col].bar(x, [r["ood_p99"] for r in data], color=colors, edgecolor="black", linewidth=.4)
            axes[1, col].yaxis.set_major_locator(MaxNLocator(nbins=4, integer=True))
            if max(r["ood_max"] for r in data) == 0:
                axes[1, col].set_ylim(0, 1)
                axes[1, col].text(.5, .45, "0", transform=axes[1, col].transAxes,
                                  ha="center", color="#555555")
            workload = "All-to-All" if "alltoall" in scenario else "Incast" if "incast" in scenario else "Permutation"
            axes[0, col].set_title(workload + "\n" + ("OS4 (pruned)" if "os4" in scenario else "OS1"), fontsize=9)
            for row in range(2):
                ax = axes[row, col]
                ax.set_xticks(x); ax.set_xticklabels([]); ax.tick_params(axis="x", length=0)
                ax.spines["top"].set_visible(False); ax.spines["right"].set_visible(False)
                ax.grid(axis="y", alpha=.25, linewidth=.5); ax.set_axisbelow(True)
                ax.set_ylim(bottom=0)
        axes[0, 0].set_ylabel("JCT (ms)")
        axes[1, 0].set_ylabel("NIC OOD (packets)")
        handles = [plt.Rectangle((0,0),1,1,color=c) for c in colors]
        handles += [plt.Rectangle((0,0),1,1,color="gray",alpha=a) for a in (1,.35)]
        fig.legend(handles, ["Marshal", eqds_label, "p99", "max"], loc="upper center", ncol=4, frameon=False)
        fig.tight_layout(rect=(0,0,1,.91), w_pad=1.0, h_pad=1.3)
    base.parent.mkdir(parents=True, exist_ok=True)
    for path in targets[:2]:
        with path.open("xb") as stream:
            fig.savefig(stream, format=path.suffix[1:], dpi=300,
                        bbox_inches=None if args.compact else "tight")
    plt.close(fig)
    output = io.StringIO(); writer = csv.DictWriter(output, fieldnames=list(rows[0]))
    writer.writeheader(); writer.writerows(rows); write_new(targets[2], output.getvalue())
    print(base)


if __name__ == "__main__":
    main()
