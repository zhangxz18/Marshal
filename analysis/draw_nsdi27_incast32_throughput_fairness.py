#!/usr/bin/env python3
"""Draw per-flow throughput and fairness for the 32-to-1 incast experiment."""

import argparse
import csv
import os
from pathlib import Path

os.environ.setdefault("MPLCONFIGDIR", "/tmp/matplotlib")

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import matplotlib.ticker as mticker
import numpy as np

import draw_nsdi27_eval_summary as summary


REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_EXPERIMENT = REPO_ROOT / "simulation/mix/mpeval_nsdi27/h320_incast_os1_s1"
DEFAULT_OUTPUT = (
    REPO_ROOT
    / "simulation/mix/mpeval_nsdi27/figures"
    / "nsdi27_incast32_throughput_fairness"
)


def read_flows(path: Path):
    rows = []
    with path.open() as stream:
        for line in stream:
            if not line.strip() or line.startswith("#"):
                continue
            fields = line.split()
            if len(fields) < 7:
                continue
            size_bytes = int(fields[4])
            fct_ns = int(fields[6])
            rows.append(
                {
                    "source": fields[0],
                    "destination": fields[1],
                    "flow_size_bytes": size_bytes,
                    "fct_ms": fct_ns / 1e6,
                    # One bit/ns is one Gb/s.
                    "throughput_gbps": size_bytes * 8.0 / fct_ns,
                }
            )
    if len(rows) != 32:
        raise RuntimeError(f"expected 32 completed flows in {path}, got {len(rows)}")
    return rows


def collect(experiment_dir: Path):
    scenario = experiment_dir.name
    result_dir = experiment_dir / "result"
    groups = []
    flow_rows = []
    summary_rows = []
    for algo, label in summary.ALGOS:
        path = result_dir / f"fct_{scenario}_{algo}.txt"
        flows = read_flows(path)
        raw_values = np.asarray([row["throughput_gbps"] for row in flows])
        mean = float(np.mean(raw_values))
        values = raw_values / mean
        jain = raw_values.sum() ** 2 / (
            len(raw_values) * np.square(raw_values).sum()
        )
        groups.append(
            {
                "algorithm": algo,
                "label": label,
                "values": values,
                "jain": float(jain),
            }
        )
        for flow, normalized in zip(flows, values):
            flow_rows.append(
                {
                    "algorithm": algo,
                    "label": label,
                    **flow,
                    "normalized_throughput": float(normalized),
                }
            )
        summary_rows.append(
            {
                "algorithm": algo,
                "label": label,
                "mean_throughput_gbps": mean,
                "min_normalized_throughput": np.min(values),
                "max_normalized_throughput": np.max(values),
                "jain_fairness": jain,
            }
        )
    return groups, flow_rows, summary_rows


def write_csv(rows, path: Path):
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=rows[0].keys())
        writer.writeheader()
        writer.writerows(rows)


