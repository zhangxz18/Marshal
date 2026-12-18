#!/usr/bin/env python3
"""Generate, run, and plot the bidirectional dynamic-delay experiment.

Four foreground multipath flows share two equal-cost paths.  At 2.040 s,
20 ms after the flows start, link 1--3 changes in both directions from the
baseline 2-us delay to 2+delta us.  Therefore data path 0--3--1 becomes
exactly delta us slower than path 0--2--1, without any cross traffic; the
reverse ACK path through the same link receives the same added delay.
"""

import argparse
import csv
import math
import os
import re
import subprocess
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

os.environ.setdefault("MPLCONFIGDIR", "/tmp/fap_mplconfig")

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt


REPO = Path(__file__).resolve().parents[1]
SIM = REPO / "simulation"
EXP = SIM / "mix/MultipathTest/ooo_dynamic_delay_motivation"
CFG_DIR = EXP / "config"
RESULT_DIR = EXP / "result"
SIM_BINARY = SIM / "build/scratch/third"

TOPOLOGY_SOURCE = (
    SIM / "mix/MultipathTest/ooo_delay_motivation/config/topology_cross0.txt"
)
BASE_CONFIGS = {
    "mprdma": (
        SIM
        / "mix/MultipathTest/4to4_2eq_path/config/"
        "config_4to4_2eq_path_mprdma.txt"
    ),
    "falcon": (
        SIM
        / "mix/MultipathTest/heteflow_long/config/config_heteflow_long_falcon.txt"
    ),
    "ideal": (
        SIM
        / "mix/MultipathTest/16to4_4eq_path/config/"
        "config_16to4_4eq_path_ideal.txt"
    ),
    "fpcc_deficit_ssprobe_pru_ooo_send_rateopt": (
        SIM
        / "mix/MultipathTest/4to4_2eq_path/config/"
        "config_4to4_2eq_path_fpcc_deficit_ssprobe_pru_ooo_send_rateopt.txt"
    ),
}
ALGORITHMS = (
    "falcon",
    "ideal",
    "fpcc_deficit_ssprobe_pru_ooo_send_rateopt",
)
ALGORITHMS_WITH_MPRDMA = ("mprdma",) + ALGORITHMS
LABELS = {
    "mprdma": "MP-RDMA",
    "falcon": "Falcon",
    "ideal": "Ideal Controller",
    "fpcc_deficit_ssprobe_pru_ooo_send_rateopt": "Marshal",
}
PAPER_STYLES = {
    "mprdma": {
        "color": "#B07AA1",
        "marker": "^",
        "linestyle": "-.",
        "markerfacecolor": "white",
    },
    "falcon": {
        "color": "#0072B2",
        "marker": "s",
        "linestyle": (0, (4, 2)),
        "markerfacecolor": "white",
    },
    "ideal": {
        "color": "#009E73",
        "marker": "D",
        "linestyle": (0, (5, 1, 1, 1)),
        "markerfacecolor": "white",
    },
    "fpcc_deficit_ssprobe_pru_ooo_send_rateopt": {
        "color": "#D55E00",
        "marker": "o",
        "linestyle": "-",
        "markerfacecolor": "#D55E00",
    },
    "theory": {
        "color": "#3F3F3F",
        "marker": None,
        "linestyle": (0, (3, 1.6)),
        "markerfacecolor": "none",
        "linewidth": 1.35,
    },
}

FLOW_START_S = 2.020
DELAY_CHANGE_S = FLOW_START_S + 0.020
BASE_LINK_DELAY_US = 2
STOP_TIME_S = 2.100
MEASURE_START_NS = 2_050_000_000
MEASURE_END_NS = 2_099_000_000
MTU_BYTES = 1000
FLOW_BYTES = 4_000_000_000
MAX_FLOW_BYTES = 2**32 - 1
FOREGROUND_FLOWS = ((6, 10), (7, 11), (8, 12), (9, 13))
NUM_LOGICAL_PATHS = 8
OOO_SEND_MAX_SKIP_PKTS = 100
Y_TICK_INTERVAL_PKTS = 20
LINK_RATE_BPS = 100_000_000_000
INITIAL_BASE_RTT_NS = 16_320
IDEAL_QUEUE_BYTES = 40_000
# A small excess over exact fair-share pacing lets the fixed BDP+queue
# windows fill without a per-QP line-rate startup burst.
IDEAL_PACING_HEADROOM = 1.02
IDEAL_CONTROLLER_FILE = CFG_DIR / "ideal_controller.txt"
TARGET_FLOW_SRC = 7
TARGET_FLOW_DST = 11
TARGET_RECEIVER_NODE = TARGET_FLOW_DST
FAST_PATH_NEXT_HOPS = (2,)
QUEUE_TRACE_NODES = (0, 2, 3)
NIC_LEVEL_METRICS = False
RECEIVER_NODES = (TARGET_RECEIVER_NODE,)
TRACE_ALL_FOREGROUND_PATH_RATES = False
PATH_RATE_TRACE_WILDCARD = 2**32 - 1

plt.rcParams.update(
    {
        "font.family": "sans-serif",
        "font.sans-serif": ["DejaVu Sans"],
        "mathtext.fontset": "dejavusans",
        "font.size": 7,
        "axes.labelsize": 8,
        "xtick.labelsize": 7,
        "ytick.labelsize": 7,
        "legend.fontsize": 7.5,
        "axes.linewidth": 0.8,
        "axes.axisbelow": True,
        "lines.linewidth": 1.6,
        "lines.markersize": 4.2,
        "pdf.fonttype": 42,
        "ps.fonttype": 42,
        "savefig.dpi": 300,
        "savefig.bbox": "tight",
        "savefig.pad_inches": 0.02,
    }
)


