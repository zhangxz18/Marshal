#!/usr/bin/env python3
"""Draw NSDI-style 2x3 summaries for the mpeval_nsdi27 experiment set."""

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


ALGOS = [
    ("marshal", "Marshal"),
    ("ecmp", "ECMP"),
    ("mprdma", "MP-RDMA"),
    ("falcon", "Falcon"),
    ("nscc", "UET"),
    ("adaptive", "AR"),
]

# The top and bottom rows are directly comparable within each column.
SCENARIOS = [
    ("h320_alltoall_os1_s1", "All-to-All\nOS1", "jct"),
    ("h320_incast_os1_s1", "Incast\nOS1", "jct"),
    ("h320_permutation_os1_s1", "Permutation\nOS1", "permutation_jct"),
    ("h320_alltoall_os4_prune_s1", "All-to-All\nOS4", "jct"),
    ("h320_incast_os4_prune_s1", "Incast\nOS4", "jct"),
    (
        "h320_permutation_os4_prune_s1",
        "Permutation\nOS4",
        "permutation_jct",
    ),
]
NUM_COLUMNS = len(SCENARIOS) // 2

# Keep the existing algorithm-color mapping except for swapping Marshal and
# Falcon, so Marshal gets the brighter orange used in the earlier figures.
COLORS = ["#F58518", "#4C78A8", "#E45756", "#9D755D", "#72B7B2", "#B279A2"]
HATCHES = ["++", "", "\\\\\\", "///", "--", ".."]
def read_jct_ms(path):
    values = []
    flow_counts = []
    complete = True
    with path.open() as stream:
        for line in stream:
            if not line.strip() or line.startswith("#"):
                continue
            fields = line.split()
            if len(fields) < 7:
                continue
            total_flows = int(fields[1])
            done_flows = int(fields[2])
            complete = complete and total_flows == done_flows
            flow_counts.append(total_flows)
            values.append(float(fields[6]) / 1e6)
    return values, complete, flow_counts


def read_permutation_jct_ms(path):
    """Treat one permutation trace as one job spanning all of its flows."""
    first_start_ns = None
    last_finish_ns = None
    flows = 0
    with path.open() as stream:
        for line in stream:
            if not line.strip() or line.startswith("#"):
                continue
            fields = line.split()
            if len(fields) < 7:
                continue
            start_ns = int(fields[5])
            finish_ns = start_ns + int(fields[6])
            first_start_ns = (
                start_ns if first_start_ns is None else min(first_start_ns, start_ns)
            )
            last_finish_ns = (
                finish_ns if last_finish_ns is None else max(last_finish_ns, finish_ns)
            )
            flows += 1
    if flows == 0:
        return [], 0
    return [(last_finish_ns - first_start_ns) / 1e6], flows


def require_values(path, values):
    if not values:
        raise RuntimeError(f"no usable data in {path}")


def collect_performance(input_dir):
    rows = []
    for scenario, title, metric in SCENARIOS:
        result_dir = input_dir / scenario / "result"
        for algo, label in ALGOS:
            if metric == "permutation_jct":
                path = result_dir / f"fct_{scenario}_{algo}.txt"
                values, flows = read_permutation_jct_ms(path)
                complete = flows == 320
                source = "max(flow_finish)-min(flow_start)"
            else:
                path = result_dir / f"jct_{scenario}_{algo}.txt"
                values, complete, flow_counts = read_jct_ms(path)
                flows = flow_counts[0] if len(flow_counts) == 1 else None
                source = "simulator_jct"
            require_values(path, values)
            if not complete:
                raise RuntimeError(f"incomplete job in {path}")
            if len(values) != 1:
                raise RuntimeError(f"expected exactly one job in {path}, got {len(values)}")
            rows.append(
                {
                    "scenario": scenario,
                    "title": title.replace("\n", " "),
                    "algo": algo,
                    "label": label,
                    "flows": flows,
                    "jct_ms": values[0],
                    "source": source,
                }
            )
    return rows


