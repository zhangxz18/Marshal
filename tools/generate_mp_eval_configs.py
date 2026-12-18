#!/usr/bin/env python3
"""Generate multipath evaluation configs from a fat-tree topology.

The script creates synthetic permutation/tornado traffic and stochastic
WebSearch/CacheFollower traffic, then emits ns-3 config files for a small
set of multipath baselines.
"""

from __future__ import annotations

import argparse
import math
import random
from pathlib import Path


BASE_TIME_NS = 2_000_000_000
DEFAULT_START_S = 2.020
PAYLOAD_BYTES = 1000

ALGORITHMS = {
    "fpcc": {
        "cc": 21,
        "routing": 3,
        "multipath_enabled": 1,
        "paths": 8,
        "lb": 3,
        "shared": None,
        "has_win": 0,
    },
    # Ours: FPCC + deficit load balance (MULTIPATH_PATH_SELECTION 6).
    "fpcc_deficit": {
        "cc": 21,
        "routing": 3,
        "multipath_enabled": 1,
        "paths": 8,
        "lb": 6,
        "shared": None,
        "has_win": 0,
    },
    # FPCC + deficit load balance, but bootstrap each path with a q0-sized
    # window/rate instead of line-rate startup.  The normal FPCC timer update
    # logic takes over after the first RTT.
    "fpcc_slow_start": {
        "cc": 21,
        "routing": 3,
        "multipath_enabled": 1,
        "paths": 8,
        "lb": 6,
        "shared": None,
        "has_win": 0,
        "fpcc_slow_start": 1,
    },
    # FPCC + deficit with q0 startup data plus low-priority synthetic BW probes.
    "fpcc_ssprobe": {
        "cc": 21,
        "routing": 3,
        "multipath_enabled": 1,
        "paths": 8,
        "lb": 6,
        "shared": None,
        "has_win": 0,
        "fpcc_ssprobe": 1,
        "ssprobe_bw_probe_red": 1,
        "ssprobe_bw_probe_queue_pkts": 10,
    },
    # FPCC + deficit + ssprobe startup + probe-based OOO send.
    "fpcc_ssprobe_ooo": {
        "cc": 21,
        "routing": 3,
        "multipath_enabled": 1,
        "paths": 8,
        "lb": 6,
        "shared": None,
        "has_win": 0,
        "fpcc_ssprobe": 1,
        "ssprobe_bw_probe_red": 1,
        "ssprobe_bw_probe_queue_pkts": 10,
        "ooo_recv_win": 1280,
        "ooo_send_mode": 1,
        "ooo_send_threshold": 0.000001,
        "path_probe_based_ooo_send": 1,
    },
    # FPCC + deficit + probe-based OOO send, with the same slow-start bootstrap
    # as fpcc_slow_start.
    "fpcc_slow_start_deficit_ooo_send_probe": {
        "cc": 21,
        "routing": 3,
        "multipath_enabled": 1,
        "paths": 8,
        "lb": 6,
        "shared": None,
        "has_win": 0,
        "fpcc_slow_start": 1,
        "ooo_recv_win": 1280,
        "ooo_send_mode": 1,
        "ooo_send_threshold": 0.000001,
        "path_probe_based_ooo_send": 1,
    },
    # Ours: FPCC + probe-based out-of-order send (no deficit lb).
    "fpcc_ooo_probe": {
        "cc": 21,
        "routing": 3,
        "multipath_enabled": 1,
        "paths": 8,
        "lb": 3,
        "shared": None,
        "has_win": 0,
        "ooo_recv_win": 1280,
        "ooo_send_mode": 1,
        "ooo_send_threshold": 0.000001,
        "path_probe_based_ooo_send": 1,
    },
    # Ours (full): FPCC + deficit lb + probe-based out-of-order send.
    "fpcc_deficit_ooo_probe": {
        "cc": 21,
        "routing": 3,
        "multipath_enabled": 1,
        "paths": 8,
        "lb": 6,
        "shared": None,
        "has_win": 0,
        "ooo_recv_win": 1280,
        "ooo_send_mode": 1,
        "ooo_send_threshold": 0.000001,
        "path_probe_based_ooo_send": 1,
    },
    "fpcc_deficit_ooo_probe_th2us": {
        "cc": 21,
        "routing": 3,
        "multipath_enabled": 1,
        "paths": 8,
        "lb": 6,
        "shared": None,
        "has_win": 0,
        "ooo_recv_win": 1280,
        "ooo_send_mode": 1,
        "ooo_send_threshold": 0.000002,
        "path_probe_based_ooo_send": 1,
    },
    "fpcc_deficit_ooo_probe_th5us": {
        "cc": 21,
        "routing": 3,
        "multipath_enabled": 1,
        "paths": 8,
        "lb": 6,
        "shared": None,
        "has_win": 0,
        "ooo_recv_win": 1280,
        "ooo_send_mode": 1,
        "ooo_send_threshold": 0.000005,
        "path_probe_based_ooo_send": 1,
    },
    "fpcc_deficit_ooo_probe_th10us": {
        "cc": 21,
        "routing": 3,
        "multipath_enabled": 1,
        "paths": 8,
        "lb": 6,
        "shared": None,
        "has_win": 0,
        "ooo_recv_win": 1280,
        "ooo_send_mode": 1,
        "ooo_send_threshold": 0.000010,
        "path_probe_based_ooo_send": 1,
    },
    "fpcc_deficit_ooo_probe_stable8": {
        "cc": 21,
        "routing": 3,
        "multipath_enabled": 1,
        "paths": 8,
        "lb": 6,
        "shared": None,
        "has_win": 0,
        "ooo_recv_win": 1280,
        "ooo_send_mode": 1,
        "ooo_send_threshold": 0.000001,
        "ooo_send_stable_rtt_count": 8,
        "path_probe_based_ooo_send": 1,
    },
    "fpcc_deficit_ooo_probe_stable16": {
        "cc": 21,
        "routing": 3,
        "multipath_enabled": 1,
        "paths": 8,
        "lb": 6,
        "shared": None,
        "has_win": 0,
        "ooo_recv_win": 1280,
        "ooo_send_mode": 1,
        "ooo_send_threshold": 0.000001,
        "ooo_send_stable_rtt_count": 16,
        "path_probe_based_ooo_send": 1,
    },
    "mprdma": {
        "cc": 51,
        "routing": 3,
        "multipath_enabled": 1,
        "paths": 256,
        "lb": 51,
        "shared": 1,
        "has_win": 0,
        "late_ack_delta": 32,
    },
    "falcon": {
        "cc": 61,
        "routing": 3,
        "multipath_enabled": 1,
        "paths": 8,
        "lb": 61,
        "shared": 2,
        "has_win": 1,
        "falcon_plb_target_delay_factor": 1.0,
    },
    "nscc": {
        "cc": 81,
        "routing": 3,
        "multipath_enabled": 1,
        "paths": 256,
        "lb": 52,
        "shared": 1,
        "has_win": 0,
        "late_ack_delta": 12800,
    },
    "strack": {
        "cc": 71,
        "routing": 3,
        "multipath_enabled": 1,
        "paths": 256,
        "lb": 71,
        "shared": 1,
        "has_win": 0,
    },
    # ECMP + FPCC: single-path baseline (per-flow ECMP routing) using our own
    # FPCC congestion control, to isolate "no multipath" from the CC.
    "ecmp": {
        "cc": 21,
        "routing": 0,
        "multipath_enabled": 1,
        "paths": 1,
        "lb": 2,
        "shared": None,
        "has_win": 0,
    },
    "adaptive": {
        "cc": 51,
        "routing": 4,
        "multipath_enabled": 1,
        "paths": 1,
        "lb": 2,
        "shared": 1,
        "has_win": 0,
        "late_ack_delta": 12800,
    },
    "reps": {
        "cc": 51,
        "routing": 3,
        "multipath_enabled": 1,
        "paths": 256,
        "lb": 52,
        "shared": 1,
        "has_win": 0,
        "late_ack_delta": 12800,
    },
}