def percentile(values, pct):
    if not values:
        return 0.0
    ordered = sorted(values)
    index = int(round((len(ordered) - 1) * pct / 100.0))
    return ordered[max(0, min(index, len(ordered) - 1))]


def upsert_config(lines, key, value):
    """Replace a config key once, removing any duplicate occurrences."""
    prefix = key + " "
    replacement = f"{key} {value}\n"
    found = False
    output = []
    for line in lines:
        if line.startswith(prefix):
            if not found:
                output.append(replacement)
                found = True
        else:
            output.append(line)
    if not found:
        output.append(replacement)
    return output


def sim_relative(path):
    return path.relative_to(SIM).as_posix()


def write_static_inputs():
    CFG_DIR.mkdir(parents=True, exist_ok=True)
    RESULT_DIR.mkdir(parents=True, exist_ok=True)
    if FLOW_BYTES > MAX_FLOW_BYTES:
        raise ValueError(
            f"FLOW_BYTES={FLOW_BYTES} exceeds uint32 limit {MAX_FLOW_BYTES}"
        )
    (CFG_DIR / "topology.txt").write_text(TOPOLOGY_SOURCE.read_text())
    flows = [
        f"{src} {dst} 3 100 {FLOW_BYTES} {FLOW_START_S:.8f} 0"
        for src, dst in FOREGROUND_FLOWS
    ]
    (CFG_DIR / "flow.txt").write_text(
        str(len(flows)) + "\n" + "\n".join(flows) + "\n"
    )
    (CFG_DIR / "trace.txt").write_text("0\n")


def common_replacements(delta_us, algorithm, result_tag=""):
    tag_suffix = f"_{result_tag}" if result_tag else ""
    stem = f"delay{delta_us}us_{algorithm}{tag_suffix}"
    sender_nodes = sorted({src for src, _dst in FOREGROUND_FLOWS})
    receiver_nodes = sorted({dst for _src, dst in FOREGROUND_FLOWS})
    if NIC_LEVEL_METRICS:
        # Exact NIC totals are printed independently at receiver nodes.  Only
        # Falcon senders need per-QP OOO printing enabled, because that switch
        # also gates the measured per-physical-path rate trace used by theory.
        print_ooo = algorithm == "falcon"
        print_ooo_nodes = sender_nodes if print_ooo else receiver_nodes
        trace_all_rates = (
            TRACE_ALL_FOREGROUND_PATH_RATES and algorithm == "falcon"
        )
    else:
        print_ooo = True
        print_ooo_nodes = sorted(set(sender_nodes + receiver_nodes))
        trace_all_rates = False
    return {
        "TOPOLOGY_FILE": sim_relative(CFG_DIR / "topology.txt"),
        "FLOW_FILE": sim_relative(CFG_DIR / "flow.txt"),
        "TRACE_FILE": sim_relative(CFG_DIR / "trace.txt"),
        "LINK_EVENT_FILE": sim_relative(
            CFG_DIR / f"link_event_delay{delta_us}us.txt"
        ),
        "TRACE_OUTPUT_FILE": sim_relative(RESULT_DIR / f"mix_{stem}.tr"),
        "FCT_OUTPUT_FILE": sim_relative(RESULT_DIR / f"fct_{stem}.txt"),
        "PFC_OUTPUT_FILE": sim_relative(RESULT_DIR / f"pfc_{stem}.txt"),
        "QLEN_MON_FILE": sim_relative(RESULT_DIR / f"qlen_{stem}.txt"),
        "SIMULATOR_STOP_TIME": f"{STOP_TIME_S:.8f}",
        "PRINT_FPCC": "0",
        "PRINT_RATE": "0",
        "PRINT_TPUT": "0",
        # Node 11 emits the receiver samples used to measure flow 7->11.
        # Sender and receiver nodes remain enabled so the raw logs retain all
        # foreground flows and per-path sender rates.
        "PRINT_OOO": "1" if print_ooo else "0",
        "PRINT_OOO_NODES": " ".join(str(node) for node in print_ooo_nodes),
        "PRINT_OOO_ARRIVAL": "0",
        "MP_PATH_RATE_TRACE_SRC": str(
            PATH_RATE_TRACE_WILDCARD if trace_all_rates else TARGET_FLOW_SRC
        ),
        "MP_PATH_RATE_TRACE_DST": str(
            PATH_RATE_TRACE_WILDCARD if trace_all_rates else TARGET_FLOW_DST
        ),
        "PRINT_UTIL": "0",
        # Periodic queue samples are retained so convergence of the links
        # affected by the delay change can be checked from the same run.
        "PRINT_QUEUE_PERIOD": "1",
        "PRINT_QUEUE_PERIOD_NODES": " ".join(
            str(node) for node in QUEUE_TRACE_NODES
        ),
        "PRINT_QUEUE_ARRIVAL": "0",
        "PRINT_QUEUE_PERIOD_US": "50",
        "PRINT_PATH_MAP": "1",
        "PRINT_TOTAL_OOO_NUMBER": "1" if NIC_LEVEL_METRICS else "0",
        "PRINT_TOTAL_OOO_NUMBER_NODES": " ".join(
            str(node) for node in RECEIVER_NODES
        ),
        "PRINT_TOTAL_OOO_NUMBER_INTERVAL_US": "10",
        "PRINT_TOTAL_OOO_NUMBER_THRESHOLD": "0",
        "QLEN_MON_ENABLE": "0",
        "OOO_STAT_ENABLE": "0",
        "PATH_PROBE_USE_FORWARD_OWD": "1",
        "OOO_SEND_CANDIDATE_BACKFILL": "1",
        "ROUTING_MODE": "3",
        "OOO_RECV_WIN": "1280",
        "OOO_RETX_MODE": "1",
        "MULTIPATH_ENABLED": "1",
        "MULTIPATH_NUM_PATHS": str(NUM_LOGICAL_PATHS),
    }