def read_reorder_hist(path, section_header):
    histogram = {}
    in_target_section = False
    with path.open() as stream:
        for line in stream:
            text = line.strip()
            if not text:
                continue
            if text.startswith("#"):
                in_target_section = text.startswith(section_header)
                continue
            if not in_target_section or text[0].isalpha():
                continue
            fields = text.split()
            if len(fields) == 2:
                histogram[int(fields[0])] = int(fields[1])
    if not histogram:
        raise RuntimeError(f"no {section_header} histogram in {path}")
    return histogram


def hist_percentile(histogram, fraction):
    total = sum(histogram.values())
    target = fraction * total
    cumulative = 0
    for value in sorted(histogram):
        cumulative += histogram[value]
        if cumulative >= target:
            return float(value)
    return float(max(histogram))


def collect_reorder(input_dir, section_header):
    rows = []
    for scenario, title, _metric in SCENARIOS:
        result_dir = input_dir / scenario / "result"
        for algo, label in ALGOS:
            path = result_dir / f"ooostat_{scenario}_{algo}.txt"
            histogram = read_reorder_hist(path, section_header)
            samples = sum(histogram.values())
            avg = sum(value * count for value, count in histogram.items()) / samples
            rows.append(
                {
                    "scenario": scenario,
                    "title": title.replace("\n", " "),
                    "algo": algo,
                    "label": label,
                    "samples": samples,
                    "avg": avg,
                    "p99": hist_percentile(histogram, 0.99),
                    "max": float(max(value for value, count in histogram.items() if count)),
                }
            )
    return rows


def set_plot_style():
    plt.rcParams.update(
        {
            "font.size": 8,
            "axes.labelsize": 8,
            "axes.titlesize": 8,
            "legend.fontsize": 7,
            "xtick.labelsize": 6,
            "ytick.labelsize": 7,
            "pdf.fonttype": 42,
            "ps.fonttype": 42,
            "axes.linewidth": 0.7,
            "hatch.linewidth": 0.5,
        }
    )


def format_axes(ax, title, title_pad=2):
    ax.set_title(title, pad=title_pad)
    ax.grid(axis="y", which="major", color="#dddddd", linewidth=0.45, zorder=0)
    ax.set_axisbelow(True)
    ax.set_xticks(np.arange(len(ALGOS)))
    ax.set_xticklabels([])
    ax.tick_params(axis="x", length=0)
    for spine in ("top", "right"):
        ax.spines[spine].set_visible(False)


def algorithm_handles():
    return [
        plt.Rectangle(
            (0, 0),
            1,
            1,
            facecolor=COLORS[index],
            edgecolor="black",
            linewidth=0.35,
            hatch=HATCHES[index],
        )
        for index in range(len(ALGOS))
    ]


