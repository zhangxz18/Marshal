#!/usr/bin/env python3
"""Draw Marshal Tu x tau_q OOD/throughput sensitivity heatmaps."""

from __future__ import annotations

import argparse
import csv
from pathlib import Path

import matplotlib.pyplot as plt
import numpy as np
from matplotlib.lines import Line2D
from matplotlib.patches import Patch, Rectangle
from matplotlib.ticker import MaxNLocator


TU_VALUES = (0.25, 0.5, 0.75, 1.0)
TAU_Q_VALUES = (0.01, 0.04, 0.1, 0.2, 0.5)
DEFAULT_TU = 0.5
DEFAULT_TAU_Q = 0.04


def value_token(value: float) -> str:
    return f"{value:g}".replace(".", "p")


def scenario_name(tu: float, tau_q: float) -> str:
    return (
        f"h320_alltoall_os1_tu{value_token(tu)}_"
        f"tauq{value_token(tau_q)}_s1"
    )


def read_jct(path: Path) -> tuple[float, float]:
    rows = [
        line.split()
        for line in path.read_text().splitlines()
        if line.strip() and not line.startswith("#")
    ]
    if len(rows) != 1 or len(rows[0]) < 7:
        raise RuntimeError(f"unexpected JCT format in {path}")
    row = rows[0]
    if int(row[1]) != int(row[2]):
        raise RuntimeError(f"incomplete job in {path}: {row[1]}/{row[2]}")
    total_bytes = float(row[3])
    jct_ns = float(row[6])
    throughput_gbps = total_bytes * 8.0 / jct_ns
    return jct_ns, throughput_gbps


def read_degree_histogram(path: Path) -> dict[int, int]:
    histogram: dict[int, int] = {}
    in_section = False
    for line in path.read_text().splitlines():
        text = line.strip()
        if not text:
            continue
        if text.startswith("#"):
            in_section = text.startswith("# degree_hist")
            continue
        if not in_section or text[0].isalpha():
            continue
        fields = text.split()
        if len(fields) == 2:
            histogram[int(fields[0])] = int(fields[1])
    if not histogram:
        raise RuntimeError(f"missing NIC-level OOD histogram in {path}")
    return histogram


def histogram_percentile(histogram: dict[int, int], fraction: float) -> float:
    total = sum(histogram.values())
    target = fraction * total
    cumulative = 0
    for value in sorted(histogram):
        cumulative += histogram[value]
        if cumulative >= target:
            return float(value)
    return float(max(histogram))


def collect(input_dir: Path) -> list[dict[str, float | str]]:
    rows: list[dict[str, float | str]] = []
    for tau_q in TAU_Q_VALUES:
        for tu in TU_VALUES:
            scenario = scenario_name(tu, tau_q)
            result_dir = input_dir / scenario / "result"
            jct_ns, throughput_gbps = read_jct(
                result_dir / f"jct_{scenario}_marshal.txt"
            )
            histogram = read_degree_histogram(
                result_dir / f"ooostat_{scenario}_marshal.txt"
            )
            rows.append(
                {
                    "scenario": scenario,
                    "tu": tu,
                    "tau_q": tau_q,
                    "jct_ns": jct_ns,
                    "throughput_gbps": throughput_gbps,
                    "p99_ood": histogram_percentile(histogram, 0.99),
                    "max_ood": float(
                        max(value for value, count in histogram.items() if count > 0)
                    ),
                }
            )

    default = next(
        row
        for row in rows
        if row["tu"] == DEFAULT_TU and row["tau_q"] == DEFAULT_TAU_Q
    )
    default_throughput = float(default["throughput_gbps"])
    for row in rows:
        row["normalized_throughput"] = (
            float(row["throughput_gbps"]) / default_throughput
        )
    return rows


def write_csv(rows: list[dict[str, float | str]], path: Path) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    fields = (
        "scenario",
        "tu",
        "tau_q",
        "jct_ns",
        "throughput_gbps",
        "normalized_throughput",
        "p99_ood",
        "max_ood",
    )
    with path.open("w", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=fields)
        writer.writeheader()
        writer.writerows(rows)