def algorithm_replacements(algorithm):
    if algorithm == "mprdma":
        return {
            "CC_MODE": "51",
            "HAS_WIN": "0",
            "OOO_SEND_MODE": "0",
            "PATH_PROBE_BASED_OOO_SEND": "0",
            "MULTIPATH_PATH_SELECTION": "51",
            "MP_SHARED_WINDOW": "1",
            "MPRDMA_LATE_ACK_DELTA_PKTS": "32",
        }
    if algorithm == "falcon":
        return {
            "CC_MODE": "61",
            "HAS_WIN": "1",
            "MULTIPATH_PATH_SELECTION": "61",
            "MP_SHARED_WINDOW": "2",
            "FALCON_PLB_TARGET_DELAY_FACTOR": "1.0",
        }
    if algorithm == "ideal":
        return {
            "CC_MODE": "91",
            "HAS_WIN": "0",
            "IDEAL_CONTROLLER_WINDOW_FILE": sim_relative(
                IDEAL_CONTROLLER_FILE
            ),
            "OOO_SEND_MODE": "0",
            "PATH_PROBE_BASED_OOO_SEND": "0",
            "MULTIPATH_PATH_SELECTION": "6",
            "MP_SHARED_WINDOW": "0",
            "PRINT_RATE": "1",
            "PRINT_RATE_NODES": " ".join(
                str(src) for src, _dst in FOREGROUND_FLOWS
            ),
        }
    if algorithm == "fpcc_deficit_ssprobe_pru_ooo_send_rateopt":
        return {
            "CC_MODE": "21",
            "HAS_WIN": "0",
            "FPCC_QUEUE_Len_Offset": "0.04",
            "FPCC_Mode": "2",
            "FPCC_Use_Fixed_Queue_Len": "0",
            "FPCCLFThreeMode": "1",
            "FPCC_FAST_INCREASE": "0",
            "FPCC_SLOW_START": "0",
            "FPCC_SSPROBE": "1",
            "FPCC_PROBE_RAMPUP": "1",
            "FPCC_PROBE_ACK_RATE_SPLIT": "1",
            "FPCC_PROBE_PERSISTENT": "1",
            "SSPROBE_BW_PROBE_RED": "1",
            "SSPROBE_BW_PROBE_QUEUE_PKTS": "10",
            "OOO_SEND_MODE": "1",
            "OOO_SEND_THRESHOLD": "0.000001",
            "OOO_SEND_MAX_SKIP_PKTS": str(OOO_SEND_MAX_SKIP_PKTS),
            "OOO_SEND_DQ_STABLE_ABS_TOL": "0.000001",
            "PATH_PROBE_BASED_OOO_SEND": "1",
            "MULTIPATH_PATH_SELECTION": "6",
        }
    raise ValueError(f"unsupported algorithm: {algorithm}")


def generate_experiments(
    deltas,
    algorithms=ALGORITHMS,
    algorithm_result_tags=None,
    preserve_untagged_configs=False,
):
    algorithm_result_tags = algorithm_result_tags or {}
    write_static_inputs()
    experiments = []
    for delta_us in deltas:
        absolute_delay_us = BASE_LINK_DELAY_US + delta_us
        event_path = CFG_DIR / f"link_event_delay{delta_us}us.txt"
        event_path.write_text(
            f"1\n{DELAY_CHANGE_S:.6f} 1 3 delay "
            f"{absolute_delay_us}us\n"
        )
        for algorithm in algorithms:
            result_tag = algorithm_result_tags.get(algorithm, "")
            tag_suffix = f"_{result_tag}" if result_tag else ""
            config_path = CFG_DIR / (
                f"config_delay{delta_us}us_{algorithm}{tag_suffix}.txt"
            )
            log_path = RESULT_DIR / (
                f"log_delay{delta_us}us_{algorithm}{tag_suffix}.txt"
            )
            if (
                preserve_untagged_configs
                and not result_tag
                and config_path.exists()
            ):
                experiments.append(
                    (delta_us, algorithm, config_path, log_path)
                )
                continue
            lines = BASE_CONFIGS[algorithm].read_text().splitlines(keepends=True)
            replacements = common_replacements(
                delta_us, algorithm, result_tag
            )
            replacements.update(algorithm_replacements(algorithm))
            for key, value in replacements.items():
                lines = upsert_config(lines, key, value)
            config_path.write_text("".join(lines))
            experiments.append((delta_us, algorithm, config_path, log_path))
    return experiments


def run_one(experiment):
    delta_us, algorithm, config_path, log_path = experiment
    run_env = os.environ.copy()
    library_path = str(SIM / "build")
    if run_env.get("LD_LIBRARY_PATH"):
        library_path += os.pathsep + run_env["LD_LIBRARY_PATH"]
    run_env["LD_LIBRARY_PATH"] = library_path
    with log_path.open("w") as log:
        subprocess.run(
            [str(SIM_BINARY), sim_relative(config_path)],
            cwd=SIM,
            env=run_env,
            stdout=log,
            stderr=subprocess.STDOUT,
            check=True,
        )
    return delta_us, algorithm