def draw_performance(
    rows,
    output_base,
    excluded_columns=None,
    value_field="jct_ms",
    ylabel="JCT (ms)",
    reference_y=None,
    share_column_scale=True,
):
    set_plot_style()
    by_key = {(row["scenario"], row["algo"]): row for row in rows}
    excluded_columns = set(excluded_columns or [])
    selected_columns = [
        column for column in range(NUM_COLUMNS) if column not in excluded_columns
    ]
    selected_panel_indices = selected_columns + [
        column + NUM_COLUMNS for column in selected_columns
    ]
    fig, axes = plt.subplots(
        2,
        len(selected_columns),
        figsize=(7.2, 3.15),
        sharey=False,
        squeeze=False,
    )
    x = np.arange(len(ALGOS))
    width = 0.72

    for ax, panel_index in zip(axes.flat, selected_panel_indices):
        scenario, title, _metric = SCENARIOS[panel_index]
        values = [by_key[(scenario, algo)][value_field] for algo, _label in ALGOS]
        for index, value in enumerate(values):
            if not np.isfinite(value):
                ax.text(
                    x[index],
                    0.02,
                    "running",
                    transform=ax.get_xaxis_transform(),
                    ha="center",
                    va="bottom",
                    rotation=90,
                    fontsize=5,
                    color="#666666",
                )
                continue
            ax.bar(
                x[index],
                value,
                width,
                color=COLORS[index],
                alpha=0.95,
                edgecolor="black",
                linewidth=0.35,
                hatch=HATCHES[index],
                zorder=3,
            )
        if reference_y is not None:
            ax.axhline(
                reference_y,
                color="#666666",
                linewidth=0.6,
                linestyle="--",
                zorder=2,
            )
        ax.set_ylabel(ylabel)
        format_axes(ax, title)

    if share_column_scale:
        # Use one scale per workload column so OS1 and OS4 stay comparable.
        scale_groups = [
            (
                [axes[row_index, output_column] for row_index in range(2)],
                [
                    SCENARIOS[row_index * NUM_COLUMNS + column][0]
                    for row_index in range(2)
                ],
            )
            for output_column, column in enumerate(selected_columns)
        ]
    else:
        # Let each panel use its own range when direct OS1/OS4 scale comparison
        # is less important than making the relative bars easy to read.
        scale_groups = [
            ([ax], [SCENARIOS[panel_index][0]])
            for ax, panel_index in zip(axes.flat, selected_panel_indices)
        ]

    for group_axes, scenarios in scale_groups:
        values = []
        for scenario in scenarios:
            for algo, _label in ALGOS:
                value = by_key[(scenario, algo)][value_field]
                if np.isfinite(value):
                    values.append(value)
        top = max(values) * 1.12
        for ax in group_axes:
            ax.set_ylim(0, top)
            ax.yaxis.set_major_locator(mticker.MaxNLocator(5))

    handles = algorithm_handles()
    labels = [label for _algo, label in ALGOS]
    fig.legend(
        handles,
        labels,
        loc="upper center",
        ncol=6,
        frameon=False,
        bbox_to_anchor=(0.5, 1.02),
        columnspacing=0.65,
        handlelength=1.1,
    )
    fig.tight_layout(rect=(0, 0, 1, 0.91), w_pad=0.45, h_pad=0.50)
    save_figure(fig, output_base)


def collect_speedup(performance_rows):
    ecmp_jct = {
        row["scenario"]: row["jct_ms"]
        for row in performance_rows
        if row["algo"] == "ecmp"
    }
    rows = []
    for row in performance_rows:
        baseline = ecmp_jct[row["scenario"]]
        if baseline <= 0 or row["jct_ms"] <= 0:
            raise RuntimeError(
                f"non-positive JCT in speedup input: {row['scenario']} {row['algo']}"
            )
        speedup_row = dict(row)
        speedup_row["ecmp_jct_ms"] = baseline
        speedup_row["speedup"] = baseline / row["jct_ms"]
        rows.append(speedup_row)
    return rows


