#!/usr/bin/env python3
"""Run isolated EQDS RTS/Marshal experiments using existing NSDI27 inputs.

Existing outputs are never overwritten. --resume skips validated complete runs;
use a new --output directory to retry incomplete runs. --smoke uses temporary
inputs/results and removes them automatically after validation.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SIM = ROOT / "simulation"
REFERENCE = SIM / "mix/mpeval_nsdi27"
DEFAULT_OUTPUT = SIM / "mix/mpeval_nsdi27_eqds_rts_paced"
HTSIM_OUTPUT = SIM / "mix/mpeval_nsdi27_eqds_htsim_spray"
SCENARIOS = [f"h320_{w}_{t}_s1" for w in ("alltoall", "incast", "permutation")
             for t in ("os1", "os4_prune")]
sys.path.insert(0, str(ROOT / "analysis"))
from draw_nsdi27_eval_summary import read_jct_ms, read_permutation_jct_ms, read_reorder_hist, hist_percentile


def write_new(path, content):
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.exists():
        if path.read_text() != content:
            raise RuntimeError(f"refusing to overwrite {path}")
        return
    with path.open("x") as f:
        f.write(content)


def generate(output, smoke=False, path_selection="random"):
    manifest = {}
    for scenario in SCENARIOS:
        ref = REFERENCE / scenario / "config"
        dest = output / scenario / "config"
        for filename in ("topology.txt", "flow.txt", "trace.txt"):
            original = (ref / filename).read_text()
            manifest[str(ref / filename)] = hashlib.sha256((ref / filename).read_bytes()).hexdigest()
            content = original
            if smoke and filename == "flow.txt":
                flows = [line.split() for line in original.splitlines()[1:17]]
                for flow in flows: flow[4] = "64500"  # exercises partial final packets
                content = str(len(flows)) + "\n" + "\n".join(" ".join(f) for f in flows) + "\n"
            write_new(dest / filename, content)
        source = ref / f"config_{scenario}_marshal.txt"
        manifest[str(source)] = hashlib.sha256(source.read_bytes()).hexdigest()
        for algo in ("eqds", "marshal"):
            updates = {"RX_RELIABILITY_MODE": "1", "REORDER_BUFFER_SIZE_BYTES": "1200000"}
            if smoke:
                updates.update(SIMULATOR_STOP_TIME="2.04", ERROR_RATE_PER_LINK="0.01")
            if algo == "eqds":
                updates.update(CC_MODE="101", ROUTING_MODE="1", MULTIPATH_PATH_SELECTION="0",
                               MULTIPATH_NUM_PATHS="16", OOO_SEND_MODE="0", HAS_WIN="0",
                               PATH_PROBE_BASED_OOO_SEND="0", FPCC_SSPROBE="0",
                               FPCC_PROBE_RAMPUP="0", SSPROBE_BW_PROBE_RED="0",
                               EQDS_WINDOW_PACKETS="0", EQDS_RTS_RTT_FACTOR="10",
                               PRINT_EQDS="1" if smoke else "0")
                if path_selection == "htsim":
                    updates.update(ROUTING_MODE="3", MULTIPATH_PATH_SELECTION="101")
            lines = []
            for line in source.read_text().splitlines():
                fields = line.split()
                if fields and fields[0] in updates:
                    line = fields[0] + " " + updates.pop(fields[0])
                elif len(fields) > 1 and fields[0] in ("TOPOLOGY_FILE", "FLOW_FILE", "TRACE_FILE"):
                    line = fields[0] + " " + str(dest / Path(fields[1]).name)
                elif len(fields) > 1 and "/result/" in fields[1]:
                    line = fields[0] + " " + str(output / scenario / "result" / Path(fields[1]).name.replace("_marshal", "_" + algo))
                lines.append(line)
            lines += [key + " " + value for key, value in updates.items()]
            write_new(dest / f"config_{scenario}_{algo}.txt", "\n".join(lines) + "\n")
    write_new(output / "reference_sha256.json", json.dumps(manifest, indent=2) + "\n")


def collect_one(output, scenario, algo):
    directory = output / scenario
    result = directory / "result"
    flow_rows = [l.split() for l in (directory / "config/flow.txt").read_text().splitlines()[1:] if l.strip()]
    expected = len(flow_rows)
    fct = result / f"fct_{scenario}_{algo}.txt"
    fct_rows = [l.split() for l in fct.read_text().splitlines() if l.strip() and not l.startswith("#")]
    if len(fct_rows) != expected or sum(int(f[4]) for f in fct_rows) != sum(int(f[4]) for f in flow_rows):
        raise RuntimeError(f"{scenario}/{algo}: incomplete flows/bytes ({len(fct_rows)}/{expected})")
    if len({tuple(f[:4]) for f in fct_rows}) != expected or any(int(f[6]) <= 0 for f in fct_rows):
        raise RuntimeError(f"{scenario}/{algo}: duplicate flows or invalid FCT")
    if "permutation" in scenario:
        values, _ = read_permutation_jct_ms(fct)
    else:
        values, complete, counts = read_jct_ms(result / f"jct_{scenario}_{algo}.txt")
        if not complete or sum(counts) != expected or len(values) != 1:
            raise RuntimeError(f"{scenario}/{algo}: incomplete JCT")
    log = (result / f"log_{algo}.txt").read_text()
    if "Duration:" not in log or "aborted." in log or "assert failed" in log:
        raise RuntimeError(f"{scenario}/{algo}: abnormal simulation termination")
    if algo == "eqds":
        summaries = [l for l in log.splitlines() if l.startswith("[EQDS_SUMMARY]")]
        if len(summaries) != expected: raise RuntimeError("missing EQDS completion counters")
        for line in summaries:
            fields = dict(item.split("=", 1) for item in line.split()[1:])
            if int(fields["consumed"]) + int(fields["credit"]) != int(fields["pull"]) * 1000:
                raise RuntimeError("EQDS credit conservation failed")
        if "[EQDS_SEND]" in log:
            validate_credit_trace(log)
    ooo = result / f"ooostat_{scenario}_{algo}.txt"
    histograms = [read_reorder_hist(ooo, section) for section in
                  ("# degree_hist", "# buffer_hist", "# qp_degree_hist")]
    if any(sum(h.values()) <= 0 for h in histograms): raise RuntimeError("empty OOD histogram")
    hist = histograms[0]
    return dict(scenario=scenario, algorithm=algo, flows=expected, jct_ms=values[0],
                ood_p99=hist_percentile(hist, .99), ood_max=max(hist),
                ood_avg=sum(k*v for k,v in hist.items())/sum(hist.values()))


def validate_credit_trace(log):
    """Check issued-credit causality, conservation and NIC aggregate pacing."""
    issued, nic_time = {}, {}
    sends = 0
    for line in log.splitlines():
        if not line.startswith(("[EQDS_PULL]", "[EQDS_SEND]")): continue
        parts = line.split(); now = int(parts[1])
        fields = dict(item.split("=", 1) for item in parts[2:])
        key = (fields["src"], fields["dst"], fields["sport"])
        pull = int(fields["pull"])
        if parts[0] == "[EQDS_PULL]":
            previous = issued.get(key, 0)
            if pull > previous:
                if pull != previous + 1: raise RuntimeError("nonsequential issued credit")
                nic = fields["nic"]
                # 100Gb/s NIC, 1000-byte payload + 60-byte simulated wire headers.
                if nic in nic_time and now - nic_time[nic] < 85:
                    raise RuntimeError("receiver exceeded aggregate credit pacing")
                nic_time[nic] = now; issued[key] = pull
        else:
            sends += 1
            if pull > issued.get(key, 0): raise RuntimeError("data preceded its credit grant")
            if int(fields["consumed"]) + int(fields["credit"]) != pull * 1000:
                raise RuntimeError("per-transmission credit conservation failed")
    if not sends: raise RuntimeError("no data credit trace")


def run_one(output, scenario, algo, resume):
    result = output / scenario / "result"
    result.mkdir(exist_ok=True)
    if (result / f"log_{algo}.txt").exists():
        if resume: return collect_one(output, scenario, algo)
        raise RuntimeError(f"existing run: {scenario}/{algo}; use --resume or a new --output")
    config = output / scenario / f"config/config_{scenario}_{algo}.txt"
    # Check every simulator output path before starting the binary (which uses fopen w).
    for line in config.read_text().splitlines():
        fields = line.split()
        if len(fields) > 1 and "/result/" in fields[1] and Path(fields[1]).exists():
            raise RuntimeError(f"refusing to overwrite simulator output {fields[1]}")
    with (result / f"log_{algo}.txt").open("x") as log:
        subprocess.run([str(SIM / "build/scratch/third"), str(config)], cwd=SIM,
                       env=dict(os.environ, LD_LIBRARY_PATH=str(SIM / "build")),
                       stdout=log, stderr=subprocess.STDOUT, check=True)
    return collect_one(output, scenario, algo)


def reuse_marshal(output, reference):
    """Copy validated Marshal results only when inputs and configuration match."""
    manifest = {}
    for scenario in SCENARIOS:
        collect_one(reference, scenario, "marshal")
        source, target = reference / scenario, output / scenario
        config = f"config/config_{scenario}_marshal.txt"
        expected = (source / config).read_text().replace(str(source), str(target))
        if expected != (target / config).read_text():
            raise RuntimeError(f"Marshal reference configuration differs: {scenario}")
        for filename in ("topology.txt", "flow.txt", "trace.txt"):
            if (source / "config" / filename).read_bytes() != (target / "config" / filename).read_bytes():
                raise RuntimeError(f"Marshal reference input differs: {scenario}/{filename}")
        (target / "result").mkdir(exist_ok=True)
        for src in sorted((source / "result").iterdir()):
            if not src.is_file() or "_marshal" not in src.name:
                continue
            data = src.read_bytes()
            dest = target / "result" / src.name
            if dest.exists():
                if dest.read_bytes() != data:
                    raise RuntimeError(f"refusing to overwrite {dest}")
            else:
                with dest.open("xb") as stream:
                    stream.write(data)
            manifest[str(src)] = hashlib.sha256(data).hexdigest()
    write_new(output / "marshal_reference.json", json.dumps(manifest, indent=2) + "\n")


def run(output, jobs, smoke=False, resume=False, generate_only=False,
        path_selection="random", marshal_reference=None):
    generate(output, smoke, path_selection)
    if generate_only: return
    if not resume and any((output / s / "result" / f"log_{a}.txt").exists()
                          for s in SCENARIOS for a in ("eqds", "marshal")):
        raise RuntimeError("Existing runs found; use --resume or a new --output before launching simulations")
    rows = []
    algorithms = ("eqds", "marshal")
    if marshal_reference is not None:
        if smoke:
            raise ValueError("formal Marshal results cannot be reused for smoke inputs")
        reuse_marshal(output, marshal_reference)
        rows.extend(collect_one(output, s, "marshal") for s in SCENARIOS)
        algorithms = ("eqds",)
    with ThreadPoolExecutor(jobs) as pool:
        tasks = {pool.submit(run_one, output, s, a, resume): (s, a)
                 for s in SCENARIOS for a in algorithms}
        for task in as_completed(tasks):
            row = task.result(); rows.append(row)
            print(json.dumps(row), flush=True)
    rows.sort(key=lambda r: (r["scenario"], r["algorithm"]))
    write_new(output / "validation.json", json.dumps(rows, indent=2) + "\n")
    for filename, expected in json.loads((output / "reference_sha256.json").read_text()).items():
        if hashlib.sha256(Path(filename).read_bytes()).hexdigest() != expected:
            raise RuntimeError(f"reference changed: {filename}")
    if marshal_reference is not None:
        for filename, expected in json.loads((output / "marshal_reference.json").read_text()).items():
            if hashlib.sha256(Path(filename).read_bytes()).hexdigest() != expected:
                raise RuntimeError(f"Marshal reference changed: {filename}")
    if not smoke:
        figures = [output / ("figures/eqds_rts_marshal_jct_ood" + ext) for ext in (".pdf", ".png", ".csv")]
        if not (resume and all(p.exists() for p in figures)):
            subprocess.run([sys.executable, str(ROOT / "analysis/draw_eqds_marshal.py"),
                            "--input-dir", str(output)], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--path-selection", choices=("random", "htsim"), default="random")
    parser.add_argument("--reuse-marshal", type=Path,
                        help="reuse validated Marshal results with identical configuration and inputs")
    parser.add_argument("--jobs", type=int, default=6)
    parser.add_argument("--resume", action="store_true")
    parser.add_argument("--generate-only", action="store_true")
    parser.add_argument("--smoke", action="store_true")
    args = parser.parse_args()
    if args.jobs < 1: parser.error("--jobs must be positive")
    if args.smoke and args.reuse_marshal: parser.error("--smoke cannot reuse formal Marshal results")
    if args.smoke:
        with tempfile.TemporaryDirectory(prefix="fap-eqds-") as tmp:
            run(Path(tmp), args.jobs, True, path_selection=args.path_selection)
        print("EQDS/Marshal six-scenario lossy smoke passed; temporary outputs removed.")
    else:
        output = args.output or (HTSIM_OUTPUT if args.path_selection == "htsim" else DEFAULT_OUTPUT)
        run(output.resolve(), args.jobs, resume=args.resume, generate_only=args.generate_only,
            path_selection=args.path_selection,
            marshal_reference=args.reuse_marshal.resolve() if args.reuse_marshal else None)


if __name__ == "__main__":
    main()