def run_experiments(experiments, jobs):
    with ThreadPoolExecutor(max_workers=jobs) as executor:
        futures = {
            executor.submit(run_one, experiment): experiment
            for experiment in experiments
        }
        for future in as_completed(futures):
            delta_us, algorithm = future.result()
            print(f"finished: delay={delta_us}us algorithm={algorithm}")


def parse_falcon_path_map(log_path):
    path_re = re.compile(
        r"\[PATH_MAP\]\s+\d+\s+Node0\s+"
        r"flow=(\d+)->(\d+)\s+path=(\d+)\s+"
        r"outPort=\d+\s+nextHop=(\d+)"
    )
    mapping = {}
    with log_path.open() as log:
        for line in log:
            match = path_re.search(line)
            if not match:
                continue
            key = (
                int(match.group(1)),
                int(match.group(2)),
                int(match.group(3)),
            )
            next_hop = int(match.group(4))
            if key in mapping and mapping[key] != next_hop:
                raise RuntimeError(
                    f"conflicting Falcon path mapping for {key}: "
                    f"{mapping[key]} vs {next_hop}"
                )
            mapping[key] = next_hop

    expected = {
        (src, dst, path_id)
        for src, dst in FOREGROUND_FLOWS
        for path_id in range(NUM_LOGICAL_PATHS)
    }
    missing = sorted(expected - set(mapping))
    extra = sorted(set(mapping) - expected)
    if missing or extra:
        raise RuntimeError(
            f"incomplete Falcon path map in {log_path}: "
            f"missing={missing}, extra={extra}"
        )
    return mapping


def write_ideal_controller(path_mapping):
    rows = []
    for src, dst in FOREGROUND_FLOWS:
        for path_id in range(NUM_LOGICAL_PATHS):
            rows.append(
                {
                    "src": src,
                    "dst": dst,
                    "path_id": path_id,
                    "next_hop": path_mapping[(src, dst, path_id)],
                }
            )

    next_hops = sorted({row["next_hop"] for row in rows})
    rows_by_next_hop = {
        next_hop: [
            row for row in rows if row["next_hop"] == next_hop
        ]
        for next_hop in next_hops
    }
    bdp_bytes = int(
        round(LINK_RATE_BPS * INITIAL_BASE_RTT_NS * 1e-9 / 8.0)
    )
    target_bytes = bdp_bytes + IDEAL_QUEUE_BYTES
    target_packets = int(round(target_bytes / MTU_BYTES))

    for path_index, next_hop in enumerate(next_hops, start=1):
        path_rows = rows_by_next_hop[next_hop]
        count = len(path_rows)
        base_packets, extra_packets = divmod(target_packets, count)
        rate_bps = int(LINK_RATE_BPS * IDEAL_PACING_HEADROOM) // count
        for row_index, row in enumerate(path_rows):
            row["path_index"] = path_index
            row["subflows_on_path"] = count
            row["bdp_bytes"] = bdp_bytes
            row["target_path_inflight_bytes"] = target_bytes
            row["window_bytes"] = (
                base_packets + (1 if row_index < extra_packets else 0)
            ) * MTU_BYTES
            row["rate_bps"] = rate_bps

    total_rate_by_flow = {}
    for row in rows:
        flow = (row["src"], row["dst"])
        total_rate_by_flow[flow] = (
            total_rate_by_flow.get(flow, 0) + row["rate_bps"]
        )

    lines = [
        f"# Ideal controller for {EXP.name}",
        "# Mapping is observed from the delay0 Falcon [PATH_MAP] trace.",
        "# Windows always use the initial equal-delay RTT; they do not grow "
        "after the runtime delay event.",
        "# Format consumed by ns-3: src dst path_id ... window_bytes rate_bps",
        (
            f"# link_rate_bps={LINK_RATE_BPS} "
            f"initial_base_rtt_ns={INITIAL_BASE_RTT_NS} "
            f"bdp_bytes={bdp_bytes} queue_bytes={IDEAL_QUEUE_BYTES} "
            f"pacing_headroom={IDEAL_PACING_HEADROOM} "
            f"target_path_inflight_bytes={target_bytes} "
            f"target_path_packets={target_packets}"
        ),
        "# physical_path_subflows "
        + " ".join(
            f"nextHop{next_hop}={len(rows_by_next_hop[next_hop])}"
            for next_hop in next_hops
        ),
        (
            "# columns: src dst path_id next_hop path_index "
            "subflows_on_path bdp_bytes target_path_inflight_bytes "
            "window_bytes rate_bps total_flow_rate_bps"
        ),
    ]
    for row in rows:
        flow = (row["src"], row["dst"])
        lines.append(
            f"{row['src']} {row['dst']} {row['path_id']} "
            f"{row['next_hop']} {row['path_index']} "
            f"{row['subflows_on_path']} {row['bdp_bytes']} "
            f"{row['target_path_inflight_bytes']} {row['window_bytes']} "
            f"{row['rate_bps']} {total_rate_by_flow[flow]}"
        )
    IDEAL_CONTROLLER_FILE.write_text("\n".join(lines) + "\n")
    print(
        "ideal controller:",
        " ".join(
            f"nextHop{next_hop}={len(rows_by_next_hop[next_hop])}"
            for next_hop in next_hops
        ),
        f"BDP={bdp_bytes}B target={target_bytes}B",
    )


def prepare_ideal_controller(experiments):
    falcon_zero_logs = [
        log_path
        for delta_us, algorithm, _config_path, log_path in experiments
        if delta_us == 0 and algorithm == "falcon"
    ]
    if len(falcon_zero_logs) != 1:
        raise RuntimeError("expected exactly one delay0 Falcon experiment")
    mapping = parse_falcon_path_map(falcon_zero_logs[0])
    write_ideal_controller(mapping)


