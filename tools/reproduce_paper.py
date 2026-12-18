#!/usr/bin/env python3
"""Reproduce submitted-paper simulation figures without overwriting old results."""
from __future__ import annotations
import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
from datetime import datetime
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SIM = ROOT / 'simulation'
MANIFEST = ROOT / 'tools/paper_figures.json'
INPUT_KEYS = {'TOPOLOGY_FILE', 'FLOW_FILE', 'TRACE_FILE', 'LINK_EVENT_FILE',
              'IDEAL_CONTROLLER_WINDOW_FILE', 'JOB_SEGMENT_FILE'}
OUTPUT_KEYS = {'TRACE_OUTPUT_FILE': 'trace.tr', 'FCT_OUTPUT_FILE': 'fct.txt',
               'PFC_OUTPUT_FILE': 'pfc.txt', 'QLEN_MON_FILE': 'qlen.txt',
               'JCT_OUTPUT_FILE': 'jct.txt', 'OOO_STAT_OUTPUT_FILE': 'ooostat.txt'}


def sha(path):
    h = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            h.update(block)
    return h.hexdigest()


def relative_input(value):
    """Resolve archived absolute paths as well as ns-3 simulation-relative paths."""
    p = Path(value)
    if p.is_absolute():
        try:
            return p.relative_to(ROOT)
        except ValueError:
            # Archived configs may name a different checkout of the same repo.
            if '/simulation/mix/' in value:
                return Path('simulation/mix') / value.split('/simulation/mix/', 1)[1]
            raise ValueError(f'Input outside repository: {value}')
    return Path('simulation') / p


def config_values(path):
    return dict(parts for line in path.read_text().splitlines()
                if len(parts := line.split(None, 1)) == 2 and not line.lstrip().startswith('#'))


def selected(args):
    figures = json.loads(MANIFEST.read_text())
    if args.figures:
        wanted = set(args.figures)
        unknown = wanted - {f['number'] for f in figures}
        if unknown:
            raise ValueError(f'Not simulation figures in this paper: {sorted(unknown)}')
        figures = [f for f in figures if f['number'] in wanted]
    return figures


def unique_jobs(figures):
    return list({j['config']: j for f in figures for j in f['jobs']}.values())


def copy_code(stage):
    for folder in ('analysis', 'tools'):
        for src in (ROOT / folder).rglob('*.py'):
            if '__pycache__' not in src.parts:
                dst = stage / src.relative_to(ROOT)
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(src, dst)


def stage_data(stage, source, figures):
    """Large raw results are read-only links; derived files are never linked."""
    directories = {d for f in figures for d in f['data_dirs']}
    for directory in sorted(directories):
        base = source / directory
        if not base.is_dir():
            raise FileNotFoundError(base)
        for src in base.rglob('*'):
            if not src.is_file() or any(p.startswith('previous_') for p in src.parts):
                continue
            if 'figures' in src.relative_to(base).parts or src.suffix in ('.pdf', '.png', '.tr', '.pyc'):
                continue
            dst = stage / directory / src.relative_to(base)
            dst.parent.mkdir(parents=True, exist_ok=True)
            if src.suffix in ('.txt', '.log') and 'result' in src.relative_to(base).parts:
                dst.symlink_to(src.resolve())
            else:
                shutil.copy2(src, dst)


def preflight(figures, source, running=False):
    missing = []
    for f in figures:
        for d in f['data_dirs']:
            if not (source / d).is_dir():
                missing.append(d)
        for job in f['jobs']:
            cfg = source / job['config']
            if not cfg.is_file():
                missing.append(str(cfg))
                continue
            if running:
                for key, value in config_values(cfg).items():
                    if key in INPUT_KEYS and value not in ('', '0', 'none', 'None'):
                        p = source / relative_input(value)
                        if not p.is_file():
                            missing.append(str(p))
            elif not (source / job['log']).is_file():
                missing.append(str(source / job['log']))
    if missing:
        raise FileNotFoundError('Missing required inputs:\n' + '\n'.join(sorted(set(missing))))