def draw_reorder(
    rows,
    output_base,
    ylabel,
    fixed_tops_override=None,
    excluded_columns=None,
):
    set_plot_style()
    by_key = {(row["scenario"], row["algo"]): row for row in rows}
    excluded_columns = set(excluded_columns or [])
    selected_columns = [
        column for column in range(NUM_COLUMNS) if column not in excluded_columns
    ]
    selected_panel_indices = selected_columns + [
        column + NUM_COLUMNS for column in selected_columns
    ]
    fig, axes = plt.subplots(
        2,
        len(selected_columns),
        figsize=(7.2, 3.15),
        sharey=False,
        squeeze=False,
    )
    x = np.arange(len(ALGOS))
    width = 0.72

    # Scale from the main distribution only: the 90th percentile of p99
    # across both topologies in each workload column, with modest headroom.
    # Max never affects the axis range.
    column_tops = []
    for column in range(NUM_COLUMNS):
        p99_values = []
        for row_index in range(2):
            scenario = SCENARIOS[row_index * NUM_COLUMNS + column][0]
            p99_values.extend(
                by_key[(scenario, algo)]["p99"] for algo, _label in ALGOS
            )
        main_limit = float(np.percentile(p99_values, 90))
        raw_top = max(5.0, main_limit * 1.15)
        ticks = mticker.MaxNLocator(nbins=4, min_n_ticks=3).tick_values(0, raw_top)
        column_tops.append(float(ticks[-1]))

    fixed_tops = {
        "h320_incast_os1_s1": 60.0,
        "h320_incast_os4_prune_s1": 60.0,
        "h320_alltoall_os1_s1": 150.0,
        "h320_alltoall_os4_prune_s1": 100.0,
    }
    if fixed_tops_override:
        fixed_tops.update(fixed_tops_override)

    for ax, panel_index in zip(axes.flat, selected_panel_indices):
        scenario, title, _metric = SCENARIOS[panel_index]
        column = panel_index % NUM_COLUMNS
        axis_top = fixed_tops.get(scenario, column_tops[column])
        p99 = [by_key[(scenario, algo)]["p99"] for algo, _label in ALGOS]
        maximum = [by_key[(scenario, algo)]["max"] for algo, _label in ALGOS]
        # Max is the light background bar; p99 is the dark foreground bar.
        # Both reuse the algorithm color/hatch from the JCT figure.
        for index, value in enumerate(maximum):
            ax.bar(
                x[index],
                min(value, axis_top),
                width,
                color=COLORS[index],
                alpha=0.45,
                edgecolor="black",
                linewidth=0.35,
                hatch=HATCHES[index],
                zorder=3,
            )
            if value > axis_top:
                ax.text(
                    x[index],
                    axis_top * 1.015,
                    f"{int(value)}",
                    ha="center",
                    va="bottom",
                    rotation=0,
                    fontsize=5.0,
                    color="#222222",
                    clip_on=False,
                    zorder=7,
                )
        for index, value in enumerate(p99):
            ax.bar(
                x[index],
                min(value, axis_top),
                width,
                color=COLORS[index],
                alpha=0.95,
                edgecolor="black",
                linewidth=0.35,
                hatch=HATCHES[index],
                zorder=4,
            )
            if value > axis_top:
                ax.scatter(
                    x[index],
                    axis_top * 0.975,
                    marker="v",
                    s=9,
                    facecolors=COLORS[index],
                    edgecolors="black",
                    linewidths=0.35,
                    alpha=0.95,
                    clip_on=True,
                    zorder=6,
                )
        format_axes(ax, title, title_pad=12)

    for ax in axes[:, 0]:
        ax.set_ylabel(ylabel)

    for ax, panel_index in zip(axes.flat, selected_panel_indices):
        scenario = SCENARIOS[panel_index][0]
        column = panel_index % NUM_COLUMNS
        axis_top = fixed_tops.get(scenario, column_tops[column])
        ax.set_ylim(0, axis_top)
        if axis_top == 60.0:
            ax.set_yticks([0, 15, 30, 45, 60])
        elif axis_top == 150.0:
            ax.set_yticks([0, 50, 100, 150])
        elif axis_top == 100.0:
            ax.set_yticks([0, 25, 50, 75, 100])
        elif axis_top == 300.0:
            ax.set_yticks([0, 75, 150, 225, 300])
        else:
            ax.yaxis.set_major_locator(
                mticker.MaxNLocator(nbins=4, min_n_ticks=3)
            )
        ax.tick_params(axis="y", labelleft=True)

    handles = algorithm_handles()
    handles.extend(
        [
            plt.Rectangle(
                (0, 0), 1, 1, facecolor="#777777", alpha=0.95, edgecolor="black"
            ),
            plt.Rectangle(
                (0, 0), 1, 1, facecolor="#777777", alpha=0.45, edgecolor="black"
            ),
        ]
    )
    labels = [label for _algo, label in ALGOS] + ["p99", "max"]
    fig.legend(
        handles,
        labels,
        loc="upper center",
        ncol=8,
        frameon=False,
        bbox_to_anchor=(0.5, 1.02),
        columnspacing=0.55,
        handlelength=1.0,
    )
    fig.tight_layout(rect=(0, 0, 1, 0.91), w_pad=0.35, h_pad=0.50)
    save_figure(fig, output_base)