def parse_log(log_path):
    ooo_re = re.compile(
        r"\[RECV_OOO\]\s+(?P<timestamp>\d+)\s+Node(?P<receiver>\d+)\s+"
        r"OOO: QP \(sip, sport, qpgroup, dip, dport\): "
        r"\((?P<sip>[^,]+),\s*(?P<sport>\d+),\s*(?P<pg>\d+),\s*"
        r"(?P<dip>[^,]+),\s*(?P<dport>\d+)\)\s+"
        r"max_ooo_degree=(?P<degree>\d+)pkts"
        r"(?:\s+max_recv_buffer=(?P<buffer>\d+)pkts)?"
        r"(?:\s+avg_ooo_degree=(?P<average>[\d.eE+\-]+)pkts)?"
        r"(?:\s+ooo_degree_samples=(?P<samples>\d+))?"
    )
    path_map_re = re.compile(
        r"\[PATH_MAP\]\s+\d+\s+Node0\s+"
        r"flow=(\d+)->(\d+)\s+path=(\d+)\s+"
        r"outPort=\d+\s+nextHop=(\d+)"
    )
    path_rate_header_re = re.compile(
        r"\[MP_PATH_RATE\]\s+(\d+)\s+Node\d+\s+QP "
        r"\(sip, sport, qpgroup, dip, dport\): "
        r"\(0\.(\d+),\s*\d+,\s*\d+,\s*0\.(\d+),\s*\d+\)"
    )
    total_ooo_re = re.compile(
        r"\[PRINT_TOTAL_OOO_NUMBER\]\s+(\d+)\s+Node(\d+)\s+"
        r"total_ooo_degree\s+(\d+)\s+total_buffer_pkts\s+(\d+)"
    )
    path_rate_re = re.compile(r"p(\d+)=([\d.eE+\-]+)Gbps")
    max_ooo = 0
    interval_max_ooo = []
    max_recv_buffer = 0
    interval_max_recv_buffer = []
    ooo_degree_sum = 0.0
    ooo_degree_samples = 0
    rate_samples = []
    path_mapping = {}
    path_rate_samples = {}
    last_target_sample_ns = None
    event_seen = False
    with log_path.open() as log:
        for line in log:
            path_map_match = path_map_re.search(line)
            if path_map_match:
                flow_path = (
                    int(path_map_match.group(1)),
                    int(path_map_match.group(2)),
                    int(path_map_match.group(3)),
                )
                path_mapping[flow_path] = int(path_map_match.group(4))

            path_rate_header = path_rate_header_re.search(line)
            if path_rate_header:
                timestamp_ns = int(path_rate_header.group(1))
                if MEASURE_START_NS <= timestamp_ns <= MEASURE_END_NS:
                    flow = (
                        int(path_rate_header.group(2)),
                        int(path_rate_header.group(3)),
                    )
                    path_rate_samples.setdefault(flow, []).append(
                        {
                            int(path_id): float(rate)
                            for path_id, rate in path_rate_re.findall(line)
                        }
                    )

            if (
                "[LINK_EVENT]" in line
                and "action=delay" in line
                and "src=1 dst=3" in line
            ):
                event_seen = True

            if NIC_LEVEL_METRICS:
                total_match = total_ooo_re.search(line)
                if total_match:
                    timestamp_ns = int(total_match.group(1))
                    receiver = int(total_match.group(2))
                    if (
                        receiver in RECEIVER_NODES
                        and MEASURE_START_NS <= timestamp_ns <= MEASURE_END_NS
                    ):
                        degree = int(total_match.group(3))
                        recv_buffer = int(total_match.group(4))
                        max_ooo = max(max_ooo, degree)
                        max_recv_buffer = max(max_recv_buffer, recv_buffer)
                        interval_max_ooo.append(degree)
                        interval_max_recv_buffer.append(recv_buffer)
                        ooo_degree_sum += degree
                        ooo_degree_samples += 1
                continue

            ooo_match = ooo_re.search(line)
            if ooo_match:
                timestamp_ns = int(ooo_match.group("timestamp"))
                receiver = int(ooo_match.group("receiver"))
                if receiver != TARGET_RECEIVER_NODE:
                    continue

                samples = int(ooo_match.group("samples") or 0)
                if (
                    MEASURE_START_NS <= timestamp_ns <= MEASURE_END_NS
                ):
                    degree = int(ooo_match.group("degree"))
                    max_ooo = max(max_ooo, degree)
                    interval_max_ooo.append(degree)
                    recv_buffer = int(ooo_match.group("buffer") or 0)
                    max_recv_buffer = max(max_recv_buffer, recv_buffer)
                    interval_max_recv_buffer.append(recv_buffer)
                    if ooo_match.group("average") and samples:
                        ooo_degree_sum += (
                            float(ooo_match.group("average")) * samples
                        )
                        ooo_degree_samples += samples

                    # RECV_OOO reports how many packets arrived since its
                    # preceding periodic sample.  This gives the receive rate
                    # of the same 7->11 flow whose OOO degree is plotted.
                    if last_target_sample_ns is not None and samples:
                        interval_ns = timestamp_ns - last_target_sample_ns
                        if interval_ns > 0:
                            rate_samples.append(
                                samples * MTU_BYTES * 8.0 / interval_ns
                            )
                last_target_sample_ns = timestamp_ns
                continue

    flow_rate_stats = {}
    for flow, samples_by_path in path_rate_samples.items():
        fast_path_ids = {
            path_id
            for src, dst, path_id in path_mapping
            if (src, dst) == flow
            and path_mapping[(src, dst, path_id)] in FAST_PATH_NEXT_HOPS
        }
        total_rates = [sum(sample.values()) for sample in samples_by_path]
        fast_rates = [
            sum(sample.get(path_id, 0.0) for path_id in fast_path_ids)
            for sample in samples_by_path
        ]
        flow_rate_stats[flow] = {
            "total_avg": (
                sum(total_rates) / len(total_rates) if total_rates else 0.0
            ),
            "total_p95": percentile(total_rates, 95),
            "fast_avg": (
                sum(fast_rates) / len(fast_rates) if fast_rates else 0.0
            ),
            "fast_p95": percentile(fast_rates, 95),
            "samples": len(samples_by_path),
        }

    if NIC_LEVEL_METRICS:
        nic_rate_stats = []
        for receiver in RECEIVER_NODES:
            receiver_flows = [
                flow for flow in FOREGROUND_FLOWS if flow[1] == receiver
            ]
            nic_rate_stats.append(
                {
                    key: sum(
                        flow_rate_stats.get(flow, {}).get(key, 0.0)
                        for flow in receiver_flows
                    )
                    for key in ("total_avg", "total_p95", "fast_avg", "fast_p95")
                }
            )
        flow_rate_avg = max(
            (item["total_avg"] for item in nic_rate_stats), default=0.0
        )
        flow_rate_p95 = max(
            (item["total_p95"] for item in nic_rate_stats), default=0.0
        )
        fast_path_rate_avg = max(
            (item["fast_avg"] for item in nic_rate_stats), default=0.0
        )
        fast_path_rate_p95 = max(
            (item["fast_p95"] for item in nic_rate_stats), default=0.0
        )
        rate_sample_count = sum(
            item["samples"] for item in flow_rate_stats.values()
        )
    else:
        target_stats = flow_rate_stats.get(
            (TARGET_FLOW_SRC, TARGET_FLOW_DST), {}
        )
        flow_rate_avg = (
            sum(rate_samples) / len(rate_samples) if rate_samples else 0.0
        )
        flow_rate_p95 = percentile(rate_samples, 95)
        fast_path_rate_avg = target_stats.get("fast_avg", 0.0)
        fast_path_rate_p95 = target_stats.get("fast_p95", 0.0)
        rate_sample_count = len(rate_samples)

    if not event_seen:
        raise RuntimeError(f"dynamic delay event missing from {log_path}")
    return {
        "max_ooo_pkts": max_ooo,
        "p99_interval_max_ooo_pkts": percentile(interval_max_ooo, 99),
        "max_recv_buffer_pkts": max_recv_buffer,
        "p99_interval_max_recv_buffer_pkts": percentile(
            interval_max_recv_buffer, 99
        ),
        "avg_ooo_pkts": (
            ooo_degree_sum / ooo_degree_samples
            if ooo_degree_samples
            else 0.0
        ),
        "ooo_degree_samples": ooo_degree_samples,
        "flow_rate_avg_gbps": flow_rate_avg,
        "flow_rate_p95_gbps": flow_rate_p95,
        "rate_samples": rate_sample_count,
        "fast_path_rate_avg_gbps": fast_path_rate_avg,
        "fast_path_rate_p95_gbps": fast_path_rate_p95,
        "fast_path_rate_samples": rate_sample_count,
        "traced_flow_count": len(flow_rate_stats),
    }


