#!/usr/bin/env python3
"""Draw a double-column min/max queue + OOD figure for 16to4_4eq_path."""

import os

os.environ.setdefault("MPLCONFIGDIR", "/tmp/fap_mplconfig")

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

import draw_16to4_paper_wide_queue_ooo as base


MINMAX_STYLE = [
    ("Max queue across paths", "#4E79A7", "-"),
    ("Min queue across paths", "#F28E2B", "--"),
]
MINMAX_FILL = "#4E79A7"


def queue_minmax(series, start_ms, end_ms, step_ms, smooth_bins):
    grid, paths = base.queue_paths(series, start_ms, end_ms, step_ms, smooth_bins)
    if not paths:
        zeros = np.zeros_like(grid)
        return grid, zeros, zeros
    matrix = np.vstack([y for _path_label, y in paths])
    return grid, np.min(matrix, axis=0), np.max(matrix, axis=0)


def queue_window_ymax(series, start_ms, end_ms, step_ms, smooth_bins):
    _x, _min_q, max_q = queue_minmax(series, start_ms, end_ms, step_ms, smooth_bins)
    return float(np.max(max_q)) if len(max_q) else 0.0


def main():
    parser = base.argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--result-dir", default=base.DEFAULT_RESULT_DIR)
    parser.add_argument("--output-dir", default=None)
    parser.add_argument("--base-ns", type=int, default=2020000000)
    parser.add_argument("--queue-node", type=int, default=0)
    parser.add_argument("--qindex", type=int, default=3)
    parser.add_argument("--next-hops", nargs="+", type=int, default=[2, 3, 4, 5])
    parser.add_argument("--receiver-nodes", nargs="+", type=int, default=[10, 11, 12, 13])
    parser.add_argument("--max-ooo-points", type=int, default=700)
    args = parser.parse_args()

    output_dir = args.output_dir or os.path.join(args.result_dir, "paper_ooo_figures")
    os.makedirs(output_dir, exist_ok=True)

    queue_data = {}
    ooo_data = {}
    for key, label, log_name, _color, _algo_linestyle in base.QUEUE_ALGOS:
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

    fig, axes = plt.subplots(
        2, 4, figsize=(7.16, 2.48),
        gridspec_kw={"width_ratios": [1.0, 1.0, 1.0, 1.18],
                     "hspace": 0.42, "wspace": 0.40},
    )
    fig.subplots_adjust(left=0.075, right=0.992, bottom=0.17, top=0.82)

    queue_ylim = {}
    for row_idx, (row_label, start_ms, end_ms, step_ms, _smooth_bins) in enumerate(base.WINDOWS):
        row_peaks = {}
        for key, _label, _log_name, _color, _algo_linestyle in base.QUEUE_ALGOS:
            q_step_ms = base.queue_step_ms(key, row_label, step_ms)
            row_peaks[key] = queue_window_ymax(
                queue_data[key], start_ms, end_ms, q_step_ms, base.QUEUE_SMOOTH_BINS
            )
        shared_high = max(row_peaks["mprdma"], row_peaks["falcon"])
        queue_ylim[(row_idx, "mprdma")] = max(1.0, shared_high * 1.10)
        queue_ylim[(row_idx, "falcon")] = max(1.0, shared_high * 1.10)
        queue_ylim[(row_idx, "ideal")] = max(1.0, row_peaks["ideal"] * 1.10)

    minmax_handles = []
    ood_handles = []
    for row_idx, (row_label, start_ms, end_ms, step_ms, _smooth_bins) in enumerate(base.WINDOWS):
        for col_idx, (key, label, _log_name, _color, _algo_linestyle) in enumerate(base.QUEUE_ALGOS):
            ax = axes[row_idx][col_idx]
            q_step_ms = base.queue_step_ms(key, row_label, step_ms)
            x, min_q, max_q = queue_minmax(
                queue_data[key], start_ms, end_ms, q_step_ms, base.QUEUE_SMOOTH_BINS
            )
            for style_idx, (_series_label, color, linestyle) in enumerate(MINMAX_STYLE):
                y = max_q if style_idx == 0 else min_q
                line, = ax.plot(
                    x, y, color=color, linestyle=linestyle,
                    alpha=0.92 if row_label == "Convergence" else 0.98,
                    linewidth=1.02 if row_label == "Convergence" else 1.18,
                    label=_series_label, solid_capstyle="round",
                )
                if row_idx == 0 and col_idx == 0:
                    minmax_handles.append(line)
            ax.fill_between(x, min_q, max_q, color=MINMAX_FILL, alpha=0.070, linewidth=0)
            ax.set_xlim(start_ms, end_ms)
            ax.set_ylim(0, queue_ylim[(row_idx, key)])
            if row_idx == 0:
                ax.set_title(label, pad=2.0)
            if col_idx == 0:
                ax.set_ylabel("Queue (KB)", labelpad=0.6)
            if row_idx == 1:
                ax.set_xlabel("Time (ms)", labelpad=0.5)
            base.style_axis(ax)

        ax = axes[row_idx][3]
        for key, label, _log_name, color, algo_linestyle in base.OOO_ALGOS:
            points = base.ooo_points(ooo_data[key], start_ms, end_ms, args.max_ooo_points)
            if not points:
                continue
            xs, ys = zip(*points)
            line, = ax.plot(
                xs, ys, color=color, linestyle=algo_linestyle,
                label=label, solid_capstyle="round",
            )
            if row_idx == 0:
                ood_handles.append(line)
        ax.set_xlim(start_ms, end_ms)
        ax.set_ylim(bottom=-6)
        if row_idx == 0:
            ax.set_title("OOD", pad=2.0)
        ax.set_ylabel("OOD (pkts)", labelpad=0.6)
        if row_idx == 1:
            ax.set_xlabel("Time (ms)", labelpad=0.5)
        base.style_axis(ax)

    row_centers = [
        (axes[row][0].get_position().y0 + axes[row][0].get_position().y1) / 2.0
        for row in range(2)
    ]
    fig.text(0.014, row_centers[0], "Convergence", rotation=90,
             ha="center", va="center", fontsize=7.2, fontweight="bold")
    fig.text(0.014, row_centers[1], "Startup", rotation=90,
             ha="center", va="center", fontsize=7.2, fontweight="bold")

    queue_legend_x = (
        axes[0][0].get_position().x0 + axes[0][2].get_position().x1
    ) / 2.0
    ood_legend_x = (
        axes[0][3].get_position().x0 + axes[0][3].get_position().x1
    ) / 2.0
    fig.legend(
        handles=minmax_handles,
        labels=[h.get_label() for h in minmax_handles],
        loc="upper center",
        bbox_to_anchor=(queue_legend_x, 0.988),
        ncol=2,
        frameon=False,
        handlelength=1.9,
        columnspacing=0.85,
    )
    fig.legend(
        handles=ood_handles,
        labels=[h.get_label() for h in ood_handles],
        loc="upper center",
        bbox_to_anchor=(ood_legend_x, 0.988),
        ncol=3,
        frameon=False,
        handlelength=1.6,
        columnspacing=0.65,
    )

    out_prefix = os.path.join(output_dir, "paper_16to4_wide_queue_minmax_ooo")
    fig.savefig(f"{out_prefix}.pdf")
    fig.savefig(f"{out_prefix}.png")
    plt.close(fig)
    print(f"saved {out_prefix}.pdf and .png")


if __name__ == "__main__":
    main()
