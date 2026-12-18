#!/usr/bin/env python3
"""Draw the independent 2x4 queue/OOD wide figure for 16to4_4eq_path.

Layout:
  top row:    0-3 ms queue/OOD
  bottom row: 0-0.3 ms queue/OOD
  columns:    MP-RDMA queue, Falcon queue, Ideal queue, combined OOD

All three queue panels in a row share the same y axis.  The 0-3 ms queue
panels contain 1.5-2.5 ms insets; the 0-0.3 ms Ideal panel contains a
low-range inset over the full startup window.
"""

import math
import os

os.environ.setdefault("MPLCONFIGDIR", "/tmp/fap_mplconfig")

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.transforms import Bbox
import numpy as np

import draw_16to4_paper_wide_queue_ooo as base
import draw_16to4_paper_wide_queue_minmax_ooo as minmax_base
import draw_16to4_paper_wide_independent_queue_ooo as independent_base


plt.rcParams.update({"font.family": "DejaVu Sans"})

WINDOWS = [
    ("Overall", 0.0, 3.0),
    ("Startup", 0.0, 0.3),
]
STEADY_ZOOM = (1.5, 2.5)
OOD_MAX_POINTS = 900
QUEUE_BASELINE_MARGIN = 0.035
ZOOM_PATH_STYLE = [
    ("#009E73", "-"),
    ("#7A5195", "--"),
    ("#C44E52", "-."),
    ("#555555", (0, (5, 1, 1, 1))),
]


def queue_step_ms(algo_key):
    return independent_base.queue_step_ms(algo_key)


def padded_nice_limit(ymax, minimum=1.0):
    value = max(minimum, ymax * 1.08)
    if value <= 20:
        step = 5
    elif value <= 250:
        step = 50
    else:
        step = 100
    return float(max(step, math.ceil(value / step) * step))


def window_queue_peak(queue_data, algorithms, start_ms, end_ms):
    peak = 0.0
    for key, _label, _log_name, _color, _linestyle in algorithms:
        _x, _min_q, max_q = minmax_base.queue_minmax(
            queue_data[key],
            start_ms,
            end_ms,
            queue_step_ms(key),
            base.QUEUE_SMOOTH_BINS,
        )
        if len(max_q):
            peak = max(peak, float(np.max(max_q)))
    return peak


def algo_queue_peak(queue_data, key, start_ms, end_ms):
    _x, _min_q, max_q = minmax_base.queue_minmax(
        queue_data[key],
        start_ms,
        end_ms,
        queue_step_ms(key),
        base.QUEUE_SMOOTH_BINS,
    )
    return float(np.max(max_q)) if len(max_q) else 0.0


def set_time_ticks(ax, start_ms, end_ms):
    ax.set_xlim(start_ms, end_ms)
    if end_ms == 3.0:
        ax.set_xticks([0, 1, 2, 3])
    elif end_ms == 0.3:
        ax.set_xticks([0, 0.1, 0.2, 0.3])
    else:
        ax.set_xticks([1.5, 2.0, 2.5])


def style_inset(ax):
    independent_base.style_inset(ax)
    ax.tick_params(labelsize=6.0)


def draw_queue_inset(
    ax, queue_data, key, start_ms, end_ms, ylim, ymin=0, yticks=None,
    draw_paths=False,
):
    # Use the quiet upper-right area, above the steady-state queue curves
    # and to the right of the initial queue spike.
    inset = ax.inset_axes(
        [0.30, 0.40, 0.66, 0.55] if draw_paths else [0.48, 0.45, 0.48, 0.43]
    )
    path_handles = []
    if draw_paths:
        x, paths = base.queue_paths(
            queue_data[key],
            start_ms,
            end_ms,
            queue_step_ms(key),
            base.QUEUE_SMOOTH_BINS,
        )
        for path_idx, (path_label, queue) in enumerate(paths):
            color, linestyle = ZOOM_PATH_STYLE[
                path_idx % len(ZOOM_PATH_STYLE)
            ]
            line, = inset.plot(
                x,
                queue,
                color=color,
                linestyle=linestyle,
                linewidth=0.72,
                alpha=0.96,
                label=path_label,
            )
            path_handles.append(line)
    else:
        x, min_q, max_q = minmax_base.queue_minmax(
            queue_data[key],
            start_ms,
            end_ms,
            queue_step_ms(key),
            base.QUEUE_SMOOTH_BINS,
        )
        independent_base.draw_minmax_queue(
            inset, x, min_q, max_q, row_alpha=0.96
        )
    set_time_ticks(inset, start_ms, end_ms)
    inset.set_ylim(ymin, ylim)
    inset.set_yticks(
        independent_base.nice_ticks(ylim) if yticks is None else yticks
    )
    style_inset(inset)
    return path_handles