def collect_results(
    experiments, summary_name="ooo_dynamic_delay_summary.csv"
):
    rows = []
    by_delay = {}
    for delta_us, algorithm, _config_path, log_path in experiments:
        if not log_path.exists():
            raise FileNotFoundError(
                f"missing {log_path}; use --run before drawing"
            )
        stats = parse_log(log_path)
        row = {
            "time_difference_us": delta_us,
            "algorithm": algorithm,
            "target_flow": (
                "max_receiver_nic(" + "/".join(
                    str(node) for node in RECEIVER_NODES
                ) + ")"
                if NIC_LEVEL_METRICS
                else f"{TARGET_FLOW_SRC}->{TARGET_FLOW_DST}"
            ),
            "flow_bytes": FLOW_BYTES,
            **stats,
        }
        rows.append(row)
        by_delay.setdefault(delta_us, {})[algorithm] = row

    for delta_us, algorithm_rows in by_delay.items():
        falcon_rate = algorithm_rows["falcon"]["flow_rate_p95_gbps"]
        if (
            NIC_LEVEL_METRICS
            and algorithm_rows["falcon"]["traced_flow_count"]
            != len(FOREGROUND_FLOWS)
        ):
            raise RuntimeError(
                f"Falcon traced "
                f"{algorithm_rows['falcon']['traced_flow_count']} flows, "
                f"expected {len(FOREGROUND_FLOWS)} for "
                f"delay={delta_us}us"
            )
        if falcon_rate <= 0:
            raise RuntimeError(
                f"no Falcon {'receiver-NIC' if NIC_LEVEL_METRICS else 'flow'} "
                f"receive-rate samples for delay={delta_us}us"
            )
        theory = delta_us * falcon_rate / (8.0 * MTU_BYTES / 1000.0)
        # The extent formula uses the steady per-path transport rate
        # sum_j(W_j / RTT_j), so use the measured average fast-path rate.
        # OOD span keeps the existing Falcon P95 aggregate-rate convention.
        falcon_fast_rate = algorithm_rows["falcon"][
            "fast_path_rate_avg_gbps"
        ]
        falcon_fast_rate_p95 = algorithm_rows["falcon"][
            "fast_path_rate_p95_gbps"
        ]
        if falcon_fast_rate <= 0:
            raise RuntimeError(
                f"no Falcon fast-path rate samples for "
                f"{'receiver NICs' if NIC_LEVEL_METRICS else 'target flow'}, "
                f"delay={delta_us}us; rerun Falcon with the generated config"
            )
        buffer_theory = (
            delta_us
            * falcon_fast_rate
            / (8.0 * MTU_BYTES / 1000.0)
        )
        for row in algorithm_rows.values():
            row["falcon_flow_rate_p95_gbps"] = falcon_rate
            row["falcon_fast_path_rate_avg_gbps"] = falcon_fast_rate
            row["falcon_fast_path_rate_p95_gbps"] = falcon_fast_rate_p95
            row["theory_ooo_max_pkts"] = theory
            row["theory_reorder_buffer_pkts"] = buffer_theory

    rows.sort(key=lambda row: (row["time_difference_us"], row["algorithm"]))
    summary_path = RESULT_DIR / summary_name
    with summary_path.open("w", newline="") as output:
        writer = csv.DictWriter(output, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)
    return rows, summary_path