ALGORITHMS["nsc"] = dict(ALGORITHMS["nscc"])
ALGORITHMS["fpcc_deficit_ooo_send"] = dict(ALGORITHMS["fpcc_deficit_ooo_probe"])
ALGORITHMS["fpcc_deficit_ssprobe"] = dict(ALGORITHMS["fpcc_ssprobe"])
ALGORITHMS["fpcc_deficit_ssprobe_ooo_send"] = dict(ALGORITHMS["fpcc_ssprobe_ooo"])
ALGORITHMS["fpcc_deficit_ssprobe_pru"] = dict(ALGORITHMS["fpcc_deficit_ssprobe"])
ALGORITHMS["fpcc_deficit_ssprobe_pru"]["fpcc_probe_rampup"] = 1
ALGORITHMS["fpcc_deficit_ssprobe_pru"]["fpcc_fast_increase"] = 0
ALGORITHMS["fpcc_deficit_ssprobe_pru_probe_ooo_send"] = dict(
    ALGORITHMS["fpcc_deficit_ssprobe_ooo_send"]
)
ALGORITHMS["fpcc_deficit_ssprobe_pru_probe_ooo_send"]["fpcc_probe_rampup"] = 1
ALGORITHMS["fpcc_deficit_ssprobe_pru_probe_ooo_send"]["fpcc_fast_increase"] = 0

for _base in (
    "fpcc_deficit_ssprobe_pru",
    "fpcc_deficit_ssprobe_pru_probe_ooo_send",
):
    _rateopt = dict(ALGORITHMS[_base])
    _rateopt["fpcc_probe_ack_rate_split"] = 1
    _rateopt["fpcc_probe_persistent"] = 1
    ALGORITHMS[f"{_base}_rateopt"] = _rateopt

# Short alias for the probe-based OOO-send PRU+rateopt variant.
ALGORITHMS["fpcc_deficit_ssprobe_pru_ooo_send_rateopt"] = dict(
    ALGORITHMS["fpcc_deficit_ssprobe_pru_probe_ooo_send_rateopt"]
)

# Probe/header ablation for ASTRA: keep the probe-based timestamp packets enabled
# but set the OOO-send threshold so high that SelectOooSendSeq() never skips in
# practice.  This isolates time-probe/header overhead from actual OOO send.
ALGORITHMS["fpcc_deficit_ssprobe_pru_timeprobe_rateopt"] = dict(
    ALGORITHMS["fpcc_deficit_ssprobe_pru_ooo_send_rateopt"]
)
ALGORITHMS["fpcc_deficit_ssprobe_pru_timeprobe_rateopt"]["ooo_send_threshold"] = 1.0

for _base in (
    "fpcc_deficit",
    "fpcc_deficit_ooo_send",
    "fpcc_deficit_ssprobe",
    "fpcc_deficit_ssprobe_ooo_send",
):
    _params = dict(ALGORITHMS[_base])
    _params["fpcc_fast_increase"] = 0
    ALGORITHMS[f"{_base}_nofi"] = _params


def parse_rate(rate: str) -> float:
    if rate.endswith("Gbps"):
        return float(rate[:-4]) * 1e9
    if rate.endswith("Mbps"):
        return float(rate[:-4]) * 1e6
    if rate.endswith("Kbps"):
        return float(rate[:-4]) * 1e3
    if rate.endswith("G"):
        return float(rate[:-1]) * 1e9
    return float(rate)


def format_rate(bits_per_second: float) -> str:
    gbps = bits_per_second / 1e9
    if abs(gbps - round(gbps)) < 1e-9:
        return f"{int(round(gbps))}Gbps"
    return f"{gbps:.3f}Gbps"


