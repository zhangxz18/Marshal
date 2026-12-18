#!/usr/bin/env python3
"""Plot JCT while sweeping the NIC reorder-buffer size."""

import argparse
import csv
import os
from pathlib import Path

os.environ.setdefault("MPLCONFIGDIR", "/tmp/matplotlib")

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
from mpl_toolkits.axes_grid1.inset_locator import inset_axes

import draw_nsdi27_eval_summary as summary


DEFAULT_BUFFERS = [
    ("128KB", 128),
    ("256KB", 256),
    ("512KB", 512),
    ("1024KB", 1024),
]
MARKERS = ["o", "s", "^", "D", "v", "P"]
SCENARIO = "h320_alltoall_os1_s1"


def read_one_job(path):
    rows = []
    with path.open() as stream:
        for line in stream:
            if not line.strip() or line.startswith("#"):
                continue
            fields = line.split()
            if len(fields) < 7:
                continue
            total_flows = int(fields[1])
            done_flows = int(fields[2])
            if done_flows != total_flows:
                raise RuntimeError(
                    f"incomplete job in {path}: {done_flows}/{total_flows} flows"
                )
            jct_ns = float(fields[6])
            total_bytes = int(fields[3])
            rows.append(
                {
                    "jct_ms": jct_ns / 1e6,
                    # One bit/ns is one Gb/s.
                    "throughput_gbps": total_bytes * 8.0 / jct_ns,
                }
            )
    if len(rows) != 1:
        raise RuntimeError(f"expected one job in {path}, found {len(rows)}")
    return rows[0]


def collect(input_dir, buffers, scenario, algorithms):
    rows = []
    selected = set(algorithms)
    for directory, buffer_kb in buffers:
        result_dir = input_dir / directory / scenario / "result"
        for algorithm, label in summary.ALGOS:
            if algorithm not in selected:
                continue
            path = result_dir / f"jct_{scenario}_{algorithm}.txt"
            job = read_one_job(path)
            rows.append(
                {
                    "buffer_kb": buffer_kb,
                    "algorithm": algorithm,
                    "label": label,
                    **job,
                }
            )
    baseline = {
        row["algorithm"]: row["jct_ms"]
        for row in rows
        if row["buffer_kb"] == buffers[0][1]
    }
    for row in rows:
        base = baseline[row["algorithm"]]
        row["change_from_smallest_buffer_percent"] = (
            row["jct_ms"] / base - 1.0
        ) * 100.0
    return rows


def write_csv(rows, path):
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("w", newline="") as stream:
        writer = csv.DictWriter(
            stream,
            fieldnames=[
                "buffer_kb",
                "algorithm",
                "label",
                "jct_ms",
                "throughput_gbps",
                "change_from_smallest_buffer_percent",
            ],
        )
        writer.writeheader()
        writer.writerows(rows)


def plot_lines(ax, rows, value_key, include=None, marker_size=5.0):
    by_algorithm = {}
    for row in rows:
        by_algorithm.setdefault(row["algorithm"], []).append(row)

    for index, (algorithm, label) in enumerate(summary.ALGOS):
        if include is not None and algorithm not in include:
            continue
        points = sorted(by_algorithm.get(algorithm, []),
                        key=lambda row: row["buffer_kb"])
        if not points:
            continue
        ax.plot(
            [row["buffer_kb"] for row in points],
            [row[value_key] for row in points],
            color=summary.COLORS[index],
            marker=MARKERS[index],
            markersize=marker_size,
            markeredgecolor="black",
            markeredgewidth=0.35,
            linewidth=1.5,
            label=label,
            zorder=3 + index,
        )


