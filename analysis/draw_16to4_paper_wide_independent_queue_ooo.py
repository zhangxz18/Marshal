#!/usr/bin/env python3
"""Draw a compact 2x3 queue/OOD figure for 16to4_4eq_path."""

import os
import math

os.environ.setdefault("MPLCONFIGDIR", "/tmp/fap_mplconfig")

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

import draw_16to4_paper_wide_queue_ooo as base
import draw_16to4_paper_wide_queue_minmax_ooo as minmax_base


MAIN_START_MS = 0.0
MAIN_END_MS = 3.0
ZOOM_START_MS = 1.5
ZOOM_END_MS = 2.5
QUEUE_STEP_MS = 0.002
IDEAL_QUEUE_STEP_MS = 0.010
OOD_MAX_POINTS = 900
GAP_ANNOTATION_WINDOW_MS = (0.0, 0.05)


def queue_step_ms(algo_key):
    if algo_key == "ideal":
        return IDEAL_QUEUE_STEP_MS
    return QUEUE_STEP_MS


def padded_limit(ymax, min_high=1.0):
    return max(min_high, ymax * 1.10)


def nice_limit(ymax):
    if ymax <= 0:
        return 1.0
    if ymax <= 12:
        return float(max(5, int(math.ceil(ymax / 5.0) * 5)))
    if ymax <= 250:
        return float(max(50, int(math.ceil(ymax / 50.0) * 50)))
    return float(max(100, int(math.ceil(ymax / 100.0) * 100)))


def nice_ticks(limit):
    if limit <= 10:
        return [0, int(limit / 2), int(limit)]
    if limit <= 250:
        return [0, int(limit / 2), int(limit)]
    return [0, int(limit)]


def minmax_window_ymax(queue_data, start_ms, end_ms):
    peaks = {}
    for key, _label, _log_name, _color, _linestyle in base.QUEUE_ALGOS:
        _x, _min_q, max_q = minmax_base.queue_minmax(
            queue_data[key], start_ms, end_ms, queue_step_ms(key), base.QUEUE_SMOOTH_BINS
        )
        peaks[key] = float(np.max(max_q)) if len(max_q) else 0.0
    return peaks


def set_compact_ticks(ax, start_ms, end_ms):
    ax.set_xlim(start_ms, end_ms)
    if end_ms - start_ms >= 2.5:
        ax.set_xticks([0, 1, 2, 3])
    else:
        ax.set_xticks([1.5, 2.0, 2.5])


def draw_minmax_queue(ax, x, min_q, max_q, row_alpha=0.92):
    handles = []
    for idx, (label, color, linestyle) in enumerate(minmax_base.MINMAX_STYLE):
        y = max_q if idx == 0 else min_q
        line, = ax.plot(
            x, y,
            color=color,
            linestyle=linestyle,
            linewidth=1.12,
            alpha=row_alpha,
            solid_capstyle="round",
            label=label,
        )
        handles.append(line)
    ax.fill_between(
        x, min_q, max_q,
        color=minmax_base.MINMAX_FILL,
        alpha=0.075,
        linewidth=0,
    )
    return handles


def style_inset(ax):
    ax.set_facecolor((1, 1, 1, 0.94))
    ax.grid(axis="y", linewidth=0.25, alpha=0.25)
    for spine in ax.spines.values():
        spine.set_linewidth(0.55)
        spine.set_color("#444444")
    ax.tick_params(direction="out", length=1.6, width=0.5, pad=0.8,
                   labelsize=5.0)
    ax.margins(x=0)


def peak_gap_annotation(x, min_q, max_q, search_start_ms, search_end_ms):
    mask = (x >= search_start_ms) & (x <= search_end_ms)
    if not np.any(mask):
        return None
    idxs = np.flatnonzero(mask)
    gap = max_q[idxs] - min_q[idxs]
    peak_idx = idxs[int(np.argmax(gap))]
    return x[peak_idx], min_q[peak_idx], max_q[peak_idx], max_q[peak_idx] - min_q[peak_idx]


