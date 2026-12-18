#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
FAP_DIR=$(cd "${SCRIPT_DIR}/.." && pwd)
REPO_DIR=$(cd "${FAP_DIR}/.." && pwd)
ASTRA_DIR="${REPO_DIR}/astra-sim"

ALGORITHM="${1:-fpcc_deficit_ssprobe_pru_ooo_send_rateopt}"
WORKLOAD_KIND="${2:-all_gather}"
if [[ -n "${FPCC_CONDA_PREFIX:-}" ]]; then
    CONDA_PREFIX="${FPCC_CONDA_PREFIX}"
elif [[ "${CONDA_PREFIX:-}" == */envs/fpcc ]]; then
    CONDA_PREFIX="${CONDA_PREFIX}"
else
    CONDA_PREFIX="/home/zhangxz/anaconda3/envs/fpcc"
fi

EXP_NAME="h4_astra_smoke_os1"
OUTPUT_ROOT="simulation/mix/AstraSimSmoke"
CONFIG_DIR="${FAP_DIR}/${OUTPUT_ROOT}/${EXP_NAME}/config"
RESULT_DIR="${FAP_DIR}/${OUTPUT_ROOT}/${EXP_NAME}/result"

case "${WORKLOAD_KIND}" in
    all_gather)
        WORKLOAD="${ASTRA_DIR}/examples/workload/microbenchmarks/all_gather/4npus_1MB/all_gather"
        ;;
    all_reduce)
        WORKLOAD="${ASTRA_DIR}/examples/workload/microbenchmarks/all_reduce/4npus_1MB/all_reduce"
        ;;
    reduce_scatter)
        WORKLOAD="${ASTRA_DIR}/examples/workload/microbenchmarks/reduce_scatter/4npus_1MB/reduce_scatter"
        ;;
    all_to_all)
        WORKLOAD="${ASTRA_DIR}/examples/workload/microbenchmarks/all_to_all/4npus_1MB/all_to_all"
        ;;
    *)
        echo "unknown workload kind: ${WORKLOAD_KIND}" >&2
        exit 1
        ;;
esac

SYSTEM="${ASTRA_DIR}/examples/system/native_collectives/Ring_4chunks.json"
REMOTE_MEMORY="${ASTRA_DIR}/examples/remote_memory/analytical/no_memory_expansion.json"
LOGICAL_TOPOLOGY="${CONFIG_DIR}/logical_topology.json"
NETWORK_CONFIG="mix/AstraSimSmoke/${EXP_NAME}/config/config_${EXP_NAME}_${ALGORITHM}.txt"
LOG_FILE="${RESULT_DIR}/log_${WORKLOAD_KIND}_${ALGORITHM}.txt"

cd "${FAP_DIR}"

python3 tools/generate_astra_fap_configs.py \
    --output-root "${OUTPUT_ROOT}" \
    --exp-name "${EXP_NAME}" \
    --algorithms "fpcc_deficit_ssprobe_pru_ooo_send_rateopt,nscc,falcon"

cd "${SCRIPT_DIR}"

CONDA_PREFIX="${CONDA_PREFIX}" python2 ./waf build --targets=astra_fap

mkdir -p "${RESULT_DIR}"
export LD_LIBRARY_PATH="${SCRIPT_DIR}/build:${CONDA_PREFIX}/lib:${LD_LIBRARY_PATH:-}"

"${SCRIPT_DIR}/build/scratch/astra_fap/astra_fap" \
    --workload-configuration="${WORKLOAD}" \
    --system-configuration="${SYSTEM}" \
    --network-configuration="${NETWORK_CONFIG}" \
    --remote-memory-configuration="${REMOTE_MEMORY}" \
    --logical-topology-configuration="${LOGICAL_TOPOLOGY}" \
    > "${LOG_FILE}" 2>&1

echo "ASTRA-FAP smoke finished: ${LOG_FILE}"