def draw(
    rows: list[dict[str, float | str]],
    output: Path,
    metric_key: str,
    colorbar_label: str,
) -> None:
    metric = np.zeros((len(TAU_Q_VALUES), len(TU_VALUES)))
    normalized = np.zeros_like(metric)
    lookup = {(float(r["tau_q"]), float(r["tu"])): r for r in rows}
    for y, tau_q in enumerate(TAU_Q_VALUES):
        for x, tu in enumerate(TU_VALUES):
            row = lookup[(tau_q, tu)]
            metric[y, x] = float(row[metric_key])
            normalized[y, x] = float(row["normalized_throughput"])

    plt.rcParams.update(
        {
            "font.size": 11.5,
            "axes.labelsize": 13.0,
            "xtick.labelsize": 11.5,
            "ytick.labelsize": 11.5,
            "legend.fontsize": 11.5,
            "pdf.fonttype": 42,
            "ps.fonttype": 42,
        }
    )
    fig, ax = plt.subplots(figsize=(5.25, 3.9))
    image = ax.imshow(metric, origin="lower", cmap="YlOrRd", aspect="auto")
    colorbar = fig.colorbar(image, ax=ax, pad=0.025)
    colorbar.set_label(colorbar_label)
    colorbar.ax.yaxis.set_major_locator(MaxNLocator(nbins=6, integer=True))

    ax.set_xticks(range(len(TU_VALUES)), [f"{v:g}" for v in TU_VALUES])
    ax.set_yticks(range(len(TAU_Q_VALUES)), [f"{v:g}" for v in TAU_Q_VALUES])
    ax.set_xlabel(r"$T_u$ / base RTT")
    ax.set_ylabel(r"$\tau_q$ / max base RTT")

    span = float(np.max(metric) - np.min(metric))
    midpoint = float(np.min(metric) + 0.52 * span)
    for y in range(len(TAU_Q_VALUES)):
        for x in range(len(TU_VALUES)):
            color = "white" if span > 0 and metric[y, x] >= midpoint else "black"
            ax.text(
                x,
                y,
                f"{normalized[y, x]:.2f}$\\times$",
                ha="center",
                va="center",
                color=color,
                fontsize=11.2,
                fontweight="semibold",
            )

    default_x = TU_VALUES.index(DEFAULT_TU)
    default_y = TAU_Q_VALUES.index(DEFAULT_TAU_Q)
    ax.add_patch(
        Rectangle(
            (default_x - 0.48, default_y - 0.48),
            0.96,
            0.96,
            fill=False,
            edgecolor="#2166ac",
            linewidth=2.4,
            zorder=4,
        )
    )
    ax.legend(
        handles=[
            Patch(
                facecolor="none",
                edgecolor="#2166ac",
                linewidth=2.2,
                label="Default",
            ),
            Line2D(
                [],
                [],
                linestyle="none",
                marker="",
                label=r"$\mathbf{NUM}$: normalized throughput",
            ),
        ],
        loc="upper center",
        bbox_to_anchor=(0.5, 1.14),
        frameon=False,
        handlelength=1.4,
        ncol=2,
        columnspacing=1.4,
    )

    ax.set_xticks(np.arange(-0.5, len(TU_VALUES), 1), minor=True)
    ax.set_yticks(np.arange(-0.5, len(TAU_Q_VALUES), 1), minor=True)
    ax.grid(which="minor", color="white", linewidth=1.1)
    ax.tick_params(which="minor", bottom=False, left=False)
    output.parent.mkdir(parents=True, exist_ok=True)
    fig.savefig(output, bbox_inches="tight", pad_inches=0.02)
    plt.close(fig)


def main() -> None:
    repo_root = Path(__file__).resolve().parent.parent
    default_input = (
        repo_root / "simulation/mix/mpeval_nsdi27_parameter_sensitivity"
    )
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input-dir", type=Path, default=default_input)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--max-output", type=Path)
    args = parser.parse_args()
    output = args.output or (
        args.input_dir / "figures/nsdi27_marshal_parameter_sensitivity.pdf"
    )
    max_output = args.max_output or (
        args.input_dir
        / "figures/nsdi27_marshal_parameter_sensitivity_max_ood.pdf"
    )
    rows = collect(args.input_dir)
    write_csv(rows, output.with_suffix(".csv"))
    draw(rows, output, "p99_ood", "p99 NIC-level OOD (packets)")
    draw(rows, max_output, "max_ood", "Max NIC-level OOD (packets)")
    print(f"Wrote {output}")
    print(f"Wrote {max_output}")
    print(f"Wrote {output.with_suffix('.csv')}")


if __name__ == "__main__":
    main()