def draw_gap_annotation(ax, peak_x, ymin, ymax, gap_kb, x_offset_ms=0.11):
    x_span = MAIN_END_MS - MAIN_START_MS
    anno_x = min(peak_x + x_offset_ms, MAIN_START_MS + 0.24 * x_span)
    cap = 0.020 * x_span
    color = "#333333"
    ax.annotate(
        "",
        xy=(anno_x, ymax),
        xytext=(anno_x, ymin),
        arrowprops=dict(
            arrowstyle="<->",
            color=color,
            linewidth=0.75,
            shrinkA=0,
            shrinkB=0,
            mutation_scale=7.2,
        ),
        zorder=5,
    )
    ax.plot([anno_x - cap, anno_x + cap], [ymax, ymax],
            color=color, linewidth=0.75, solid_capstyle="butt", zorder=5)
    ax.plot([anno_x - cap, anno_x + cap], [ymin, ymin],
            color=color, linewidth=0.75, solid_capstyle="butt", zorder=5)
    ax.text(
        anno_x + cap * 1.35,
        (ymin + ymax) / 2.0,
        "%dKB" % int(round(gap_kb)),
        ha="left",
        va="center",
        fontsize=5.7,
        color=color,
        bbox=dict(facecolor="white", edgecolor="none", alpha=0.82, pad=0.5),
        zorder=6,
    )


