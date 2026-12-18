#!/usr/bin/env python3
"""Generate small ASTRA-sim + FAP configuration sets.

The generated FAP config intentionally uses an empty flow file. ASTRA-sim
injects communication dynamically through scratch/astra_fap, while FAP still
owns topology, routing, congestion control, PFC, and output files.
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path

from generate_mp_eval_configs import (
    ALGORITHMS,
    canonical_clos_topology,
    write_config,
    write_topology,
)


DEFAULT_ALGORITHMS = ",".join(
    [
        "fpcc_deficit_ssprobe_pru_ooo_send_rateopt",
        "nscc",
        "falcon",
    ]
)


def output_rel_to_sim(output_root: Path) -> str:
    try:
        return output_root.relative_to(Path("simulation")).as_posix()
    except ValueError:
        return output_root.as_posix()


def compact_topology(
    hosts: int, switches: list[int], links: list[list]
) -> tuple[int, list[int], list[list]]:
    """Compact switch IDs after pruning while preserving host IDs."""
    used_switches = sorted(
        {
            node
            for link in links
            for node in (link[0], link[1])
            if node in set(switches)
        }
    )
    old_to_new = {host: host for host in range(hosts)}
    next_id = hosts
    for switch in used_switches:
        old_to_new[switch] = next_id
        next_id += 1

    compact_links = [
        [old_to_new[src], old_to_new[dst], rate, delay, error]
        for src, dst, rate, delay, error in links
    ]
    compact_switches = [old_to_new[switch] for switch in used_switches]
    return next_id, compact_switches, compact_links


def prune_canonical_agg_core_links(
    hosts: int,
    switches: list[int],
    links: list[list],
    tors: list[int],
    aggs: list[int],
    cores: list[int],
    tor_uplinks: int,
    oversub: int,
) -> tuple[int, list[int], list[list], int, int]:
    """Prune agg-core links by removing core switches, not by lowering rates."""
    if oversub <= 1:
        return max(max(switches, default=-1), hosts - 1) + 1, switches, links, 0, len(cores)
    if tor_uplinks % oversub != 0:
        raise ValueError(
            f"--oversub={oversub} must divide --tor-uplinks={tor_uplinks} "
            "for pruned ASTRA topologies"
        )

    keep_per_core_group = max(1, tor_uplinks // oversub)
    kept_cores = set()
    for group in range(tor_uplinks):
        start = group * tor_uplinks
        kept_cores.update(cores[start : start + keep_per_core_group])

    agg_set = set(aggs)
    core_set = set(cores)
    pruned_links = []
    removed_agg_core_links = 0
    for link in links:
        src, dst = link[0], link[1]
        is_agg_core = (src in agg_set and dst in core_set) or (
            src in core_set and dst in agg_set
        )
        if is_agg_core:
            core = dst if src in agg_set else src
            if core not in kept_cores:
                removed_agg_core_links += 1
                continue
        pruned_links.append(link)

    kept_switches = tors + aggs + sorted(kept_cores)
    total_nodes, compact_switches, compact_links = compact_topology(
        hosts, kept_switches, pruned_links
    )
    return (
        total_nodes,
        compact_switches,
        compact_links,
        removed_agg_core_links,
        len(kept_cores),
    )


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--output-root",
        type=Path,
        default=Path("simulation/mix/AstraSimSmoke"),
        help="Output directory relative to the FAP repository root.",
    )
    parser.add_argument("--exp-name", default="")
    parser.add_argument("--hosts", type=int, default=4)
    parser.add_argument("--hosts-per-tor", type=int, default=2)
    parser.add_argument("--tor-uplinks", type=int, default=2)
    parser.add_argument("--host-rate", default="100Gbps")
    parser.add_argument("--fabric-rate", default="100Gbps")
    parser.add_argument(
        "--oversub",
        type=int,
        default=1,
        help="Pruned fabric oversubscription ratio. Agg-core links/core switches are reduced.",
    )
    parser.add_argument("--link-delay", default="2us")
    parser.add_argument("--stop-time", type=float, default=0.1)
    parser.add_argument("--algorithms", default=DEFAULT_ALGORITHMS)
    args = parser.parse_args()

    algorithms = [item.strip() for item in args.algorithms.split(",") if item.strip()]
    unknown = [algo for algo in algorithms if algo not in ALGORITHMS]
    if unknown:
        raise ValueError(f"unknown algorithms: {unknown}")

    exp_name = args.exp_name or f"h{args.hosts}_astra_smoke_os1"
    exp_dir = args.output_root / exp_name
    config_dir = exp_dir / "config"
    result_dir = exp_dir / "result"
    config_dir.mkdir(parents=True, exist_ok=True)
    result_dir.mkdir(parents=True, exist_ok=True)

    total_nodes, tors, aggs, cores, switches, links, topo_info = canonical_clos_topology(
        hosts=args.hosts,
        hosts_per_tor=args.hosts_per_tor,
        tor_uplinks=args.tor_uplinks,
        host_rate=args.host_rate,
        fabric_rate=args.fabric_rate,
        link_delay=args.link_delay,
    )
    if args.oversub < 1:
        raise ValueError("--oversub must be >= 1")
    (
        total_nodes,
        switches,
        links,
        pruned_agg_core_links,
        kept_cores,
    ) = prune_canonical_agg_core_links(
        args.hosts,
        switches,
        links,
        tors,
        aggs,
        cores,
        args.tor_uplinks,
        args.oversub,
    )
    topo_info["oversub"] = args.oversub
    topo_info["pruned_agg_core_links"] = pruned_agg_core_links
    topo_info["kept_cores"] = kept_cores
    topo_info["switches"] = len(switches)
    topo_info["links"] = len(links)
    del tors, aggs, cores
    write_topology(config_dir / "topology.txt", total_nodes, switches, links)

    (config_dir / "flow.txt").write_text("0\n")
    (config_dir / "trace.txt").write_text("0\n")
    (config_dir / "logical_topology.json").write_text(
        json.dumps({"logical-dims": [str(args.hosts)]}, indent=2) + "\n"
    )

    output_rel = output_rel_to_sim(args.output_root)
    topology_rel = f"{output_rel}/{exp_name}/config/topology.txt"
    flow_rel = f"{output_rel}/{exp_name}/config/flow.txt"

    for algorithm in algorithms:
        config_name = f"config_{exp_name}_{algorithm}.txt"
        write_config(
            config_dir / config_name,
            exp_name,
            algorithm,
            output_rel,
            topology_rel,
            flow_rel,
            args.stop_time,
        )

    print(f"generated ASTRA-FAP configs under {exp_dir}")
    print(
        f"{exp_name}: hosts={topo_info['hosts']}, switches={topo_info['switches']}, "
        f"links={topo_info['links']}, oversub={topo_info['oversub']}:1, "
        f"kept_cores={topo_info['kept_cores']}, "
        f"pruned_agg_core_links={topo_info['pruned_agg_core_links']}, "
        f"algorithms={','.join(algorithms)}"
    )


if __name__ == "__main__":
    main()
