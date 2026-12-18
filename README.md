# Marshal

This is the artifact for **Marshal: Taming Disorder in Packet Spraying** (NSDI '27).
Marshal is a packet-level multipath transport with high throughput and controllable packet reordering, combining a multipath controller and a packet scheduler to bound packet disorder.
It also includes implementations of Falcon, UET (NSCC+REPS), MP-RDMA, and the other multipath transports compared in the paper.

This repository (`main` branch) contains the cleaned, self-contained **ns-3 simulation artifact** for Marshal. It reproduces all 18 pure ns-3 simulation figures in the paper (Figures 3, 4, 10, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 25, 26, and 27) from scratch using a single branch and a one-click script (`./reproduce.sh`).

> **Other artifact components:**
> - **Distributed MoE Training (Figure 11, ASTRA-sim + STAGE)**: hosted on the dedicated branch [`artifact-eval-astrasim`](https://github.com/zhangxz18/Marshal/tree/artifact-eval-astrasim) together with [`Marshal-astrasim`](https://github.com/zhangxz18/Marshal-astrasim) (see [Section 3.2](#32-distributed-moe-transformer-training-figure-11-astra-sim--stage) below).
> - **Hardware Testbed (Figure 9, DPDK + ConnectX-7 + Tofino)**: hosted in [`Marshal-DPDK`](https://github.com/zhangxz18/Marshal-DPDK) (remote testbed access available for NSDI '27 AE reviewers).

---

## 1. Environment Setup

### System Requirements
- **OS**: Linux x86\_64 (tested on Ubuntu 22.04)
- **Compiler**: `g++` / `gcc` with C++11+ support (tested with GCC 11.4.0)
- **Python 2.7**: required by ns-3.18's `waf` build system (`python2`)
- **Python 3.8+**: required for orchestration and plotting (tested with Python 3.10)
- **Recommended Hardware**: 16–32+ CPU cores and 32+ GB RAM for parallel execution (each ns-3 simulation is single-threaded)

### Conda Setup (Recommended)
```bash
# 1. Create a Python 2.7 environment for waf
conda create -y -n fap-py2 python=2.7

# 2. Create a Python 3.10 environment for scripts & plotting
conda create -y -n fap-py3 python=3.10
conda activate fap-py3
pip install -r requirements.txt

# 3. Expose python2 inside fap-py3 so both python2 and python3 are on PATH
ln -sf "$(conda info --base)/envs/fap-py2/bin/python2" "$CONDA_PREFIX/bin/python2"
```

Verify both executables and plotting dependencies:
```bash
python2 --version   # Python 2.7.x
python3 --version   # Python 3.10.x
python3 -c "import numpy, matplotlib, fitz; print('OK')"
```

---

## 2. Getting Started Instructions (Kick-the-Tires, ~3–5 Minutes)

To quickly verify that the simulator compiles and produces figures end-to-end:

```bash
# 1. Validate all experiment configurations and inputs (no simulation executed)
./reproduce.sh dry-run

# 2. Build ns-3 (optimized profile, ~40s on 32 cores) and run the 5 microbenchmark
#    figures (Figs 3, 18, 19, 20, 27 — 10 simulations total, ~2 min on 10+ cores)
./reproduce.sh quick --jobs 8
```

Generated PDFs, CSVs, and provenance metadata will appear under `paper_figure/`:
- `paper_figure/fig 3/paper_16to4_wide_combined_queue_ooo_path_zoom.pdf`
- `paper_figure/fig 18/sender_churn_initial4_queue_util.pdf`
- `paper_figure/fig 19/paper_16to4_queue_envelope_overall.pdf`
- `paper_figure/fig 20/delay_steps_marshal_skip_ood_timeseries.pdf`
- `paper_figure/fig 27/link_rate_churn_queue_util.pdf`

---

## 3. Detailed Instructions

All experiments write raw simulation logs into an isolated timestamped directory under `paper_runs/` (or a custom `--run-dir`) and place final PDFs + numerical CSVs into `paper_figure/fig <N>/` (or a custom `--output`).

### 3.1 Pure ns-3 Experiments (All 18 Figures)

Run all 18 pure ns-3 figures (Figures 3, 4, 10, 12–23, 25–27; **219 unique simulations**) in one command:

```bash
./reproduce.sh all --jobs 16
```

- **Estimated total wall-clock time**: **~1.5 hours** on 32 cores, or **~2.5–3 hours** on 16 cores (~36 core-hours total).
- You can also run any subset of figures with `--figures`, e.g.:
  ```bash
  ./reproduce.sh --figures 10 14 15 16 --jobs 8
  ```

#### Per-Figure Breakdown & Measured Runtimes

| Figure | Description | Jobs | Longest Single Job | Total Core-Time | Output PDF |
| :---: | :--- | :---: | :---: | :---: | :--- |
| **Fig 3** | Synchronized flows (queue & OOD) | 3 | ~38 s | ~1.2 min | `fig 3/paper_16to4_wide_combined_queue_ooo_path_zoom.pdf` |
| **Fig 4** | Persistent delay difference (0–25 µs) | 24 | ~17 min | ~220 min | `fig 4/ooo_max_vs_dynamic_delay_with_mprdma_skip_sum_once.pdf` |
| **Fig 10** | Typical datacenter traffic (OS1 & OS4) | 36 | ~29 min | ~286 min | `fig 10/nsdi27_lossless_speedup_nic_ood_combined.pdf` |
| **Fig 12** | Realistic datacenter workloads (WebSearch & CacheFollower) | 24 | ~53 min | ~800 min | `fig 12/nsdi27_fct_nic_ood_combined.pdf` |
| **Fig 13** | Heterogeneous network conditions | 18 | ~20 min | ~200 min | `fig 13/nsdi27_hetero_dynamic_speedup_nic_ood_combined_compact.pdf` |
| **Fig 14** | Reorder-buffer sweep (32 KB–1.2 MB) | 36 | ~50 s | ~12 min | `fig 14/incast4_background_os1_buffer.pdf` |
| **Fig 15** | Transport loss recovery (0.1% loss) | 6 | ~8 min | ~41 min | `fig 15/nsdi27_transport_recovery_combined_os1.pdf` |
| **Fig 16** | Marshal recovery mechanisms | 5 | ~13 min | ~42 min | `fig 16/nsdi27_marshal_recovery_retx_delay_os1.pdf` |
| **Fig 17** | 32-to-1 incast fairness | 6 | ~65 s | ~4.0 min | `fig 17/nsdi27_incast32_throughput_fairness.pdf` |
| **Fig 18** | Sender churn convergence | 2 | ~75 s | ~2.3 min | `fig 18/sender_churn_initial4_queue_util.pdf` |
| **Fig 19** | Stable path queues | 3 | ~38 s | ~1.2 min | `fig 19/paper_16to4_queue_envelope_overall.pdf` |
| **Fig 20** | Packet scheduling under delay steps | 2 | ~66 s | ~2.1 min | `fig 20/delay_steps_marshal_skip_ood_timeseries.pdf` |
| **Fig 21** | Component ablation (Permutation OS1) | 4 | ~14 min | ~52 min | `fig 21/nsdi27_permutation_os1_ablation_nic_ood.pdf` |
| **Fig 22** | Topology scalability ($k=10..16$) | 12 | ~36 min | ~245 min | `fig 22/nsdi27_topology_scalability_speedup_p99_ood.pdf` |
| **Fig 23** | Parameter sensitivity ($T_u, \tau_q$) | 20 | ~14 min | ~182 min | `fig 23/nsdi27_marshal_parameter_sensitivity_max_ood.pdf` |
| **Fig 25** | Multi-RTT fairness (Appendix) | 6 | ~6 min | ~19 min | `fig 25/nsdi27_rtt_fairness_departures_throughput.pdf` |
| **Fig 26** | EQDS comparison (Appendix) | 12 | ~13 min | ~75 min | `fig 26/eqds_rts_marshal_jct_ood_compact.pdf` |
| **Fig 27** | Bandwidth changes (Appendix) | 2 | ~88 s | ~2.6 min | `fig 27/link_rate_churn_queue_util.pdf` |

---

### 3.2 Distributed MoE Transformer Training (Figure 11, ASTRA-sim + STAGE)

Figure 11 uses ASTRA-sim + STAGE coupled with our ns-3 backend (`astra_fap`) to simulate 64-rank 7B MoE Transformer training (`stage_xformer_incast_tp4_dp2_pp4_ep2_r64_it1_os1`, 6 transports, ~5–8 hours wall-clock with 6 parallel workers). Because ASTRA-sim requires a separate build target and sibling repositories (`Marshal-astrasim` and `stage`), it is packaged on a dedicated branch:

```bash
git checkout artifact-eval-astrasim
# Follow the README.md on that branch to build astra_fap and reproduce Figure 11.
```

---

## 4. Artifact Claims & Notes on Paper Discrepancies

Every key quantitative claim in the paper is reproduced by this artifact (e.g., Fig 10 speedup `1.12x–3.26x` and OOD reductions `28.6%–97.5%`, Fig 14 `94.8 Gbps` at 32 KB with `1.38x–8.51x` gain, Fig 16 ER4 `19.2 µs / 0.05%` and flow RACK-TLP `18.2 µs / 1.2%`, Fig 21 ARCC vs. Swift `-87.3%` avg / `-53.3%` p99 OOD).

For full transparency during Artifact Evaluation, we note the following discrepancies relative to the submitted PDF (all of which will be updated/fixed in the camera-ready version):

1. **Figures 13 & 22 (OOD accounting bugfix)**: When generating the submitted Figures 13 and 22, a receive-side QP retirement bug (`m_completedRxQps` in `rdma-hw.cc`) allowed late in-flight packets arriving after flow completion to recreate an empty receive QP, diluting `SampleOooStat()` with idle-period zero samples and suppressing Marshal's p99 OOD toward `0`. With this bug fixed (consistent with the rest of the simulator), Marshal's p99 NIC-level OOD is `49 / 60 / 0` packets across the three heterogeneous scenarios in Figure 13 (still the lowest OOD and highest speedup among all multipath baselines) and `20–23` packets across $k=10..16$ in Figure 22 (still ~5× lower than Falcon's ~115 packets). All core claims remain unchanged.
2. **Minor randomness-induced variance for probabilistic-ECN baselines (Figures 12, 17, 22, 23, 26)**: Baselines that rely on probabilistic ECN marking—specifically ECMP (DCQCN) and UET (NSCC)—inherently involve random sampling during congestion marking, whereas deterministic step-ECN MP-RDMA (`KMIN=KMAX, PMAX=1.0`) and non-ECN transports (Marshal, Falcon, AR) are deterministic. Adding random link-loss support to the simulator shifts ns-3's global RNG stream (equivalent to changing the random seed for probabilistic ECN marking), which introduces minor numerical variance for ECMP and UET (e.g., ECMP speedup in Figure 22 varies slightly from `3.31×–3.81×` to `3.13×–4.32×` while Marshal and Falcon JCTs match to the microsecond, and ECMP/UET in Figure 17 show minor rate/fairness shifts). This randomness does not affect any qualitative trends or conclusions.
3. **Figure 18 (Sender churn — paper text typo)**: The submitted paper text states *"Initially, 8 flows share the bottleneck"*; this is a typo in the text—the actual experiment starts with **4** initial flows.
4. **Figure 23 (Parameter sensitivity — paper text typo)**: The submitted paper text states *"under permutation traffic"*; this is a typo—the parameter sweep runs **All-to-All** traffic (2,560 flows) and reproduces `0.92×–1.00×` normalized throughput and low maximum OOD.

---

## 5. Repository Structure

```text
.
├── README.md                  # This file
├── reproduce.sh               # One-click build, run, and plot entry point
├── requirements.txt           # Python 3 plotting dependencies
├── analysis/                  # Plotting scripts for the 18 pure ns-3 figures
├── tools/
│   ├── reproduce_paper.py     # Isolated experiment runner & figure generator
│   ├── paper_plot_worker.py   # Plot adapter wrapper
│   └── paper_figures.json     # Manifest of all 18 figures, configs, and draw commands
└── simulation/
    ├── src/                   # ns-3.18 + Marshal (ARCC/PRU/Deficit/OOO-send) & baselines
    ├── scratch/third.cc       # Main ns-3 simulation driver
    └── mix/                   # Minimal topologies, flow traces, and configs for the 18 figures
```

## Acknowledgements

Our ns-3 simulation framework is built upon [HPCC (High-Precision Congestion Control)](https://github.com/alibaba-edu/High-Precision-Congestion-Control). We thank the authors of HPCC for open-sourcing their ns-3 RDMA simulator.

## License

The ns-3 simulator and its derivative simulation code under `simulation/` are licensed under the **GNU General Public License v2.0** (see `simulation/LICENSE`).