def draw(groups, output_base: Path):
    summary.set_plot_style()
    plt.rcParams.update(
        {
            "font.size": 10.0,
            "axes.labelsize": 14.0,
            "legend.fontsize": 9.5,
            "xtick.labelsize": 12.0,
            "ytick.labelsize": 12.0,
        }
    )

    fig, (ax, ax_high) = plt.subplots(
        1,
        2,
        figsize=(5.4, 2.55),
        sharey=True,
        gridspec_kw={"width_ratios": (4.4, 1.1), "wspace": 0.045},
    )
    rng = np.random.default_rng(27)
    positions = np.arange(len(groups))
    for index, group in enumerate(groups):
        values = group["values"]
        jitter = rng.uniform(-0.10, 0.10, size=len(values))
        for axis in (ax, ax_high):
            axis.scatter(
                values,
                positions[index] + jitter,
                s=24,
                marker="o",
                facecolor=summary.COLORS[index],
                edgecolor="black",
                linewidth=0.3,
                alpha=0.78,
                zorder=3,
            )
        ax_high.text(
            1.04,
            positions[index],
            f'{group["jain"]:.3f}',
            transform=ax_high.get_yaxis_transform(),
            ha="left",
            va="center",
            fontsize=10.0,
            clip_on=False,
        )

    all_values = np.concatenate([group["values"] for group in groups])
    ax.set_xlim(0.75, 1.5)
    ax_high.set_xlim(2.5, all_values.max() + 0.08)
    ax.set_ylim(-0.5, len(groups) - 0.5)
    ax.invert_yaxis()
    ax.set_yticks(positions)
    ax.set_yticklabels([group["label"] for group in groups])
    fig.supxlabel("Normalized per-flow throughput", x=0.49, y=0.025)
    ax.xaxis.set_major_locator(mticker.FixedLocator([0.75, 1.0, 1.25, 1.5]))
    ax_high.xaxis.set_major_locator(mticker.FixedLocator([2.5, 3.0]))
    ax.xaxis.set_major_formatter(mticker.StrMethodFormatter("{x:g}"))
    ax_high.xaxis.set_major_formatter(mticker.StrMethodFormatter("{x:g}"))
    # Keep the two endpoint labels away from the break marks.
    ax.get_xticklabels()[-1].set_horizontalalignment("right")
    ax_high.get_xticklabels()[0].set_horizontalalignment("left")
    ax.axvline(1.0, color="#555555", linestyle="--", linewidth=1.35, zorder=2)
    ax.text(
        1.0,
        1.025,
        "Equal share",
        transform=ax.get_xaxis_transform(),
        ha="center",
        va="bottom",
        fontsize=10.0,
        fontweight="bold",
        color="#444444",
        clip_on=False,
    )
    for axis in (ax, ax_high):
        axis.grid(axis="x", color="#dddddd", linewidth=0.45, zorder=0)
        axis.set_axisbelow(True)
        for spine in ("top", "right", "left"):
            axis.spines[spine].set_visible(False)
    ax_high.tick_params(axis="y", left=False, labelleft=False)
    ax.tick_params(axis="y", length=0, pad=6)

    # Bottom-axis break marks for the omitted interval (1.5, 2.5).
    break_style = dict(
        marker=[(-1, -1), (1, 1)],
        markersize=10,
        linestyle="none",
        color="black",
        markeredgewidth=1.0,
        clip_on=False,
    )
    ax.plot(
        [1.0],
        [0.0],
        transform=ax.transAxes,
        **break_style,
    )
    ax_high.plot(
        [0.0],
        [0.0],
        transform=ax_high.transAxes,
        **break_style,
    )

    ax_high.text(
        1.04,
        1.035,
        "JFI",
        transform=ax_high.transAxes,
        ha="left",
        va="bottom",
        fontsize=10.0,
        fontweight="bold",
        clip_on=False,
    )
    fig.subplots_adjust(left=0.18, right=0.84, bottom=0.19, top=0.88)

    output_base.parent.mkdir(parents=True, exist_ok=True)
    fig.savefig(output_base.with_suffix(".pdf"), bbox_inches="tight", pad_inches=0.02)
    fig.savefig(output_base.with_suffix(".png"), dpi=300, bbox_inches="tight", pad_inches=0.02)
    plt.close(fig)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--experiment-dir", type=Path, default=DEFAULT_EXPERIMENT)
    parser.add_argument("--output-base", type=Path, default=DEFAULT_OUTPUT)
    args = parser.parse_args()

    groups, flow_rows, summary_rows = collect(args.experiment_dir.resolve())
    output_base = args.output_base.resolve()
    write_csv(flow_rows, output_base.with_suffix(".csv"))
    write_csv(summary_rows, output_base.parent / f"{output_base.name}_summary.csv")
    draw(groups, output_base)
    print(output_base.with_suffix(".pdf"))
    print(output_base.with_suffix(".png"))
    print(output_base.with_suffix(".csv"))
    print(output_base.parent / f"{output_base.name}_summary.csv")


if __name__ == "__main__":
    main()