def save_figure(fig, output_base):
    output_base.parent.mkdir(parents=True, exist_ok=True)
    fig.savefig(output_base.with_suffix(".pdf"), bbox_inches="tight", pad_inches=0.02)
    fig.savefig(
        output_base.with_suffix(".png"),
        dpi=300,
        bbox_inches="tight",
        pad_inches=0.02,
    )
    plt.close(fig)


def write_csv(rows, path, fields):
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=fields)
        writer.writeheader()
        writer.writerows(rows)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--input-dir",
        type=Path,
        default=Path("simulation/mix/mpeval_nsdi27"),
        help="mpeval_nsdi27 result root",
    )
    parser.add_argument(
        "--output-dir",
        type=Path,
        default=Path("simulation/mix/mpeval_nsdi27/figures"),
        help="summary figure directory",
    )
    args = parser.parse_args()

    performance = collect_performance(args.input_dir)
    speedup = collect_speedup(performance)
    qp_reorder = collect_reorder(args.input_dir, "# qp_degree_hist")
    nic_reorder = collect_reorder(args.input_dir, "# degree_hist")
    performance_base = args.output_dir / "nsdi27_performance_summary"
    speedup_base = args.output_dir / "nsdi27_performance_speedup_summary"
    qp_reorder_base = args.output_dir / "nsdi27_qp_reorder_summary"
    nic_reorder_base = args.output_dir / "nsdi27_nic_reorder_summary"

    draw_performance(performance, performance_base)
    draw_performance(
        speedup,
        speedup_base,
        value_field="speedup",
        ylabel="Speedup",
        reference_y=1.0,
        share_column_scale=False,
    )
    draw_reorder(qp_reorder, qp_reorder_base, "QP-level OOD")
    draw_reorder(
        nic_reorder,
        nic_reorder_base,
        "NIC-level OOD",
        fixed_tops_override={
            "h320_incast_os1_s1": 100.0,
            "h320_incast_os4_prune_s1": 100.0,
            "h320_permutation_os1_s1": 100.0,
            "h320_permutation_os4_prune_s1": 100.0,
            "h320_alltoall_os1_s1": 300.0,
            "h320_alltoall_os4_prune_s1": 300.0,
        },
    )
    write_csv(
        performance,
        performance_base.with_suffix(".csv"),
        ["scenario", "title", "algo", "label", "flows", "jct_ms", "source"],
    )
    write_csv(
        speedup,
        speedup_base.with_suffix(".csv"),
        [
            "scenario",
            "title",
            "algo",
            "label",
            "flows",
            "jct_ms",
            "ecmp_jct_ms",
            "speedup",
            "source",
        ],
    )
    write_csv(
        qp_reorder,
        qp_reorder_base.with_suffix(".csv"),
        ["scenario", "title", "algo", "label", "samples", "avg", "p99", "max"],
    )
    write_csv(
        nic_reorder,
        nic_reorder_base.with_suffix(".csv"),
        ["scenario", "title", "algo", "label", "samples", "avg", "p99", "max"],
    )
    for output_base in (
        performance_base,
        speedup_base,
        qp_reorder_base,
        nic_reorder_base,
    ):
        for suffix in (".pdf", ".png", ".csv"):
            print(output_base.with_suffix(suffix))


if __name__ == "__main__":
    main()
