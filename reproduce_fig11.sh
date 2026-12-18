#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SIM="$ROOT/simulation"
EXP_NAME="${EXP_NAME:-stage_xformer_incast_tp4_dp2_pp4_ep2_r64_it1_os1}"
PARALLEL="${PARALLEL:-6}"
MODE="${1:-full}"

if [ -z "${CONDA_PREFIX:-}" ]; then
  echo "Error: please activate your conda environment (with protobuf, yaml-cpp, sympy, numpy, pandas, matplotlib) first." >&2
  exit 1
fi

if [ ! -x "$SIM/build/scratch/astra_fap/astra_fap" ]; then
  echo "==> Building astra_fap (cold build)..."
  (
    cd "$SIM"
    if [ ! -f build/c4che/_cache.py ]; then
      python2 ./waf configure --build-profile=optimized
    fi
    CONDA_PREFIX="$CONDA_PREFIX" python2 ./waf build -j "$(nproc 2>/dev/null || echo 8)"
  )
fi

case "$MODE" in
  smoke)
    echo "==> Running 4-rank STAGE + ASTRA-sim end-to-end smoke test..."
    cd "$SIM"
    ./run_astra_fap_stage_suite.sh \
      --ranks 4 --tp 2 --dp 2 --pp 1 --iterations 1 \
      --algorithms ecmp,fpcc_deficit_ssprobe_pru_ooo_send_rateopt \
      --system-config ring1 \
      --baseline ecmp \
      --parallel 2 \
      --stop-time 2 \
      --exp-name smoke_stage_r4
    ;;
  full)
    echo "==> Running Figure 11 (64-rank 7B MoE Transformer, 6 transports, parallel=$PARALLEL)..."
    cd "$SIM"
    ./run_astra_fap_stage_suite.sh \
      --ranks 64 \
      --model-size xformer_incast \
      --oversub 1 \
      --system-config ring1 \
      --algorithms fpcc_deficit_ssprobe_pru_ooo_send_rateopt,ecmp,falcon,mprdma,nscc,adaptive \
      --baseline ecmp \
      --parallel "$PARALLEL" \
      --stop-time 30 \
      --exp-name "$EXP_NAME"

    echo "==> Plotting Figure 11..."
    python3 "$ROOT/analysis/draw_nsdi27_training_speedup_nic_ood.py" \
      --experiment-dir "$SIM/mix/AstraSimStage/$EXP_NAME" \
      --output-base "$ROOT/paper_figure/fig 11/nsdi27_xformer_training_speedup_nic_ood"
    echo "Done! Output saved under $ROOT/paper_figure/fig 11/"
    ;;
  *)
    echo "Usage: $0 [smoke|full]" >&2
    exit 1
    ;;
esac