def read_topology(path: Path):
    lines = [line.strip() for line in path.read_text().splitlines() if line.strip()]
    total_nodes, _num_switches, _num_links = map(int, lines[0].split())
    switches = list(map(int, lines[1].split()))
    switch_set = set(switches)
    links = []
    for line in lines[2:]:
        src, dst, rate, delay, error = line.split()
        links.append([int(src), int(dst), rate, delay, error])
    hosts = [node for node in range(total_nodes) if node not in switch_set]
    return total_nodes, hosts, switches, links


def canonical_clos_topology(
    hosts: int,
    hosts_per_tor: int,
    tor_uplinks: int,
    host_rate: str,
    fabric_rate: str,
    link_delay: str,
) -> tuple[int, list[int], list[int], list[list], dict]:
    if hosts <= 0:
        raise ValueError("--hosts must be positive")
    if hosts % hosts_per_tor != 0:
        raise ValueError(
            f"canonical-clos requires hosts divisible by hosts_per_tor "
            f"({hosts} % {hosts_per_tor} != 0)"
        )

    tor_count = hosts // hosts_per_tor
    if tor_count % tor_uplinks != 0:
        raise ValueError(
            f"canonical-clos requires ToR count divisible by tor_uplinks "
            f"({tor_count} % {tor_uplinks} != 0)"
        )

    pods = tor_count // tor_uplinks
    agg_count = pods * tor_uplinks
    core_count = tor_uplinks * tor_uplinks

    tor_base = hosts
    agg_base = tor_base + tor_count
    core_base = agg_base + agg_count
    total_nodes = core_base + core_count

    tors = list(range(tor_base, agg_base))
    aggs = list(range(agg_base, core_base))
    cores = list(range(core_base, total_nodes))
    switches = tors + aggs + cores
    links: list[list] = []

    for host in range(hosts):
        tor = tors[host // hosts_per_tor]
        links.append([host, tor, host_rate, link_delay, "0.000000"])

    for pod in range(pods):
        pod_tors = tors[pod * tor_uplinks : (pod + 1) * tor_uplinks]
        pod_aggs = aggs[pod * tor_uplinks : (pod + 1) * tor_uplinks]

        for tor in pod_tors:
            for agg in pod_aggs:
                links.append([tor, agg, fabric_rate, link_delay, "0.000000"])

        for agg_offset, agg in enumerate(pod_aggs):
            core_start = agg_offset * tor_uplinks
            for core_offset in range(tor_uplinks):
                links.append(
                    [agg, cores[core_start + core_offset], fabric_rate, link_delay, "0.000000"]
                )

    info = {
        "hosts": hosts,
        "switches": len(switches),
        "links": len(links),
        "tors": len(tors),
        "aggs": len(aggs),
        "cores": len(cores),
        "agg_core_links": pods * tor_uplinks * tor_uplinks,
        "failed_links": 0,
    }
    return total_nodes, tors, aggs, cores, switches, links, info


def select_switch_tiers(switches: list[int], links: list[list]):
    degree = {switch: 0 for switch in switches}
    switch_set = set(switches)
    for src, dst, *_ in links:
        if src in switch_set:
            degree[src] += 1
        if dst in switch_set:
            degree[dst] += 1
    # In the supplied topology: ToR degree 20, aggregation degree 8, core degree 5.
    by_degree = {}
    for switch, deg in degree.items():
        by_degree.setdefault(deg, []).append(switch)
    tiers = sorted(by_degree.items(), reverse=True)
    tors = sorted(tiers[0][1])
    aggs = sorted(tiers[1][1]) if len(tiers) > 1 else []
    cores = sorted(tiers[-1][1]) if len(tiers) > 2 else []
    return tors, aggs, cores


def write_topology(path: Path, total_nodes: int, switches: list[int], links: list[list]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    lines = [
        f"{total_nodes} {len(switches)} {len(links)}",
        " ".join(map(str, switches)),
    ]
    lines += [f"{src} {dst} {rate} {delay} {error}" for src, dst, rate, delay, error in links]
    path.write_text("\n".join(lines) + "\n")


def parse_topology_variants(raw_variants: str, oversubs: list[int]) -> list[tuple[str, int, str]]:
    """Return (suffix_label, oversub_ratio, method) for topology variants.

    The legacy --oversub path keeps osN as rate-based oversubscription. Explicit
    variants allow pruned topologies such as os4_prune without changing os4.
    """
    if not raw_variants.strip():
        return [(f"os{oversub}", oversub, "rate") for oversub in oversubs]

    variants = []
    for item in raw_variants.split(","):
        label = item.strip()
        if not label:
            continue
        if not label.startswith("os"):
            raise ValueError(f"unknown topology variant: {label}")
        if label.endswith("_prune"):
            ratio_text = label[2 : -len("_prune")]
            method = "prune"
        else:
            ratio_text = label[2:]
            method = "rate"
        if not ratio_text.isdigit():
            raise ValueError(f"unknown topology variant: {label}")
        variants.append((label, int(ratio_text), method))
    return variants


def prune_agg_core_links(
    links: list[list],
    agg_core_indices: list[int],
    agg_set: set[int],
    core_set: set[int],
    oversub: int,
) -> tuple[list[list], int]:
    """Prune agg-core uplinks while keeping the topology symmetric.

    For the default h320 topology, each aggregation switch has four core uplinks.
    os4_prune keeps the lowest-numbered one for every aggregation switch, so all
    pods connect through the same reduced core subset.
    """
    if oversub <= 1:
        return links, 0

    by_agg: dict[int, list[tuple[int, int]]] = {}
    for idx in agg_core_indices:
        src, dst, *_ = links[idx]
        agg = src if src in agg_set else dst
        core = dst if src in agg_set else src
        if agg not in agg_set or core not in core_set:
            raise ValueError(f"invalid agg-core link: {src} {dst}")
        by_agg.setdefault(agg, []).append((core, idx))

    keep_indices = set()
    for agg, items in sorted(by_agg.items()):
        items = sorted(items)
        keep_count = max(1, len(items) // oversub)
        keep_indices.update(idx for _core, idx in items[:keep_count])

    agg_core_set = set(agg_core_indices)
    pruned = len(agg_core_set - keep_indices)
    pruned_links = [
        link
        for idx, link in enumerate(links)
        if idx not in agg_core_set or idx in keep_indices
    ]
    return pruned_links, pruned


def derive_topology(
    base_path: Path,
    output_path: Path,
    topology_mode: str,
    hosts: int,
    hosts_per_tor: int,
    tor_uplinks: int,
    host_rate: str,
    fabric_rate: str,
    link_delay: str,
    oversub: int,
    oversub_method: str,
    asym_fraction: float,
    asym_rate: str,
    fail_fraction: float,
    seed: int,
) -> dict:
    if topology_mode == "derived":
        total_nodes, base_hosts, switches, links = read_topology(base_path)
        if hosts > len(base_hosts):
            raise ValueError(f"requested {hosts} hosts, but topology only has {len(base_hosts)}")

        # Keep the original node numbering. This is clean for the default 320-host
        # topology and also allows quick reduced-host smoke tests without having to
        # rewrite all switch IDs.
        kept_hosts = set(base_hosts[:hosts])
        kept_links = []
        for link in links:
            src, dst, *_ = link
            if src in base_hosts and src not in kept_hosts:
                continue
            if dst in base_hosts and dst not in kept_hosts:
                continue
            kept_links.append(link[:])

        connected_switches = sorted(
            {
                node
                for link in kept_links
                for node in (link[0], link[1])
                if node in switches
            }
        )
        connected_switch_set = set(connected_switches)
        kept_links = [
            link
            for link in kept_links
            if (link[0] not in switches or link[0] in connected_switch_set)
            and (link[1] not in switches or link[1] in connected_switch_set)
        ]

        tors, aggs, cores = select_switch_tiers(connected_switches, kept_links)
    elif topology_mode == "canonical-clos":
        (
            total_nodes,
            tors,
            aggs,
            cores,
            connected_switches,
            kept_links,
            _info,
        ) = canonical_clos_topology(
            hosts, hosts_per_tor, tor_uplinks, host_rate, fabric_rate, link_delay
        )
    else:
        raise ValueError(f"unknown topology mode: {topology_mode}")

    tor_set = set(tors)
    agg_set = set(aggs)
    core_set = set(cores)

    rng = random.Random(seed)
    agg_core_indices = [
        idx
        for idx, (src, dst, *_rest) in enumerate(kept_links)
        if (src in agg_set and dst in core_set) or (src in core_set and dst in agg_set)
    ]

    pruned_links = 0
    if oversub > 1:
        if oversub_method == "rate":
            for idx in agg_core_indices:
                kept_links[idx][2] = format_rate(parse_rate(kept_links[idx][2]) / oversub)
        elif oversub_method == "prune":
            kept_links, pruned_links = prune_agg_core_links(
                kept_links, agg_core_indices, agg_set, core_set, oversub
            )
            agg_core_indices = [
                idx
                for idx, (src, dst, *_rest) in enumerate(kept_links)
                if (src in agg_set and dst in core_set) or (src in core_set and dst in agg_set)
            ]
        else:
            raise ValueError(f"unknown oversub method: {oversub_method}")

    remaining = agg_core_indices[:]
    if asym_fraction > 0:
        count = max(1, int(round(len(remaining) * asym_fraction)))
        asym_indices = set(rng.sample(remaining, min(count, len(remaining))))
        for idx in asym_indices:
            kept_links[idx][2] = asym_rate
        remaining = [idx for idx in remaining if idx not in asym_indices]

    failed = 0
    if fail_fraction > 0:
        count = max(1, int(round(len(remaining) * fail_fraction)))
        fail_indices = set(rng.sample(remaining, min(count, len(remaining))))
        kept_links = [link for idx, link in enumerate(kept_links) if idx not in fail_indices]
        failed = len(fail_indices)

    write_topology(output_path, total_nodes, connected_switches, kept_links)
    return {
        "hosts": hosts,
        "switches": len(connected_switches),
        "links": len(kept_links),
        "tors": len(tors),
        "aggs": len(aggs),
        "cores": len(cores),
        "agg_core_links": len(agg_core_indices),
        "pruned_links": pruned_links,
        "failed_links": failed,
    }


def write_flows(path: Path, flows: list[tuple[int, int, int, float]]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    lines = [str(len(flows))]
    lines += [f"{src} {dst} 3 100 {packets} {start:.9f}" for src, dst, packets, start in flows]
    path.write_text("\n".join(lines) + "\n")


def permutation_flows(hosts: int, bytes_per_flow: int, seed: int) -> list[tuple[int, int, int, float]]:
    rng = random.Random(seed)
    dsts = list(range(hosts))
    while True:
        rng.shuffle(dsts)
        if all(src != dst for src, dst in enumerate(dsts)):
            break
    return [(src, dsts[src], bytes_per_flow, DEFAULT_START_S) for src in range(hosts)]


def tornado_flows(hosts: int, bytes_per_flow: int) -> list[tuple[int, int, int, float]]:
    half = hosts // 2
    return [(src, (src + half) % hosts, bytes_per_flow, DEFAULT_START_S) for src in range(hosts)]


def write_flows_v2(path: Path, flows: list[tuple]) -> None:
    """Write job-mode flows: src dst pg dport packets start job_id trigger_id."""
    path.parent.mkdir(parents=True, exist_ok=True)
    lines = [str(len(flows))]
    lines += [
        f"{src} {dst} 3 100 {packets} {start:.9f} {job_id} {trigger_id}"
        for src, dst, packets, start, job_id, trigger_id in flows
    ]
    path.write_text("\n".join(lines) + "\n")


def alltoall_flows(hosts: int, degree: int, msg_bytes: int, seed: int) -> list[tuple]:
    """alltoall(n): every host picks `degree` distinct random targets and sends a
    message to each. All flows start together and belong to one job (job_id 0);
    JCT = max completion across all flows. Returns 6-tuples for write_flows_v2."""
    rng = random.Random(seed)
    flows = []
    for src in range(hosts):
        candidates = [h for h in range(hosts) if h != src]
        targets = rng.sample(candidates, min(degree, len(candidates)))
        for dst in targets:
            flows.append((src, dst, msg_bytes, DEFAULT_START_S, 0, -1))
    return flows


def write_job_segments(path: Path, lines: list[str]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("\n".join(lines) + "\n")


def ring_allreduce_flows(rings: list[list[int]], total_bytes: int) -> tuple[list[tuple], list[str]]:
    """Persistent ring all-reduce over explicit rings.

    Each ring edge is one long RDMA flow/QP whose send progress is gated by
    segment-level dependencies. Segment 1 on every edge is initially allowed;
    segment s+1 on edge i is unlocked when segment s on edge i-1 is completed
    at the receiver.
    """
    flows: list[tuple] = []
    segments: list[str] = [
        "# F flow_idx initial_allowed_bytes segment_bytes num_segments",
        "# D trigger_flow_idx trigger_segment dependent_flow_idx add_bytes",
    ]
    mtu = 1000
    for job_id, ring in enumerate(rings):
        K = len(ring)
        if K < 2:
            continue
        chunk = max(mtu, ((max(1, total_bytes // K) + mtu - 1) // mtu) * mtu)
        steps = 2 * (K - 1)
        flow_idx: dict[int, int] = {}
        for i in range(K):
            src = ring[i]
            dst = ring[(i + 1) % K]
            idx = len(flows)
            flow_idx[i] = idx
            flows.append((src, dst, chunk * steps, DEFAULT_START_S, job_id, -1))
            segments.append(f"F {idx} {chunk} {chunk} {steps}")

        for seg in range(1, steps):
            for i in range(K):
                prev = (i - 1) % K
                segments.append(
                    f"D {flow_idx[prev]} {seg} {flow_idx[i]} {chunk}"
                )
    return flows, segments


def allreduce_flows(hosts: int, ring_size: int, total_bytes: int) -> tuple[list[tuple], list[str]]:
    """Persistent ring all-reduce with hosts split into contiguous rings."""
    if ring_size < 2:
        return [], [
            "# F flow_idx initial_allowed_bytes segment_bytes num_segments",
            "# D trigger_flow_idx trigger_segment dependent_flow_idx add_bytes",
        ]
    num_rings = hosts // ring_size
    rings = [
        [job_id * ring_size + i for i in range(ring_size)]
        for job_id in range(num_rings)
    ]
    return ring_allreduce_flows(rings, total_bytes)


def new_ring_allreduce_flows(
    hosts: int, ring_size: int, total_bytes: int, seed: int
) -> tuple[list[tuple], list[str]]:
    """One random ring all-reduce sampled from all hosts.

    The sampled order is the ring order, so the seed controls both which hosts
    participate and their neighbor relation.
    """
    if ring_size < 2:
        return [], [
            "# F flow_idx initial_allowed_bytes segment_bytes num_segments",
            "# D trigger_flow_idx trigger_segment dependent_flow_idx add_bytes",
        ]
    if ring_size > hosts:
        raise ValueError(f"new_ring_all_reduce ring_size {ring_size} > hosts {hosts}")
    rng = random.Random(seed)
    ring = rng.sample(range(hosts), ring_size)
    return ring_allreduce_flows([ring], total_bytes)


def incast_flows(hosts: int, senders: int, msg_bytes: int, seed: int) -> list[tuple]:
    """One job: random senders simultaneously send one message to one receiver."""
    if senders < 1:
        return []
    if senders >= hosts:
        raise ValueError(f"incast senders {senders} must be < hosts {hosts}")
    rng = random.Random(seed)
    sender_nodes = rng.sample(range(hosts), senders)
    candidates = [h for h in range(hosts) if h not in set(sender_nodes)]
    receiver = rng.choice(candidates)
    return [
        (src, receiver, msg_bytes, DEFAULT_START_S, 0, -1)
        for src in sender_nodes
    ]


def read_cdf(path: Path) -> list[tuple[float, float]]:
    cdf = []
    for line in path.read_text().splitlines():
        if not line.strip():
            continue
        size, percentile = map(float, line.split())
        cdf.append((size, percentile / 100.0))
    if not cdf or cdf[-1][1] < 0.999:
        raise ValueError(f"invalid CDF: {path}")
    return cdf


def cdf_average(cdf: list[tuple[float, float]]) -> float:
    prev_size = cdf[0][0]
    prev_p = cdf[0][1]
    avg = 0.0
    for size, p in cdf[1:]:
        avg += (prev_size + size) * 0.5 * (p - prev_p)
        prev_size, prev_p = size, p
    return avg


def cdf_sample(cdf: list[tuple[float, float]], rng: random.Random) -> int:
    r = rng.random()
    prev_size, prev_p = cdf[0]
    for size, p in cdf[1:]:
        if r <= p:
            if p <= prev_p:
                return max(1, int(size))
            frac = (r - prev_p) / (p - prev_p)
            return max(1, int(prev_size + frac * (size - prev_size)))
        prev_size, prev_p = size, p
    return max(1, int(cdf[-1][0]))


def stochastic_flows(
    hosts: int,
    cdf_path: Path,
    load: float,
    duration_s: float,
    host_bandwidth: str,
    seed: int,
) -> list[tuple[int, int, int, float]]:
    rng = random.Random(seed)
    cdf = read_cdf(cdf_path)
    avg_size = cdf_average(cdf)
    bandwidth = parse_rate(host_bandwidth)
    avg_interarrival_ns = 1.0 / (bandwidth * load / 8.0 / avg_size) * 1e9
    flows = []
    for src in range(hosts):
        t = BASE_TIME_NS + int(-math.log(1.0 - rng.random()) * avg_interarrival_ns)
        while t <= BASE_TIME_NS + int(duration_s * 1e9):
            dst = rng.randrange(hosts - 1)
            if dst >= src:
                dst += 1
            bytes_to_write = max(1, cdf_sample(cdf, rng))
            flows.append((src, dst, bytes_to_write, t * 1e-9))
            t += int(-math.log(1.0 - rng.random()) * avg_interarrival_ns)
    flows.sort(key=lambda item: item[3])
    return flows


def write_config(
    path: Path,
    exp_name: str,
    algorithm: str,
    output_rel: str,
    topology_rel: str,
    flow_rel: str,
    stop_time: float,
    job_flows: bool = False,
    job_segment_rel=None,
) -> None:
    params = ALGORITHMS[algorithm]
    result_rel = f"{output_rel}/{exp_name}/result"
    lines = [
        "ENABLE_QCN 1",
        "USE_DYNAMIC_PFC_THRESHOLD 0",
        "",
        f"PACKET_PAYLOAD_SIZE {PAYLOAD_BYTES}",
        "",
        f"TOPOLOGY_FILE {topology_rel}",
        f"FLOW_FILE {flow_rel}",
        f"TRACE_FILE {output_rel}/{exp_name}/config/trace.txt",
        f"TRACE_OUTPUT_FILE {result_rel}/mix_{exp_name}_{algorithm}.tr",
        f"FCT_OUTPUT_FILE {result_rel}/fct_{exp_name}_{algorithm}.txt",
        f"PFC_OUTPUT_FILE {result_rel}/pfc_{exp_name}_{algorithm}.txt",
        "",
        f"SIMULATOR_STOP_TIME {stop_time:.3f}",
        "",
        f"CC_MODE {params['cc']}",
        "ENABLE_TCD 0",
        "STATIC_PFC_THRESHOLD 512",
        "ALPHA_RESUME_INTERVAL 50",
        "RATE_DECREASE_INTERVAL 50",
        "CLAMP_TARGET_RATE 0",
        "RP_TIMER 55",
        "EWMA_GAIN 0.00390625",
        "FAST_RECOVERY_TIMES 1",
        "RATE_AI 20Mb/s",
        "RATE_HAI 200Mb/s",
        "MIN_RATE 1000Mb/s",
        "DCTCP_RATE_AI 1000Mb/s",
        "",
        "ERROR_RATE_PER_LINK 0.0000",
        "L2_CHUNK_SIZE 4000",
        "L2_ACK_INTERVAL 1",
        "L2_BACK_TO_ZERO 0",
        "",
        f"HAS_WIN {params['has_win']}",
        "GLOBAL_T 1",
        "VAR_WIN 0",
        "FAST_REACT 0",
        "U_TARGET 0.95",
        "MI_THRESH 0",
        "INT_MULTI 1",
        "MULTI_RATE 0",
        "SAMPLE_FEEDBACK 0",
        "PINT_LOG_BASE 1.01",
        "PINT_PROB 1.0",
        "FPCC_QUEUE_Len_Offset 0.04",
        "FPCC_Ratio_QLen2Rate 1",
        "FPCC_Ratio_BaseRTT2UpdateInterval 0.5",
        "FPCC_Momentum 0",
        "FPCC_Mode 2",
        "FPCC_Use_Fixed_Queue_Len 0",
        "FPCCLFThreeMode 1",
        f"FPCC_FAST_INCREASE {params.get('fpcc_fast_increase', 1)}",
        f"FPCC_SLOW_START {params.get('fpcc_slow_start', 0)}",
        f"FPCC_SSPROBE {params.get('fpcc_ssprobe', 0)}",
        f"FPCC_PROBE_RAMPUP {params.get('fpcc_probe_rampup', 0)}",
        f"FPCC_PROBE_ACK_RATE_SPLIT {params.get('fpcc_probe_ack_rate_split', 0)}",
        f"FPCC_PROBE_PERSISTENT {params.get('fpcc_probe_persistent', 0)}",
        f"SSPROBE_BW_PROBE_RED {params.get('ssprobe_bw_probe_red', 0)}",
        f"SSPROBE_BW_PROBE_QUEUE_PKTS {params.get('ssprobe_bw_probe_queue_pkts', 10)}",
        "RATE_BOUND 1",
        "NEED_EARLY_STOP 0",
        "",
        "ACK_HIGH_PRIO 1",
        "",
        "LINK_DOWN 0 0 0",
        "",
        "ENABLE_TRACE 0",
        "",
        "KMAX_MAP 3 100000000000 3 200000000000 3 400000000000 3",
        "KMIN_MAP 3 100000000000 3 200000000000 3 400000000000 3",
        "PMAX_MAP 3 100000000000 1.00 200000000000 1.00 400000000000 1.00",
        "BUFFER_SIZE 32",
        "QLEN_MON_ENABLE 0",
        f"QLEN_MON_FILE {result_rel}/qlen_{exp_name}_{algorithm}.txt",
        "QLEN_MON_START 2000000000",
        "QLEN_MON_END 3000000000",
        # We only care about FCT, JCT and aggregate NIC OOO/buffer stats here,
        # so all per-flow / per-node debug prints stay off.
        "PRINT_FPCC 0",
        "PRINT_RATE 0",
        "PRINT_TPUT 0",
        "PRINT_OOO 0",
        "PRINT_UTIL 0",
        "PRINT_QUEUE_PERIOD 0",
        "PRINT_TOTAL_OOO_NUMBER 0",
        "",
        # NIC-level OOO degree / buffer occupancy: accumulate into a histogram
        # and emit avg/p99 once at sim end (no per-interval print).
        "OOO_STAT_ENABLE 1",
        "OOO_STAT_INTERVAL_US 10",
        f"OOO_STAT_OUTPUT_FILE {result_rel}/ooostat_{exp_name}_{algorithm}.txt",
        "",
        f"ROUTING_MODE {params['routing']}",
        f"OOO_RECV_WIN {params.get('ooo_recv_win', 1280)}",
        "OOO_RETX_MODE 1",
    ]
    if "ooo_send_mode" in params:
        lines.append(f"OOO_SEND_MODE {params['ooo_send_mode']}")
    if "ooo_send_threshold" in params:
        lines.append(f"OOO_SEND_THRESHOLD {params['ooo_send_threshold']}")
    if "ooo_send_stable_rtt_count" in params:
        lines.append(f"OOO_SEND_STABLE_RTT_COUNT {params['ooo_send_stable_rtt_count']}")
    if "ooo_send_mode" in params:
        lines.append(
            f"OOO_SEND_DQ_STABLE_ABS_TOL {params.get('ooo_send_dq_stable_abs_tol', 0.000001)}"
        )
    if "path_probe_based_ooo_send" in params:
        lines.append(
            f"PATH_PROBE_BASED_OOO_SEND {params['path_probe_based_ooo_send']}"
        )
    lines += [
        "",
        f"MULTIPATH_ENABLED {params['multipath_enabled']}",
        f"MULTIPATH_NUM_PATHS {params['paths']}",
        f"MULTIPATH_PATH_SELECTION {params['lb']}",
    ]
    if params["shared"] is not None:
        lines.append(f"MP_SHARED_WINDOW {params['shared']}")
    if "late_ack_delta" in params:
        lines.append(f"MPRDMA_LATE_ACK_DELTA_PKTS {params['late_ack_delta']}")
    if "falcon_plb_target_delay_factor" in params:
        lines.append(
            "FALCON_PLB_TARGET_DELAY_FACTOR "
            f"{params['falcon_plb_target_delay_factor']:.1f}"
        )
    # Job-mode workloads emit JCT output; ring all-reduce variants may also
    # attach segment-level dependencies.
    if job_flows:
        lines += [
            "",
            "ENABLE_JOB_FLOWS 1",
            f"JCT_OUTPUT_FILE {result_rel}/jct_{exp_name}_{algorithm}.txt",
        ]
        if job_segment_rel:
            lines.append(f"JOB_SEGMENT_FILE {job_segment_rel}")
    path.write_text("\n".join(lines) + "\n")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base-topology", type=Path, default=Path("simulation/mix/FillPipeTest/WebFCT/config/fat.txt"))
    parser.add_argument(
        "--topology-mode",
        choices=("derived", "canonical-clos"),
        default="derived",
        help="derived uses --base-topology; canonical-clos builds a regular 3-tier Clos/fat-tree",
    )
    parser.add_argument("--output-root", type=Path, default=Path("simulation/mix/MultipathEval"))
    parser.add_argument("--hosts", type=int, default=320)
    parser.add_argument("--hosts-per-tor", type=int, default=16)
    parser.add_argument("--tor-uplinks", type=int, default=4)
    parser.add_argument("--host-rate", default="100Gbps")
    parser.add_argument("--fabric-rate", default="400Gbps")
    parser.add_argument("--link-delay", default="1000ns")
    parser.add_argument("--workloads", default="permutation,tornado,websearch,cachefollower")
    parser.add_argument("--algorithms", default="fpcc,falcon,mprdma,nscc,strack,ecmp,adaptive")
    parser.add_argument("--loads", default="0.5,0.8")
    parser.add_argument("--oversub", default="1,4")
    parser.add_argument(
        "--topology-variants",
        default="",
        help=(
            "comma-separated topology variants such as os1,os4,os4_prune. "
            "If unset, variants are derived from --oversub and use rate-based osN."
        ),
    )
    parser.add_argument("--asym-fractions", default="0,0.03")
    parser.add_argument("--fail-fractions", default="0,0.01")
    parser.add_argument("--asym-rate", default="200Gbps")
    parser.add_argument(
        "--message-bytes",
        type=int,
        default=16 * 1024 * 1024,
        help="message size for permutation/tornado flows",
    )
    parser.add_argument(
        "--alltoall-degree", type=int, default=8,
        help="alltoall(n): number of random targets per host",
    )
    parser.add_argument(
        "--alltoall-bytes", type=int, default=2 * 1024 * 1024,
        help="message size per alltoall flow",
    )
    parser.add_argument(
        "--allreduce-ring-size", type=int, default=64,
        help="hosts per ring (one ring = one job) for ring all-reduce",
    )
    parser.add_argument(
        "--allreduce-bytes", type=int, default=64 * 1000 * 1000,
        help="total data per host for ring all-reduce (split into ring_size chunks)",
    )
    parser.add_argument(
        "--incast-senders", type=int, default=32,
        help="number of random senders for the incast workload",
    )
    parser.add_argument(
        "--incast-bytes", type=int, default=16 * 1024 * 1024,
        help="message size per incast sender",
    )
    parser.add_argument("--duration", type=float, default=0.1)
    parser.add_argument("--stop-time", type=float, default=2.2)
    parser.add_argument("--host-bandwidth", default="100Gbps")
    parser.add_argument("--seed", type=int, default=1)
    args = parser.parse_args()

    workloads = [item.strip() for item in args.workloads.split(",") if item.strip()]
    algorithms = [item.strip() for item in args.algorithms.split(",") if item.strip()]
    loads = [float(item) for item in args.loads.split(",") if item.strip()]
    oversubs = [int(item) for item in args.oversub.split(",") if item.strip()]
    topology_variants = parse_topology_variants(args.topology_variants, oversubs)
    asym_fractions = [float(item) for item in args.asym_fractions.split(",") if item.strip()]
    fail_fractions = [float(item) for item in args.fail_fractions.split(",") if item.strip()]
    seed_label = str(args.seed).replace("-", "m")

    try:
        output_rel = args.output_root.relative_to(Path("simulation"))
    except ValueError:
        output_rel = args.output_root
    output_rel_str = output_rel.as_posix()

    unknown = [algo for algo in algorithms if algo not in ALGORITHMS]
    if unknown:
        raise ValueError(f"unknown algorithms: {unknown}")

    generated = []
    for workload in workloads:
        workload_loads = loads if workload in {"websearch", "cachefollower"} else [0.0]
        for load in workload_loads:
            for topo_label, oversub, oversub_method in topology_variants:
                for asym in asym_fractions:
                    for fail in fail_fractions:
                        if asym > 0 and fail > 0:
                            continue
                        suffix = f"h{args.hosts}_{workload}_{topo_label}"
                        if workload in {"websearch", "cachefollower"}:
                            suffix += f"_load{int(load * 100)}"
                        if asym > 0:
                            suffix += f"_asym{int(asym * 100)}"
                        if fail > 0:
                            suffix += f"_fail{int(fail * 100)}"
                        suffix += f"_s{seed_label}"

                        exp_dir = args.output_root / suffix
                        config_dir = exp_dir / "config"
                        result_dir = exp_dir / "result"
                        config_dir.mkdir(parents=True, exist_ok=True)
                        result_dir.mkdir(parents=True, exist_ok=True)
                        (config_dir / "trace.txt").write_text("0\n")

                        topo_info = derive_topology(
                            args.base_topology,
                            config_dir / "topology.txt",
                            args.topology_mode,
                            args.hosts,
                            args.hosts_per_tor,
                            args.tor_uplinks,
                            args.host_rate,
                            args.fabric_rate,
                            args.link_delay,
                            oversub,
                            oversub_method,
                            asym,
                            args.asym_rate,
                            fail,
                            args.seed,
                        )

                        job_flows = workload in {
                            "alltoall",
                            "allreduce",
                            "new_ring_all_reduce",
                            "incast",
                        }
                        segment_lines = None
                        if workload == "permutation":
                            flows = permutation_flows(args.hosts, args.message_bytes, args.seed)
                        elif workload == "tornado":
                            flows = tornado_flows(args.hosts, args.message_bytes)
                        elif workload == "alltoall":
                            flows = alltoall_flows(
                                args.hosts, args.alltoall_degree,
                                args.alltoall_bytes, args.seed)
                        elif workload == "allreduce":
                            flows, segment_lines = allreduce_flows(
                                args.hosts, args.allreduce_ring_size,
                                args.allreduce_bytes)
                        elif workload == "new_ring_all_reduce":
                            flows, segment_lines = new_ring_allreduce_flows(
                                args.hosts,
                                args.allreduce_ring_size,
                                args.allreduce_bytes,
                                args.seed)
                        elif workload == "incast":
                            flows = incast_flows(
                                args.hosts,
                                args.incast_senders,
                                args.incast_bytes,
                                args.seed)
                        elif workload == "websearch":
                            flows = stochastic_flows(
                                args.hosts,
                                Path("traffic_gen/WebSearch_distribution.txt"),
                                load,
                                args.duration,
                                args.host_bandwidth,
                                args.seed,
                            )
                        elif workload == "cachefollower":
                            flows = stochastic_flows(
                                args.hosts,
                                Path("traffic_gen/CacheFollower.txt"),
                                load,
                                args.duration,
                                args.host_bandwidth,
                                args.seed,
                            )
                        else:
                            raise ValueError(f"unknown workload: {workload}")
                        if job_flows:
                            write_flows_v2(config_dir / "flow.txt", flows)
                            if segment_lines is not None:
                                write_job_segments(
                                    config_dir / "allreduce_segments.txt",
                                    segment_lines)
                        else:
                            write_flows(config_dir / "flow.txt", flows)

                        topology_rel = f"{output_rel_str}/{suffix}/config/topology.txt"
                        flow_rel = f"{output_rel_str}/{suffix}/config/flow.txt"
                        job_segment_rel = None
                        if segment_lines is not None:
                            job_segment_rel = (
                                f"{output_rel_str}/{suffix}/config/"
                                "allreduce_segments.txt"
                            )
                        run_lines = [
                            "#!/bin/bash",
                            "set -e",
                            f"mkdir -p {output_rel_str}/{suffix}/result",
                        ]
                        for algorithm in algorithms:
                            config_name = f"config_{suffix}_{algorithm}.txt"
                            write_config(
                                config_dir / config_name,
                                suffix,
                                algorithm,
                                output_rel_str,
                                topology_rel,
                                flow_rel,
                                args.stop_time,
                                job_flows=job_flows,
                                job_segment_rel=job_segment_rel,
                            )
                            run_lines.append(
                                "python2 ./waf --run "
                                f"'scratch/third {output_rel_str}/{suffix}/config/{config_name}' "
                                f"> {output_rel_str}/{suffix}/result/log_{algorithm}.txt 2>&1"
                            )
                        run_path = Path("simulation") / f"run_mpeval_{suffix}.sh"
                        run_path.write_text("\n".join(run_lines) + "\n")
                        run_path.chmod(0o755)
                        generated.append((suffix, len(flows), topo_info))

    print(f"generated {len(generated)} experiments under {args.output_root}")
    for name, flow_count, topo_info in generated:
        print(
            f"{name}: flows={flow_count}, hosts={topo_info['hosts']}, "
            f"switches={topo_info['switches']}, links={topo_info['links']}, "
            f"pruned_links={topo_info['pruned_links']}, "
            f"failed_links={topo_info['failed_links']}"
        )


if __name__ == "__main__":
    main()