def draw(
    rows,
    buffers,
    output_base,
    ylabel,
    show_inset=True,
    bdp_kb=None,
    marker_size=5.0,
    combined_font_scale=False,
    figure_width=7.1,
    legend_columns=6,
    boxed_axes=False,
    value_key="jct_ms",
    bdp_label_left=False,
    figure_height=3.25,
    font_multiplier=1.0,
    bdp_label_y=None,
    legend_anchor_y=0.995,
):
    summary.set_plot_style()
    base_font_size = (7.75 if combined_font_scale else 9.0) * font_multiplier
    axes_label_size = (12.5 if combined_font_scale else 10.0) * font_multiplier
    legend_size = (9.75 if combined_font_scale else 9.0) * font_multiplier
    tick_size = (10.5 if combined_font_scale else 9.0) * font_multiplier
    plt.rcParams.update(
        {
            "font.size": base_font_size,
            "axes.labelsize": axes_label_size,
            "legend.fontsize": legend_size,
            "xtick.labelsize": tick_size,
            "ytick.labelsize": tick_size,
        }
    )

    fig, ax = plt.subplots(figsize=(figure_width, figure_height))
    plot_lines(ax, rows, value_key, marker_size=marker_size)
    all_values = [row[value_key] for row in rows]
    value_span = max(all_values) - min(all_values)
    main_padding = max(0.15, value_span * 0.07)
    ax.set_xlabel("NIC reorder-buffer size (KB)")
    ax.set_ylabel(ylabel)
    ax.set_xscale("log", base=2)
    buffer_values = [buffer_kb for _directory, buffer_kb in buffers]
    ax.set_xticks(buffer_values)
    ax.set_xticklabels([str(value) for value in buffer_values])
    ax.set_xlim(buffer_values[0] * 0.88, buffer_values[-1] * 1.13)
    ax.set_ylim(max(0.0, min(all_values) - main_padding),
                max(all_values) + main_padding)
    if bdp_kb is not None:
        ax.axvline(
            bdp_kb,
            color="#666666",
            linestyle="--",
            linewidth=1.0,
            zorder=1,
        )
        ax.annotate(
            "1 BDP",
            xy=(bdp_kb, bdp_label_y if bdp_label_y is not None else (0.88 if bdp_label_left else 0.98)),
            xycoords=("data", "axes fraction"),
            xytext=(-5 if bdp_label_left else 4, 0),
            textcoords="offset points",
            ha="right" if bdp_label_left else "left",
            va="top",
            fontsize=9.0 * font_multiplier,
            color="#555555",
        )
    ax.grid(axis="both", color="#dddddd", linewidth=0.45, zorder=0)
    ax.set_axisbelow(True)
    if boxed_axes:
        for spine in ("top", "right", "bottom", "left"):
            ax.spines[spine].set_visible(True)
            ax.spines[spine].set_linestyle("-")
    else:
        for spine in ("top", "right"):
            ax.spines[spine].set_visible(False)

    if show_inset:
        algorithm_peaks = {}
        for row in rows:
            algorithm_peaks[row["algorithm"]] = max(
                algorithm_peaks.get(row["algorithm"], 0.0), row[value_key]
            )
        ordered_peaks = sorted(algorithm_peaks.items(), key=lambda item: item[1])
        # If one algorithm is far outside the rest, keep the full-scale curve
        # on the main axes and zoom every non-outlier algorithm in the inset.
        if (len(ordered_peaks) >= 2 and
                ordered_peaks[-1][1] > 3.0 * ordered_peaks[-2][1]):
            zoom_algorithms = set(algorithm_peaks) - {ordered_peaks[-1][0]}
        else:
            zoom_algorithms = {"marshal", "mprdma", "falcon", "nscc"}
        zoom_values = [
            row[value_key]
            for row in rows
            if row["algorithm"] in zoom_algorithms
        ]
        zoom_span = max(zoom_values) - min(zoom_values)
        zoom_padding = max(0.025, zoom_span * 0.08)
        zoom = inset_axes(
            ax, width="43%", height="39%", loc="upper right", borderpad=0.9
        )
        plot_lines(
            zoom,
            rows,
            value_key,
            include=zoom_algorithms,
            marker_size=3.6,
        )
        zoom.set_xscale("log", base=2)
        zoom.set_xlim(buffer_values[0] * 0.88, buffer_values[-1] * 1.13)
        zoom.set_ylim(min(zoom_values) - zoom_padding,
                      max(zoom_values) + zoom_padding)
        zoom_ticks = [buffer_values[0], buffer_values[len(buffer_values) // 2],
                      buffer_values[-1]]
        zoom.set_xticks(zoom_ticks)
        zoom.set_xticklabels([str(value) for value in zoom_ticks])
        zoom.tick_params(labelsize=6.5)
        zoom.grid(axis="both", color="#e2e2e2", linewidth=0.35, zorder=0)
        zoom.set_axisbelow(True)
        zoom.set_title("Zoom", fontsize=7.0, pad=1.5)

    handles, labels = ax.get_legend_handles_labels()
    fig.legend(
        handles,
        labels,
        loc="upper center",
        ncol=legend_columns,
        frameon=False,
        bbox_to_anchor=(0.5, legend_anchor_y),
        columnspacing=1.0,
        handlelength=1.8,
    )
    legend_rows = (len(labels) + legend_columns - 1) // legend_columns
    axes_top = 0.82 if legend_rows == 1 else 0.79
    fig.subplots_adjust(left=0.14 if figure_width <= 4.0 else 0.105,
                        right=0.985, bottom=0.17, top=axes_top)

    output_base.parent.mkdir(parents=True, exist_ok=True)
    fig.savefig(output_base.with_suffix(".pdf"), bbox_inches="tight")
    fig.savefig(output_base.with_suffix(".png"), dpi=300, bbox_inches="tight")
    plt.close(fig)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--input-dir",
        type=Path,
        default=Path("simulation/mix/mpeval_nsdi27_rxbuf_sweep"),
    )
    parser.add_argument(
        "--output-base",
        type=Path,
        default=Path(
            "simulation/mix/mpeval_nsdi27_rxbuf_sweep/figures/"
            "nsdi27_reorder_buffer_jct"
        ),
    )
    parser.add_argument("--scenario", default=SCENARIO)
    parser.add_argument(
        "--buffer-sizes",
        default=",".join(str(value) for _directory, value in DEFAULT_BUFFERS),
        help="comma-separated decimal KB values; directory names must be <value>KB",
    )
    parser.add_argument(
        "--algorithms",
        default=",".join(algorithm for algorithm, _label in summary.ALGOS),
    )
    parser.add_argument("--ylabel", default="All-to-All JCT (ms)")
    parser.add_argument(
        "--metric",
        choices=("jct", "throughput"),
        default="jct",
        help="plot JCT or aggregate total_bytes*8/JCT throughput",
    )
    parser.add_argument(
        "--bdp-kb",
        type=float,
        default=None,
        help="optional vertical 1-BDP reference line in decimal KB",
    )
    parser.add_argument("--marker-size", type=float, default=5.0)
    parser.add_argument("--combined-font-scale", action="store_true")
    parser.add_argument("--figure-width", type=float, default=7.1)
    parser.add_argument("--figure-height", type=float, default=3.25)
    parser.add_argument("--font-multiplier", type=float, default=1.0)
    parser.add_argument("--legend-columns", type=int, default=6)
    parser.add_argument("--boxed-axes", action="store_true")
    parser.add_argument("--bdp-label-left", action="store_true")
    parser.add_argument("--no-inset", action="store_true")
    args = parser.parse_args()

    buffer_values = [
        int(value.strip()) for value in args.buffer_sizes.split(",") if value.strip()
    ]
    buffers = [(f"{value}KB", value) for value in buffer_values]
    algorithms = [
        value.strip() for value in args.algorithms.split(",") if value.strip()
    ]
    rows = collect(args.input_dir, buffers, args.scenario, algorithms)
    draw(
        rows,
        buffers,
        args.output_base,
        args.ylabel,
        show_inset=not args.no_inset,
        bdp_kb=args.bdp_kb,
        marker_size=args.marker_size,
        combined_font_scale=args.combined_font_scale,
        figure_width=args.figure_width,
        legend_columns=args.legend_columns,
        boxed_axes=args.boxed_axes,
        value_key="throughput_gbps" if args.metric == "throughput" else "jct_ms",
        bdp_label_left=args.bdp_label_left,
        figure_height=args.figure_height,
        font_multiplier=args.font_multiplier,
    )
    write_csv(rows, args.output_base.with_suffix(".csv"))
    print(args.output_base.with_suffix(".pdf"))
    print(args.output_base.with_suffix(".png"))
    print(args.output_base.with_suffix(".csv"))


if __name__ == "__main__":
    main()