def main():
    parser = base.argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--result-dir", default=base.DEFAULT_RESULT_DIR)
    parser.add_argument("--output-dir", default=None)
    parser.add_argument("--base-ns", type=int, default=2020000000)
    parser.add_argument("--queue-node", type=int, default=0)
    parser.add_argument("--qindex", type=int, default=3)
    parser.add_argument("--next-hops", nargs="+", type=int, default=[2, 3, 4, 5])
    parser.add_argument("--receiver-nodes", nargs="+", type=int, default=[10, 11, 12, 13])
    parser.add_argument("--max-ooo-points", type=int, default=OOD_MAX_POINTS)
    args = parser.parse_args()

    output_dir = args.output_dir or os.path.join(args.result_dir, "paper_ooo_figures")
    os.makedirs(output_dir, exist_ok=True)

    queue_data = {}
    ooo_data = {}
    for key, label, log_name, _color, _linestyle in base.QUEUE_ALGOS:
        log_path = os.path.join(args.result_dir, log_name)
        if not os.path.exists(log_path):
            raise SystemExit(f"[error] missing log: {log_path}")
        queue_data[key] = base.parse_path_queues(
            log_path, args.queue_node, args.qindex, args.next_hops, args.base_ns
        )
        ooo_data[key] = base.parse_ooo(log_path, args.receiver_nodes, args.base_ns)
        print(
            f"{label}: {sum(len(v) for v in queue_data[key].values())} queue samples, "
            f"{len(ooo_data[key])} OOO samples"
        )

    main_peaks = minmax_window_ymax(queue_data, MAIN_START_MS, MAIN_END_MS)
    zoom_peaks = minmax_window_ymax(queue_data, ZOOM_START_MS, ZOOM_END_MS)
    shared_queue_high = padded_limit(max(main_peaks["mprdma"], main_peaks["falcon"]))
    shared_zoom_high = padded_limit(max(zoom_peaks["mprdma"], zoom_peaks["falcon"]))
    queue_ylim = {
        "mprdma": shared_queue_high,
        "falcon": shared_queue_high,
        "ideal": 20.0,
    }
    zoom_ylim = {
        "mprdma": nice_limit(shared_zoom_high),
        "falcon": nice_limit(shared_zoom_high),
        "ideal": nice_limit(padded_limit(zoom_peaks["ideal"])),
    }

    ood_peak = 0.0
    for key, _label, _log_name, _color, _linestyle in base.QUEUE_ALGOS:
        points = base.ooo_points(ooo_data[key], MAIN_START_MS, MAIN_END_MS, args.max_ooo_points)
        if points:
            ood_peak = max(ood_peak, max(v for _t, v in points))

    fig, axes = plt.subplots(
        2, 3, figsize=(5.98, 2.72),
        gridspec_kw={"hspace": 0.38, "wspace": 0.34},
    )
    fig.subplots_adjust(left=0.090, right=0.992, bottom=0.17, top=0.86)

    queue_handles = []
    for col_idx, (key, label, _log_name, algo_color, algo_linestyle) in enumerate(base.QUEUE_ALGOS):
        q_step = queue_step_ms(key)
        ax = axes[0][col_idx]
        x, min_q, max_q = minmax_base.queue_minmax(
            queue_data[key], MAIN_START_MS, MAIN_END_MS, q_step, base.QUEUE_SMOOTH_BINS
        )
        handles = draw_minmax_queue(ax, x, min_q, max_q)
        if key in ("mprdma", "falcon"):
            peak = peak_gap_annotation(
                x, min_q, max_q,
                GAP_ANNOTATION_WINDOW_MS[0], GAP_ANNOTATION_WINDOW_MS[1]
            )
            if peak is not None:
                draw_gap_annotation(
                    ax, *peak,
                    x_offset_ms=0.17 if key == "falcon" else 0.11,
                )
        if col_idx == 0:
            queue_handles = handles
        set_compact_ticks(ax, MAIN_START_MS, MAIN_END_MS)
        ax.set_ylim(0, queue_ylim[key])
        ax.set_title(label, pad=2.0)
        if col_idx == 0:
            ax.set_ylabel("Queue (KB)", labelpad=0.7)
        base.style_axis(ax)

        if key != "ideal":
            inset = ax.inset_axes([0.47, 0.44, 0.49, 0.44])
            zx, zmin_q, zmax_q = minmax_base.queue_minmax(
                queue_data[key], ZOOM_START_MS, ZOOM_END_MS, q_step, base.QUEUE_SMOOTH_BINS
            )
            draw_minmax_queue(inset, zx, zmin_q, zmax_q, row_alpha=0.95)
            set_compact_ticks(inset, ZOOM_START_MS, ZOOM_END_MS)
            inset.set_ylim(0, zoom_ylim[key])
            inset.set_yticks(nice_ticks(zoom_ylim[key]))
            style_inset(inset)

        ax = axes[1][col_idx]
        points = base.ooo_points(ooo_data[key], MAIN_START_MS, MAIN_END_MS, args.max_ooo_points)
        if points:
            xs, ys = zip(*points)
            ax.plot(
                xs, ys,
                color=algo_color,
                linestyle=algo_linestyle,
                linewidth=1.20,
                alpha=0.96,
                solid_capstyle="round",
            )
        set_compact_ticks(ax, MAIN_START_MS, MAIN_END_MS)
        ax.set_ylim(-5, padded_limit(ood_peak))
        if col_idx == 0:
            ax.set_ylabel("OOD (pkts)", labelpad=0.7)
        ax.set_xlabel("Time (ms)", labelpad=0.6)
        base.style_axis(ax)

    fig.legend(
        handles=queue_handles,
        labels=[h.get_label() for h in queue_handles],
        loc="upper center",
        bbox_to_anchor=(0.50, 0.990),
        ncol=2,
        frameon=False,
        handlelength=1.9,
        columnspacing=0.9,
    )

    out_prefix = os.path.join(output_dir, "paper_16to4_wide_independent_queue_ooo")
    fig.savefig(f"{out_prefix}.pdf")
    fig.savefig(f"{out_prefix}.png")
    plt.close(fig)
    print(f"saved {out_prefix}.pdf and .png")


if __name__ == "__main__":
    main()
