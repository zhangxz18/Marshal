# Marshal (NSDI '27) — ASTRA-sim + STAGE Artifact (Figure 11)

This branch (`artifact-eval-astrasim`) reproduces **Figure 11** (*Communication-time speedup and NIC-level OOD during 7B MoE Transformer training*) using **ASTRA-sim**, **STAGE**, and our **ns-3 (`astra_fap`)** backend.

For all 18 pure ns-3 figures (Figures 3, 4, 10, 12–23, 25–27), switch to the `main` branch:
```bash
git checkout main
```

For the hardware testbed (Figure 9), see [`Marshal-DPDK`](https://github.com/zhangxz18/Marshal-DPDK).

---

## 1. Directory Layout & Clone

Place `FAP` (this repo on branch `artifact-eval-astrasim`), `astra-sim`, and `stage` as **sibling directories** under a common parent directory:

```bash
mkdir -p marshal-astrasim && cd marshal-astrasim

git clone -b artifact-eval-astrasim https://github.com/zhangxz18/Marshal.git FAP
git clone https://github.com/zhangxz18/Marshal-astrasim.git astra-sim
git -C astra-sim submodule update --init --recursive
git clone https://github.com/astra-sim/stage.git

cp FAP/Ring_1chunk.json astra-sim/examples/system/native_collectives/Ring_1chunk.json
```

---

## 2. Environment Setup

```bash
conda create -y -n fap-astra python=3.10
conda activate fap-astra
conda install -y -c conda-forge protobuf libprotobuf yaml-cpp sympy numpy pandas graphviz python-graphviz tqdm matplotlib

# Also ensure python2.7 is available on PATH for ns-3.18 waf
# e.g., conda create -y -n fap-py2 python=2.7 && ln -sf "$(conda info --base)/envs/fap-py2/bin/python2" "$CONDA_PREFIX/bin/python2"
```

Generate Chakra protobuf C++ headers required by ASTRA-sim:
```bash
"${CONDA_PREFIX}/bin/protoc" et_def.proto \
  --proto_path astra-sim/extern/graph_frontend/chakra/schema/protobuf \
  --cpp_out astra-sim/extern/graph_frontend/chakra/schema/protobuf
```

Configure and build `astra_fap` (note: run a full `waf build` on a fresh checkout so all ns-3 module headers are installed):
```bash
cd FAP/simulation
python2 ./waf configure --build-profile=optimized
CONDA_PREFIX="${CONDA_PREFIX}" python2 ./waf build -j "$(nproc)"
```

---

## 3. Getting Started (4-Node Smoke Test, ~1–2 Minutes)

```bash
cd FAP
chmod +x reproduce_fig11.sh
./reproduce_fig11.sh smoke
```

A successful run ends with `ASTRA-sim + FAP ns-3 done.`.

---

## 4. Reproducing Figure 11 (Long-Running, ~5–8 Hours on 6 Cores)

This runs the 64-rank 7B MoE Transformer workload (`TP=4, DP=2, PP=4, EP=2`, 8 experts, top-2 routing, 1:1 oversubscription, 146 GB total collective traffic) across all 6 transports (Marshal, ECMP, MP-RDMA, Falcon, UET, AR) in parallel and plots Figure 11:

```bash
cd FAP
PARALLEL=6 ./reproduce_fig11.sh full
```

- **Expected wall-clock time**: **~5–8 hours** with `PARALLEL=6` (6 CPU cores).
- **Output**: `paper_figure/fig 11/nsdi27_xformer_training_speedup_nic_ood.pdf` (and `.csv`).
- **Expected paper claim**: Marshal accelerates training communication by **1.48x** relative to ECMP while keeping both p99 and maximum NIC-level OOD significantly lower than other multipath transports.

---

## Acknowledgements

This artifact builds upon [HPCC](https://github.com/alibaba-edu/High-Precision-Congestion-Control), [ASTRA-sim](https://github.com/astra-sim/astra-sim), and [STAGE](https://github.com/astra-sim/stage).