def style_paper_axis(axis):
    axis.yaxis.grid(True, color="#d9d9d9", linestyle=":", linewidth=0.65)
    axis.xaxis.grid(False)
    axis.tick_params(
        direction="in",
        top=True,
        right=True,
        length=2.5,
        width=0.8,
    )
    for spine in axis.spines.values():
        spine.set_visible(True)
        spine.set_linewidth(0.8)


def finish_paper_axis(
    axis, rows, value_key, theory_key, algorithms=ALGORITHMS
):
    xvalues = sorted({row["time_difference_us"] for row in rows})
    axis.set_xlim(min(xvalues) - 1, max(xvalues) + 1)
    axis.set_xticks(xvalues)
    peak = max(
        max(row[value_key] for row in rows),
        max(row[theory_key] for row in rows),
    )
    interval = Y_TICK_INTERVAL_PKTS
    upper = max(interval, int(math.ceil(peak * 1.05 / interval) * interval))
    axis.set_ylim(0, upper)
    axis.set_yticks(range(0, upper + 1, interval))
    style_paper_axis(axis)

    handles, labels = axis.get_legend_handles_labels()
    by_label = dict(zip(labels, handles))
    legend_order = [LABELS[algorithm] for algorithm in algorithms]
    legend_order.insert(legend_order.index("Marshal"), "Theory")
    axis.legend(
        [by_label[label] for label in legend_order],
        legend_order,
        frameon=False,
        loc="upper left",
        handlelength=1.8,
        handletextpad=0.45,
        borderaxespad=0.35,
        labelspacing=0.30,
    )


def plot_results(rows, algorithms=ALGORITHMS, output_suffix=""):
    fig, axis = plt.subplots(figsize=(3.45, 2.35))
    for algorithm in algorithms:
        selected = [
            row for row in rows if row["algorithm"] == algorithm
        ]
        style = PAPER_STYLES[algorithm]
        axis.plot(
            [row["time_difference_us"] for row in selected],
            [row["max_ooo_pkts"] for row in selected],
            color=style["color"],
            marker=style["marker"],
            linestyle=style["linestyle"],
            markerfacecolor=style["markerfacecolor"],
            markeredgecolor=style["color"],
            markeredgewidth=0.9,
            label=LABELS[algorithm],
            zorder=3,
        )

    falcon_rows = [row for row in rows if row["algorithm"] == "falcon"]
    theory_style = PAPER_STYLES["theory"]
    axis.plot(
        [row["time_difference_us"] for row in falcon_rows],
        [row["theory_ooo_max_pkts"] for row in falcon_rows],
        color=theory_style["color"],
        marker=theory_style["marker"],
        linestyle=theory_style["linestyle"],
        markerfacecolor=theory_style["markerfacecolor"],
        markeredgecolor=theory_style["color"],
        markeredgewidth=0.9,
        linewidth=theory_style["linewidth"],
        label="Theory",
        zorder=1,
    )
    axis.set_xlabel(r"Persistent Path delay difference ($\mu$s)")
    axis.set_ylabel("Out-of-order degree (packets)")
    finish_paper_axis(
        axis,
        rows,
        "max_ooo_pkts",
        "theory_ooo_max_pkts",
        algorithms,
    )
    fig.subplots_adjust(left=0.18, right=0.98, bottom=0.20, top=0.97)
    pdf_path = (
        RESULT_DIR / f"ooo_max_vs_dynamic_delay{output_suffix}.pdf"
    )
    png_path = (
        RESULT_DIR / f"ooo_max_vs_dynamic_delay{output_suffix}.png"
    )
    fig.savefig(pdf_path)
    fig.savefig(png_path)
    plt.close(fig)
    return pdf_path, png_path


