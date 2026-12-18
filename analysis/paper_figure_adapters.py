#!/usr/bin/env python3
"""Read-only-data adapters for paper plots whose old entry points regenerate inputs."""
import csv
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def dynamic_delay():
    import ooo_dynamic_delay_motivation_4eq_path as wrapper
    exp = wrapper.experiment
    experiments = []
    for delay in (0, 5, 10, 15, 20, 25):
        for algorithm in exp.ALGORITHMS_WITH_MPRDMA:
            # ALGORITHMS is a sequence of algorithm identifiers.
            tag = '_skip_sum_once' if algorithm.startswith('fpcc') else ''
            stem = f'delay{delay}us_{algorithm}{tag}'
            experiments.append((delay, algorithm, exp.CFG_DIR / f'config_{stem}.txt',
                                exp.RESULT_DIR / f'log_{stem}.txt'))
    suffix = '_with_mprdma_skip_sum_once'
    rows, _ = exp.collect_results(experiments, f'ooo_dynamic_delay_summary{suffix}.csv')
    exp.plot_results(rows, exp.ALGORITHMS_WITH_MPRDMA, suffix)


def buffer_sweep():
    import draw_nsdi27_reorder_buffer_jct as style
    root = ROOT / 'simulation/mix/mpeval_nsdi27_incast4_background85_fat250_full_20260916'
    rows = []
    for size in (32, 64, 128, 256, 512, 1200):
        for algorithm in ('marshal', 'ecmp', 'mprdma', 'falcon', 'nscc', 'adaptive'):
            path = root / f'{size}KB/{algorithm}/result/fct_h320_incast_os1_s1_{algorithm}.txt'
            records = [line.split() for line in path.read_text().splitlines() if line.strip()]
            foreground = [r for r in records if ((int(r[0], 16) >> 8) & 65535) < 4]
            if len(foreground) != 4 or len(records) != 5:
                raise RuntimeError(f'Incomplete foreground/background: {path}')
            jct = max(int(r[5]) + int(r[6]) for r in foreground) - 2020000000
            rows.append(dict(buffer_kb=size, algorithm=algorithm,
                             throughput_gbps=4 * 16777216 * 8 / jct))
    output = root / 'figures/incast4_background_os1_buffer'
    output.parent.mkdir(parents=True, exist_ok=True)
    with output.with_suffix('.csv').open('w', newline='') as stream:
        writer = csv.DictWriter(stream, fieldnames=rows[0].keys())
        writer.writeheader()
        writer.writerows(rows)
    style.draw(rows, [(f'{k}KB', k) for k in (32, 64, 128, 256, 512, 1200)],
               output, 'Goodput (Gb/s)', show_inset=False, bdp_kb=156,
               marker_size=6.5, combined_font_scale=True, figure_width=3.75,
               figure_height=2.58, font_multiplier=1.2, legend_columns=3,
               boxed_axes=True, value_key='throughput_gbps', bdp_label_left=False,
               bdp_label_y=0.13, legend_anchor_y=1.025)


def ablation():
    import argparse
    parser = argparse.ArgumentParser()
    parser.add_argument("--paper-row", action="store_true")
    args = parser.parse_args(sys.argv[2:])
    import draw_nsdi27_permutation_ablation_ood_only as plot
    source = plot.source
    variants = {a: (color, hatch) for a, _, color, hatch in source.VARIANTS}
    variants['swift_rps'] = ('#9D755D', '///')
    rows = []
    for algorithm in plot.LABELS:
        hist = plot.summary.read_reorder_hist(
            source.EXPERIMENT / f'result/ooostat_{source.SCENARIO}_{algorithm}.txt', '# degree_hist')
        color, hatch = variants[algorithm]
        rows.append(dict(algorithm=algorithm, color=color, hatch=hatch,
                         nic_ood_avg=sum(v*c for v,c in hist.items()) / sum(hist.values()),
                         nic_ood_p99=plot.summary.hist_percentile(hist, .99),
                         nic_ood_max=max(v for v,c in hist.items() if c)))
    plot.OUTPUT_BASE.parent.mkdir(parents=True, exist_ok=True)
    plot.draw(rows, paper_row=args.paper_row)


def transport_recovery():
    import draw_transport_recovery as plot
    base = ROOT / 'simulation/mix/mpeval_nsdi27/h320_alltoall_os1_transport_recovery_rto100'
    replacements = {
        'ecmp': base.with_name('h320_alltoall_os1_transport_recovery_irn320us'),
        'nscc': base.with_name('h320_alltoall_os1_transport_recovery_uet_sleek100us'),
    }
    rows = [plot.collect(replacements.get(a, base), a) for a in plot.ALGORITHMS]
    output = base / 'figures'
    output.mkdir(parents=True, exist_ok=True)
    plot.write_csv(rows, output / 'nsdi27_transport_recovery_combined_os1.csv')
    plot.draw_combined(rows, output)


def fairness():
    import draw_nsdi27_incast32_throughput_fairness as plot
    snapshot = ROOT / 'simulation/mix/mpeval_nsdi27/figures/nsdi27_incast32_throughput_fairness.csv'
    if not snapshot.exists():
        # A new isolated run has no paper snapshot: use only its fresh FCTs.
        sys.argv = [sys.argv[0]]
        plot.main()
        return
    with snapshot.open() as stream:
        records = list(csv.DictReader(stream))
    groups = []
    summaries = []
    for algorithm, label in plot.summary.ALGOS:
        rows = [r for r in records if r['algorithm'] == algorithm]
        if len(rows) != 32:
            raise RuntimeError(f'Expected 32 snapshot rows for {algorithm}')
        values = plot.np.asarray([float(r['throughput_gbps']) for r in rows])
        mean = values.mean()
        normalized = values / mean
        jain = values.sum() ** 2 / (len(values) * plot.np.square(values).sum())
        groups.append(dict(algorithm=algorithm, label=label, values=normalized, jain=jain))
        summaries.append(dict(algorithm=algorithm, jain_fairness=jain,
                              mean_throughput_gbps=mean))
    plot.draw(groups, plot.DEFAULT_OUTPUT)
    plot.write_csv(records, plot.DEFAULT_OUTPUT.with_suffix('.csv'))
    plot.write_csv(summaries, plot.DEFAULT_OUTPUT.with_name(plot.DEFAULT_OUTPUT.name + '_summary.csv'))


if __name__ == '__main__':
    {'dynamic': dynamic_delay, 'buffer': buffer_sweep, 'ablation': ablation,
     'recovery': transport_recovery, 'fairness': fairness}[sys.argv[1]]()