def fit_pdf_page(pdf, page_size):
    """Apply the vector-preserving export from prepare_deepdive_figure_row.py."""
    width, height = page_size
    temporary = pdf.with_name(pdf.stem + '_page.pdf')
    try:
        import fitz
    except ImportError:
        # The fpcc Python 3.8 environment provides PyPDF2 instead of PyMuPDF.
        try:
            from PyPDF2 import PdfReader, PdfWriter
            from PyPDF2.generic import (ArrayObject, DecodedStreamObject,
                                        DictionaryObject, FloatObject, NameObject)
        except ImportError:
            print(f'Warning: neither PyMuPDF nor PyPDF2 installed; skipping page-box resize for {pdf.name}',
                  flush=True)
            return
        reader = PdfReader(str(pdf))
        source = reader.pages[0]
        w, h = float(source.mediabox.width), float(source.mediabox.height)
        scale = min((width - 4) / w, (height - 4) / h)
        # Embed as a Form XObject: transforming page streams directly breaks
        # pattern fills and mesh shading in older PDF libraries.
        form = DecodedStreamObject()
        form.set_data(source.get_contents().get_data())
        form.update({
            NameObject('/Type'): NameObject('/XObject'),
            NameObject('/Subtype'): NameObject('/Form'),
            NameObject('/BBox'): ArrayObject([FloatObject(v) for v in source.mediabox]),
            NameObject('/Resources'): source['/Resources'],
        })
        writer = PdfWriter()
        writer.add_blank_page(width=width, height=height)
        page = writer.pages[-1]
        page[NameObject('/Resources')] = DictionaryObject({
            NameObject('/XObject'): DictionaryObject({
                NameObject('/Figure'): writer._add_object(form.clone(writer)),
            }),
        })
        content = DecodedStreamObject()
        content.set_data(('q %.12f 0 0 %.12f %.12f %.12f cm /Figure Do Q' % (
            scale, scale, (width - w * scale) / 2,
            (height - h * scale) / 2)).encode('ascii'))
        page[NameObject('/Contents')] = writer._add_object(content)
        with temporary.open('wb') as stream:
            writer.write(stream)
    else:
        with fitz.open(pdf) as document, fitz.open() as result:
            size = document[0].rect
            scale = min((width - 4) / size.width, (height - 4) / size.height)
            w, h = size.width * scale, size.height * scale
            page = result.new_page(width=width, height=height)
            page.show_pdf_page(fitz.Rect((width-w)/2, (height-h)/2,
                                        (width+w)/2, (height+h)/2), document, 0)
            result.save(temporary)
    temporary.replace(pdf)


def draw(figures, source, output, name, use_snapshot=True):
    # Never silently reuse a PDF produced by a previous invocation.
    output.mkdir(parents=True, exist_ok=True)
    for f in figures:
        dest = output / f"fig {f['number']}"
        if dest.exists() and not (dest / 'provenance.json').is_file():
            raise FileExistsError(f'{dest} is not a managed figure folder; choose --output elsewhere')
    with tempfile.TemporaryDirectory(prefix='fap-paper-draw-') as tmp:
        stage = Path(tmp)
        copy_code(stage)
        stage_data(stage, source, figures)
        for f in figures:
            snapshot = f.get('paper_snapshot')
            if snapshot and source == ROOT and use_snapshot:
                dst = stage / snapshot
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(source / snapshot, dst)
        reports = []
        for f in figures:
            print(f"Drawing fig {f['number']}: {f['title']}", flush=True)
            # Some legacy scripts expect their default output parent to exist.
            (stage / f['pdf']).parent.mkdir(parents=True, exist_ok=True)
            command = [sys.executable, str(stage / 'tools/paper_plot_worker.py'), name, *f['draw']]
            subprocess.run(command, cwd=stage, check=True,
                           env=dict(os.environ, PYTHONDONTWRITEBYTECODE='1'))
            pdf = stage / f['pdf']
            if not pdf.is_file() or pdf.stat().st_size == 0:
                raise RuntimeError(f'Plot did not produce expected PDF: {pdf}')
            if f.get('pdf_page_size'):
                fit_pdf_page(pdf, f['pdf_page_size'])
            dest = output / f"fig {f['number']}"
            dest.mkdir(exist_ok=True)
            shutil.copy2(pdf, dest / pdf.name)
            # Keep numeric evidence alongside the PDF where the original plot emits it.
            csv_path = pdf.with_suffix('.csv')
            if csv_path.is_file():
                shutil.copy2(csv_path, dest / csv_path.name)
            report = dict(figure=f['number'], data_root=str(source),
                          data_dirs=f['data_dirs'], draw=f['draw'], marshal_name=name,
                          paper_pdf=f['paper_pdf'], pdf_sha256=sha(pdf),
                          pdf_page_size=f.get('pdf_page_size'),
                          layout_source=f.get('layout_source'),
                          paper_snapshot=f.get('paper_snapshot') if source == ROOT and use_snapshot else None,
                          configurations=[dict(path=j['config'], sha256=sha(source / j['config']))
                                          for j in f['jobs']])
            (dest / 'provenance.json').write_text(json.dumps(report, ensure_ascii=False, indent=2)+'\n')
            reports.append(report)
        print(f'{len(reports)} figures saved to {output}', flush=True)