def main():
    parser = base.argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--result-dir", default=base.DEFAULT_RESULT_DIR)
    parser.add_argument("--output-dir", default=None)
    parser.add_argument(
        "--ideal-log",
        default="log_ideal.txt",
        help="Ideal Controller log filename inside --result-dir",
    )
    parser.add_argument(
        "--output-name",
        default="paper_16to4_wide_combined_queue_ooo",
        help="output basename; .pdf and .png are appended",
    )
    parser.add_argument(
        "--zoom-path-queues",
        action="store_true",
        help="draw all four physical-path queues in each zoom inset",
    )
    parser.add_argument("--base-ns", type=int, default=2020000000)
    parser.add_argument("--queue-node", type=int, default=0)
    parser.add_argument("--qindex", type=int, default=3)
    parser.add_argument("--next-hops", nargs="+", type=int, default=[2, 3, 4, 5])
    parser.add_argument("--receiver-nodes", nargs="+", type=int, default=[10, 11, 12, 13])
    parser.add_argument("--max-ooo-points", type=int, default=OOD_MAX_POINTS)
    args = parser.parse_args()

    output_dir = args.output_dir or os.path.join(
        args.result_dir, "paper_ooo_figures"
    )
    os.makedirs(output_dir, exist_ok=True)

    queue_algos = [
        (
            key,
            label,
            args.ideal_log if key == "ideal" else log_name,
            color,
            linestyle,
        )
        for key, label, log_name, color, linestyle in base.QUEUE_ALGOS
    ]
    ooo_algos = queue_algos

    queue_data = {}
    ooo_data = {}
    for key, label, log_name, _color, _linestyle in queue_algos:
        log_path = os.path.join(args.result_dir, log_name)
        if not os.path.exists(log_path):
            raise SystemExit(f"[error] missing log: {log_path}")
        queue_data[key] = base.parse_path_queues(
            log_path, args.queue_node, args.qindex, args.next_hops, args.base_ns
        )
        ooo_data[key] = base.parse_ooo(
            log_path, args.receiver_nodes, args.base_ns
        )
        print(
            f"{label}: {sum(len(v) for v in queue_data[key].values())} "
            f"queue samples, {len(ooo_data[key])} OOO samples"
        )

    queue_ylims = [
        padded_nice_limit(
            window_queue_peak(
                queue_data, queue_algos, start_ms, end_ms
            )
        )
        for _row_label, start_ms, end_ms in WINDOWS
    ]
    steady_zoom_ylim = {
        key: padded_nice_limit(
            algo_queue_peak(queue_data, key, *STEADY_ZOOM)
        )
        for key, _label, _log_name, _color, _linestyle in queue_algos
    }
    startup_ideal_zoom_ylim = padded_nice_limit(
        algo_queue_peak(queue_data, "ideal", 0.0, 0.3)
    )

    ood_ylims = []
    for _row_label, start_ms, end_ms in WINDOWS:
        peak = 0
        for key, _label, _log_name, _color, _linestyle in ooo_algos:
            points = base.ooo_points(
                ooo_data[key], start_ms, end_ms, args.max_ooo_points
            )
            if points:
                peak = max(peak, max(value for _time, value in points))
        ood_ylims.append(padded_nice_limit(peak, minimum=10))

    fig, axes = plt.subplots(
        2,
        4,
        figsize=(7.16, 2.92),
        gridspec_kw={
            "width_ratios": [1.0, 1.0, 1.0, 1.18],
            "hspace": 0.25 if args.zoom_path_queues else 0.39,
            "wspace": 0.33,
        },
    )
    for row_idx in range(2):
        axes[row_idx][1].sharey(axes[row_idx][0])
        axes[row_idx][2].sharey(axes[row_idx][0])
    fig.subplots_adjust(
        left=0.077, right=0.992, bottom=0.16,
        top=0.79 if args.zoom_path_queues else 0.82,
    )

    queue_handles = []
    zoom_path_handles = []
    ood_handles = []
    for row_idx, (_row_label, start_ms, end_ms) in enumerate(WINDOWS):
        for col_idx, (key, label, _log_name, _color, _linestyle) in enumerate(
            queue_algos
        ):
            ax = axes[row_idx][col_idx]
            x, min_q, max_q = minmax_base.queue_minmax(
                queue_data[key],
                start_ms,
                end_ms,
                queue_step_ms(key),
                base.QUEUE_SMOOTH_BINS,
            )
            handles = independent_base.draw_minmax_queue(
                ax, x, min_q, max_q, row_alpha=0.94
            )
            if row_idx == 0 and col_idx == 0:
                queue_handles = handles

            set_time_ticks(ax, start_ms, end_ms)
            ax.set_ylim(
                -queue_ylims[row_idx] * QUEUE_BASELINE_MARGIN,
                queue_ylims[row_idx],
            )
            if row_idx == 0:
                ax.set_title(label, pad=2.0)
            if col_idx == 0:
                ax.set_ylabel("Queue (KB)", labelpad=0.7)
            if row_idx == 1:
                ax.set_xlabel("Time (ms)", labelpad=0.6)
            base.style_axis(ax)

            if row_idx == 0:
                zoom_ylim = (
                    20
                    if args.zoom_path_queues and key == "ideal"
                    else 200 if key == "falcon" else steady_zoom_ylim[key]
                )
                zoom_yticks = (
                    [0, 10, 20]
                    if args.zoom_path_queues and key == "ideal"
                    else [50, 125, 200] if key == "falcon" else None
                )
                inset_handles = draw_queue_inset(
                    ax,
                    queue_data,
                    key,
                    STEADY_ZOOM[0],
                    STEADY_ZOOM[1],
                    zoom_ylim,
                    ymin=50 if key == "falcon" else 0,
                    yticks=zoom_yticks,
                    draw_paths=args.zoom_path_queues,
                )
                if row_idx == 0 and col_idx == 0:
                    zoom_path_handles = inset_handles
            elif key == "ideal":
                draw_queue_inset(
                    ax,
                    queue_data,
                    key,
                    start_ms,
                    end_ms,
                    20 if args.zoom_path_queues else startup_ideal_zoom_ylim,
                    yticks=[0, 10, 20] if args.zoom_path_queues else None,
                    draw_paths=args.zoom_path_queues,
                )

        ax = axes[row_idx][3]
        for key, label, _log_name, color, linestyle in ooo_algos:
            points = base.ooo_points(
                ooo_data[key], start_ms, end_ms, args.max_ooo_points
            )
            if not points:
                continue
            xs, ys = zip(*points)
            line, = ax.plot(
                xs,
                ys,
                color=color,
                linestyle=linestyle,
                linewidth=1.15,
                alpha=0.96,
                label=label,
                solid_capstyle="round",
            )
            if row_idx == 0:
                ood_handles.append(line)
        set_time_ticks(ax, start_ms, end_ms)
        ax.set_ylim(-5, ood_ylims[row_idx])
        ax.set_yticks([0, 100, 200])
        if row_idx == 0:
            ax.set_title("OOD", pad=2.0)
        ax.set_ylabel("OOD (pkts)", labelpad=0.7)
        if row_idx == 1:
            ax.set_xlabel("Time (ms)", labelpad=0.6)
        base.style_axis(ax)
        ax.tick_params(labelleft=True)

    row_centers = [
        (axes[row][0].get_position().y0 + axes[row][0].get_position().y1) / 2.0
        for row in range(2)
    ]
    fig.text(
        0.013,
        row_centers[0],
        WINDOWS[0][0],
        rotation=90,
        ha="center",
        va="center",
        fontsize=7.0,
        fontweight="bold",
    )
    fig.text(
        0.013,
        row_centers[1],
        WINDOWS[1][0],
        rotation=90,
        ha="center",
        va="center",
        fontsize=7.0,
        fontweight="bold",
    )

    queue_legend_x = (
        axes[0][0].get_position().x0 + axes[0][2].get_position().x1
    ) / 2.0
    ood_legend_x = (
        axes[0][3].get_position().x0 + axes[0][3].get_position().x1
    ) / 2.0
    fig.legend(
        handles=queue_handles,
        labels=[handle.get_label() for handle in queue_handles],
        loc="upper center",
        bbox_to_anchor=(queue_legend_x, 0.988),
        ncol=2,
        frameon=False,
        handlelength=1.9,
        columnspacing=0.9,
    )
    if zoom_path_handles:
        fig.legend(
            handles=zoom_path_handles,
            labels=[handle.get_label() for handle in zoom_path_handles],
            loc="upper center",
            bbox_to_anchor=(queue_legend_x, 0.912),
            ncol=4,
            frameon=False,
            fontsize=5.2,
            handlelength=1.35,
            handletextpad=0.35,
            columnspacing=0.65,
        )
    fig.legend(
        handles=ood_handles,
        labels=[handle.get_label() for handle in ood_handles],
        loc="upper center",
        bbox_to_anchor=(ood_legend_x, 0.988),
        ncol=3,
        frameon=False,
        handlelength=1.55,
        columnspacing=0.6,
    )

    save_kwargs = {}
    if args.zoom_path_queues:
        # Freeze the original crop before enlarging legends so the exported
        # page and all data panels retain their original physical dimensions.
        fig.canvas.draw()
        original_bbox = fig.get_tightbbox(fig.canvas.get_renderer()).padded(
            plt.rcParams["savefig.pad_inches"]
        )
        for legend, size in zip(fig.legends, (9.0, 8.5, 8.5)):
            for label in legend.get_texts():
                label.set_fontsize(size)
                label.set_fontfamily("DejaVu Sans")
        zoom_legend = fig.legends[1]
        zoom_legend.set_bbox_to_anchor(
            (queue_legend_x + 0.065, 0.912), transform=fig.transFigure
        )
        fig.canvas.draw()
        zoom_bounds = zoom_legend.get_window_extent(
            fig.canvas.get_renderer()
        ).transformed(fig.transFigure.inverted())
        fig.text(
            zoom_bounds.x0 - 0.009,
            (zoom_bounds.y0 + zoom_bounds.y1) / 2,
            "Insets:", ha="right", va="center", fontsize=8.5,
            fontfamily="DejaVu Sans",
        )
        fig.legends[-1].set_bbox_to_anchor(
            (ood_legend_x - 0.045, 0.988), transform=fig.transFigure
        )
        # Match the existing paper PDF's MediaBox, including its tight crop.
        save_kwargs["bbox_inches"] = Bbox.from_bounds(
            original_bbox.x0, original_bbox.y0,
            519.57080078125 / 72, 190.72071838378906 / 72,
        )
        save_kwargs["pad_inches"] = 0

    out_prefix = os.path.join(output_dir, args.output_name)
    fig.savefig(f"{out_prefix}.pdf", **save_kwargs)
    fig.savefig(f"{out_prefix}.png", **save_kwargs)
    plt.close(fig)
    print(f"saved {out_prefix}.pdf and .png")


if __name__ == "__main__":
    main()