def plot_reorder_buffer_results(
    rows, algorithms=ALGORITHMS, output_suffix=""
):
    fig, axis = plt.subplots(figsize=(3.45, 2.35))
    for algorithm in algorithms:
        selected = [
            row for row in rows if row["algorithm"] == algorithm
        ]
        style = PAPER_STYLES[algorithm]
        axis.plot(
            [row["time_difference_us"] for row in selected],
            [row["max_recv_buffer_pkts"] for row in selected],
            color=style["color"],
            marker=style["marker"],
            linestyle=style["linestyle"],
            markerfacecolor=style["markerfacecolor"],
            markeredgecolor=style["color"],
            markeredgewidth=0.9,
            label=LABELS[algorithm],
            zorder=3,
        )

    falcon_rows = [row for row in rows if row["algorithm"] == "falcon"]
    theory_style = PAPER_STYLES["theory"]
    axis.plot(
        [row["time_difference_us"] for row in falcon_rows],
        [row["theory_reorder_buffer_pkts"] for row in falcon_rows],
        color=theory_style["color"],
        marker=theory_style["marker"],
        linestyle=theory_style["linestyle"],
        markerfacecolor=theory_style["markerfacecolor"],
        markeredgecolor=theory_style["color"],
        markeredgewidth=0.9,
        linewidth=theory_style["linewidth"],
        label="Theory",
        zorder=1,
    )
    axis.set_xlabel(r"Persistent Path delay difference ($\mu$s)")
    axis.set_ylabel("Reorder buffer occupancy (packets)")
    finish_paper_axis(
        axis,
        rows,
        "max_recv_buffer_pkts",
        "theory_reorder_buffer_pkts",
        algorithms,
    )
    fig.subplots_adjust(left=0.18, right=0.98, bottom=0.20, top=0.97)
    pdf_path = (
        RESULT_DIR
        / f"reorder_buffer_usage_vs_dynamic_delay{output_suffix}.pdf"
    )
    png_path = (
        RESULT_DIR
        / f"reorder_buffer_usage_vs_dynamic_delay{output_suffix}.png"
    )
    fig.savefig(pdf_path)
    fig.savefig(png_path)
    plt.close(fig)
    return pdf_path, png_path


def parse_deltas(raw):
    deltas = sorted(
        {int(value.strip()) for value in raw.split(",") if value.strip()}
    )
    if not deltas or any(delta < 0 for delta in deltas):
        raise ValueError("delay deltas must be non-negative")
    return deltas


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--deltas", default="0,5,10,15,20,25")
    parser.add_argument("--run", action="store_true")
    parser.add_argument(
        "--include-mprdma",
        action="store_true",
        help=(
            "include MP-RDMA and write separate *_with_mprdma "
            "summary/figure files"
        ),
    )
    parser.add_argument(
        "--run-mprdma-only",
        action="store_true",
        help=(
            "run only MP-RDMA, reuse existing Falcon/Ideal/Marshal logs, "
            "and imply --include-mprdma"
        ),
    )
    parser.add_argument(
        "--run-marshal-only",
        action="store_true",
        help=(
            "run only Marshal, reuse existing Falcon/Ideal logs, "
            "and redraw the selected comparison"
        ),
    )
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument(
        "--marshal-result-tag",
        default="",
        help=(
            "append a tag to generated Marshal configs/logs and their "
            "internal output files; other algorithms keep their existing "
            "untagged files"
        ),
    )
    parser.add_argument(
        "--output-tag",
        default="",
        help="append a tag to summary and figure filenames",
    )
    args = parser.parse_args()
    if args.jobs < 1:
        raise ValueError("--jobs must be at least 1")
    run_modes = sum(
        (args.run, args.run_mprdma_only, args.run_marshal_only)
    )
    if run_modes > 1:
        parser.error(
            "--run, --run-mprdma-only, and --run-marshal-only "
            "are mutually exclusive"
        )

    include_mprdma = args.include_mprdma or args.run_mprdma_only
    safe_tag_re = re.compile(r"^[A-Za-z0-9_-]*$")
    if not safe_tag_re.fullmatch(args.marshal_result_tag):
        parser.error("--marshal-result-tag contains unsupported characters")
    if not safe_tag_re.fullmatch(args.output_tag):
        parser.error("--output-tag contains unsupported characters")
    algorithms = (
        ALGORITHMS_WITH_MPRDMA if include_mprdma else ALGORITHMS
    )
    experiments = generate_experiments(
        parse_deltas(args.deltas),
        algorithms,
        {
            "fpcc_deficit_ssprobe_pru_ooo_send_rateopt":
                args.marshal_result_tag
        },
        preserve_untagged_configs=bool(args.marshal_result_tag),
    )
    if args.run:
        falcon_experiments = [
            experiment
            for experiment in experiments
            if experiment[1] == "falcon"
        ]
        run_experiments(falcon_experiments, args.jobs)
        prepare_ideal_controller(experiments)
        run_experiments(
            [
                experiment
                for experiment in experiments
                if experiment[1] != "falcon"
            ],
            args.jobs,
        )
    elif args.run_mprdma_only:
        run_experiments(
            [
                experiment
                for experiment in experiments
                if experiment[1] == "mprdma"
            ],
            args.jobs,
        )
        prepare_ideal_controller(experiments)
    elif args.run_marshal_only:
        run_experiments(
            [
                experiment
                for experiment in experiments
                if experiment[1]
                == "fpcc_deficit_ssprobe_pru_ooo_send_rateopt"
            ],
            args.jobs,
        )
        prepare_ideal_controller(experiments)
    else:
        prepare_ideal_controller(experiments)
    output_suffix = "_with_mprdma" if include_mprdma else ""
    if args.output_tag:
        output_suffix += f"_{args.output_tag}"
    summary_name = (
        f"ooo_dynamic_delay_summary{output_suffix}.csv"
    )
    rows, summary_path = collect_results(experiments, summary_name)
    pdf_path, png_path = plot_results(
        rows, algorithms, output_suffix
    )
    buffer_pdf_path, buffer_png_path = plot_reorder_buffer_results(
        rows, algorithms, output_suffix
    )
    print(f"summary: {summary_path}")
    print(f"figure: {pdf_path}")
    print(f"figure: {png_path}")
    print(f"figure: {buffer_pdf_path}")
    print(f"figure: {buffer_png_path}")


if __name__ == "__main__":
    main()