def prepare_runs(work, figures):
    work.mkdir(parents=True, exist_ok=False)
    copy_code(work)
    planned = []
    output_owners = {}
    for job in unique_jobs(figures):
        src = ROOT / job['config']
        cfg = work / job['config']
        cfg.parent.mkdir(parents=True, exist_ok=True)
        log = work / job['log']
        log.parent.mkdir(parents=True, exist_ok=True)
        values = config_values(src)
        for key in INPUT_KEYS & values.keys():
            value = values[key]
            if value in ('', '0', 'none', 'None'):
                continue
            rel = relative_input(value)
            dst = work / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            if not dst.exists():
                shutil.copy2(ROOT / rel, dst)
            values[key] = str(dst)
        outputs = []
        for key, fallback in OUTPUT_KEYS.items():
            if key in values:
                dst = work / relative_input(values[key])
            else:
                # Several microbenchmarks omit optional output keys. Give each
                # job its own fallback, never ns-3's shared cwd default files.
                dst = log.parent / (log.stem + '_' + fallback)
            dst = dst.resolve()
            try:
                dst.relative_to(work)
            except ValueError:
                raise ValueError(f'Output escapes new run directory: {dst}') from None
            if dst in output_owners:
                raise ValueError(f'Shared output: {dst}: {src} / {output_owners[dst]}')
            output_owners[dst] = str(src)
            dst.parent.mkdir(parents=True, exist_ok=True)
            values[key] = str(dst)
            outputs.append(str(dst))
        cfg.write_text('\n'.join(f'{k} {v}' for k,v in values.items())+'\n')
        planned.append(dict(config=str(cfg), log=str(log), outputs=outputs,
                            source_config=str(src), source_sha256=sha(src)))
    (work / 'run_manifest.json').write_text(json.dumps(planned, indent=2)+'\n')
    return planned


def run_one(job, binary):
    env = dict(os.environ, LD_LIBRARY_PATH=str(binary.parents[1]) +
               (':' + os.environ['LD_LIBRARY_PATH'] if os.environ.get('LD_LIBRARY_PATH') else ''))
    for output in job['outputs']:
        if Path(output).exists():
            raise FileExistsError(output)
    log = Path(job['log'])
    # Exclusive creation is also the per-job reservation, before launching ns-3.
    with log.open('x') as stream:
        result = subprocess.run([str(binary), job['config']], cwd=log.parent,
                                env=env, stdout=stream, stderr=subprocess.STDOUT)
    normal = False
    with log.open(errors='replace') as stream:
        for line in stream:
            if line.startswith('Duration:'):
                normal = True
    if result.returncode or not normal:
        raise RuntimeError(f'Failed simulation: {log} (exit={result.returncode}, normal_end={normal})')
    print(f'Done: {log}', flush=True)
    return job['config']


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', choices=('draw', 'run'))
    parser.add_argument('--figures', nargs='+', type=int, help='paper figure numbers; default all 18 pure ns-3 figures')
    parser.add_argument('--marshal-name', default='Marshal', help='display name, e.g. FAP')
    parser.add_argument('--output', type=Path, help='PDF collection directory (default paper_figure); managed figures can be redrawn')
    parser.add_argument('--data-root', type=Path, default=ROOT, help='draw: original repo or a previous isolated run')
    parser.add_argument('--run-dir', type=Path, help='run: a new isolated directory; must not exist')
    parser.add_argument('--jobs', type=int, default=4)
    parser.add_argument('--binary', type=Path, default=SIM / 'build/scratch/third')
    parser.add_argument('--dry-run', action='store_true', help='validate and print plans, never simulate or plot')
    parser.add_argument('--current-fct', action='store_true', help='fig 17: redraw current FCT instead of the preserved paper CSV')
    parser.add_argument('--prepare-only', action='store_true', help='run: materialize relocated configs without executing')
    args = parser.parse_args()
    if args.jobs < 1 or not args.marshal_name.strip():
        parser.error('--jobs must be positive and --marshal-name nonempty')
    figures = selected(args)
    source = args.data_root.resolve()
    preflight(figures, ROOT if args.mode == 'run' else source, args.mode == 'run')
    if args.dry_run:
        for f in figures:
            print(f"fig {f['number']}: {len(f['jobs'])} simulations; " + ' '.join(f['draw']))
        print(f'{len(unique_jobs(figures))} unique simulations')
        return
    if args.mode == 'run':
        work = (args.run_dir or ROOT / 'paper_runs' / datetime.now().strftime('%Y%m%d-%H%M%S-%f')).resolve()
        planned = prepare_runs(work, figures)
        if args.prepare_only:
            print(f'Prepared {len(planned)} jobs in {work}; no simulation executed')
            return
        binary = args.binary.resolve()
        if not binary.is_file():
            raise FileNotFoundError(f'{binary}; first build with python2 ./waf build in simulation/')
        (work / 'binary.json').write_text(json.dumps(dict(
            binary=str(binary), sha256=sha(binary),
            libraries={p.name: sha(p) for p in binary.parents[1].glob('*.so') if p.is_file()}),
            indent=2)+'\n')
        with ThreadPoolExecutor(max_workers=args.jobs) as pool:
            for future in as_completed([pool.submit(run_one, job, binary) for job in planned]):
                future.result()
        source = work
    elif args.prepare_only:
        parser.error('--prepare-only requires run mode')
    draw(figures, source, (args.output or ROOT / 'paper_figure').resolve(), args.marshal_name, not args.current_fct)


if __name__ == '__main__':
    main()
