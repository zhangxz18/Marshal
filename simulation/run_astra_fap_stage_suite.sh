#!/usr/bin/env bash
if [ -z "${BASH_VERSION:-}" ]; then
    echo "run_astra_fap_stage_suite.sh must be run with bash: ./run_astra_fap_stage_suite.sh or bash run_astra_fap_stage_suite.sh" >&2
    return 2 2>/dev/null || exit 2
fi

set -euo pipefail

SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
FAP_DIR=$(cd "${SCRIPT_DIR}/.." && pwd)
REPO_DIR=$(cd "${FAP_DIR}/.." && pwd)
STAGE_DIR="${REPO_DIR}/stage"
ASTRA_DIR="${REPO_DIR}/astra-sim"

FULL_ALGORITHMS="fpcc_deficit,fpcc_deficit_ssprobe_pru_rateopt,fpcc_deficit_ssprobe_pru_ooo_send_rateopt,ecmp,falcon,mprdma,nscc,strack,adaptive"
MAIN_ALGORITHMS="fpcc_deficit,fpcc_deficit_ssprobe_pru_ooo_send_rateopt,falcon,nscc"

RANKS=""
TP=""
DP=""
PP=1
SP=1
EP=1
TP_SET=0
DP_SET=0
PP_SET=0
SP_SET=0
EP_SET=0
ITERATIONS=1
STOP_TIME=""
ALGORITHMS="${FULL_ALGORITHMS}"
EXP_NAME=""
MODEL_SIZE="auto"
MODEL_TYPE="llama"
EXPERTS=8
KEXPERTS=2
SYSTEM_CONFIG="auto"
BASELINE="falcon"
DRY_RUN=0
PARALLEL_JOBS=9
OVERSUB=1

usage() {
    cat <<EOF
Usage:
  $0 --ranks <N> [options]

Common examples:
  $0 --ranks 4 --iterations 2 --algorithms main
  $0 --ranks 64 --iterations 3 --algorithms all
  $0 --ranks 64 --tp 8 --dp 8 --iterations 3 --algorithms fpcc_deficit,falcon,nscc

Options:
  --ranks N             Number of ASTRA ranks / FAP hosts.
  --tp N                Tensor parallel degree. Default: inferred.
  --dp N                Data parallel degree. Default: inferred.
  --pp N                Pipeline parallel degree. Default: 1.
  --sp N                Sequence parallel degree. Default: 1.
  --ep N                Expert parallel degree. Default: 1.
  --iterations N        Consecutive training-step iterations. Default: 1.
  --stop-time SEC       Per-iteration ns-3 stop-time guard. Default: 10 for <16 ranks, else 300.
  --algorithms LIST     all, main, or comma-separated algorithm list. Default: all.
  --exp-name NAME       Output experiment name. Default includes tp/dp/ranks/iterations.
  --model-size NAME     auto, smoke, tiny, small, mid, llama, xformer_longflow, or xformer_incast. Default: auto.
  --model-type NAME     STAGE model type: llama, gpt, dense, or moe. Default: llama.
  --experts N           Number of MoE experts passed to STAGE. Default: 8.
  --kexperts N          Number of selected experts per token. Default: 2.
  --oversub N           Pruned fabric oversubscription; agg-core links are reduced. Default: 1.
  --system-config NAME  auto, ring1, ring4, or a JSON path. Default: auto.
  --baseline ALGO       Baseline for performance plot speedup. Default: falcon.
  --parallel N          Run up to N algorithms concurrently. Default: 1.
  --dry-run             Print commands without running them.

Outputs:
  FAP/simulation/mix/AstraSimStage/<exp-name>/
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --ranks) RANKS="$2"; shift 2 ;;
        --tp) TP="$2"; TP_SET=1; shift 2 ;;
        --dp) DP="$2"; DP_SET=1; shift 2 ;;
        --pp) PP="$2"; PP_SET=1; shift 2 ;;
        --sp) SP="$2"; SP_SET=1; shift 2 ;;
        --ep) EP="$2"; EP_SET=1; shift 2 ;;
        --iterations) ITERATIONS="$2"; shift 2 ;;
        --stop-time) STOP_TIME="$2"; shift 2 ;;
        --algorithms)
            case "$2" in
                all) ALGORITHMS="${FULL_ALGORITHMS}" ;;
                main) ALGORITHMS="${MAIN_ALGORITHMS}" ;;
                *) ALGORITHMS="$2" ;;
            esac
            shift 2
            ;;
        --exp-name) EXP_NAME="$2"; shift 2 ;;
        --model-size) MODEL_SIZE="$2"; shift 2 ;;
        --model-type) MODEL_TYPE="$2"; shift 2 ;;
        --experts) EXPERTS="$2"; shift 2 ;;
        --kexperts) KEXPERTS="$2"; shift 2 ;;
        --oversub) OVERSUB="$2"; shift 2 ;;
        --system-config) SYSTEM_CONFIG="$2"; shift 2 ;;
        --baseline) BASELINE="$2"; shift 2 ;;
        --parallel) PARALLEL_JOBS="$2"; shift 2 ;;
        --dry-run) DRY_RUN=1; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "unknown argument: $1" >&2; usage; exit 1 ;;
    esac
done

if [[ -z "${RANKS}" ]]; then
    usage >&2
    exit 1
fi

if ! [[ "${PARALLEL_JOBS}" =~ ^[0-9]+$ ]] || (( PARALLEL_JOBS < 1 )); then
    echo "--parallel must be a positive integer" >&2
    exit 1
fi

if [[ "${MODEL_SIZE}" == "auto" ]]; then
    if (( RANKS < 16 )); then
        MODEL_SIZE="smoke"
    else
        MODEL_SIZE="llama"
    fi
fi

if [[ "${MODEL_SIZE}" == "xformer_longflow" && "${RANKS}" == "64" ]]; then
    if (( TP_SET == 0 && DP_SET == 0 && PP_SET == 0 )); then
        TP=4
        DP=4
        PP=4
    else
        if (( TP_SET == 0 )); then
            TP=4
        fi
        if (( DP_SET == 0 )); then
            DP=4
        fi
        if [[ "${PP_SET}" == "0" && -n "${TP}" && -n "${DP}" ]]; then
            if (( TP * DP * SP == RANKS )); then
                PP=1
            else
                PP=4
            fi
        fi
    fi
fi

if [[ "${MODEL_SIZE}" == "xformer_incast" && "${RANKS}" == "64" ]]; then
    if (( TP_SET == 0 )); then
        TP=4
    fi
    if (( DP_SET == 0 )); then
        DP=2
    fi
    if (( PP_SET == 0 )); then
        PP=4
    fi
    if (( EP_SET == 0 )); then
        EP=2
    fi
fi

if [[ -z "${TP}" || -z "${DP}" ]]; then
    case "${RANKS}" in
        4) TP="${TP:-2}"; DP="${DP:-2}" ;;
        16) TP="${TP:-4}"; DP="${DP:-4}" ;;
        32) TP="${TP:-4}"; DP="${DP:-8}" ;;
        64) TP="${TP:-8}"; DP="${DP:-8}" ;;
        128) TP="${TP:-8}"; DP="${DP:-16}" ;;
        *)
            echo "cannot infer TP/DP for ranks=${RANKS}; pass --tp and --dp" >&2
            exit 1
            ;;
    esac
fi

if ! [[ "${OVERSUB}" =~ ^[0-9]+$ ]] || (( OVERSUB < 1 )); then
    echo "--oversub must be a positive integer" >&2
    exit 1
fi

if (( TP * DP * PP * SP * EP != RANKS )); then
    echo "parallel degrees do not multiply to ranks: TP*DP*PP*SP*EP=$((TP * DP * PP * SP * EP)), ranks=${RANKS}" >&2
    exit 1
fi

if [[ -z "${STOP_TIME}" ]]; then
    if (( RANKS < 16 )); then
        STOP_TIME=10
    else
        STOP_TIME=300
    fi
fi

case "${MODEL_SIZE}" in
    smoke)
        DMODEL=1024
        DFF=2816
        HEAD=16
        KVHEAD=16
        NUM_STACKS=4
        SEQ=512
        BATCH=8
        MICRO_BATCH=8
        EST_PARAMS="0.12B"
        ;;
    tiny)
        DMODEL=2048
        DFF=5504
        HEAD=16
        KVHEAD=16
        NUM_STACKS=12
        SEQ=512
        BATCH=16
        MICRO_BATCH=16
        EST_PARAMS="0.74B"
        ;;
    small)
        DMODEL=2048
        DFF=5504
        HEAD=16
        KVHEAD=16
        NUM_STACKS=24
        SEQ=1024
        BATCH=32
        MICRO_BATCH=32
        EST_PARAMS="1.35B"
        ;;
    mid)
        DMODEL=4096
        DFF=11008
        HEAD=32
        KVHEAD=8
        NUM_STACKS=32
        SEQ=1024
        BATCH=64
        MICRO_BATCH=64
        EST_PARAMS="5.93B"
        ;;
    xformer_longflow)
        DMODEL=2048
        DFF=5504
        HEAD=16
        KVHEAD=16
        NUM_STACKS=8
        SEQ=2048
        BATCH=64
        MICRO_BATCH=16
        EST_PARAMS="0.78B synthetic transformer"
        ;;
    xformer_incast)
        DMODEL=5120
        DFF=13824
        HEAD=40
        KVHEAD=8
        NUM_STACKS=4
        SEQ=4096
        BATCH=32
        MICRO_BATCH=16
        EST_PARAMS="wide 4-layer synthetic MoE transformer"
        if [[ "${MODEL_TYPE}" == "llama" ]]; then
            MODEL_TYPE="moe"
        fi
        ;;
    llama|qwen)
        DMODEL=5120
        DFF=13824
        HEAD=40
        KVHEAD=8
        NUM_STACKS=48
        SEQ=2048
        BATCH=64
        MICRO_BATCH=64
        EST_PARAMS="13.5B"
        ;;
    *)
        echo "unknown --model-size: ${MODEL_SIZE}" >&2
        exit 1
        ;;
esac

if [[ -z "${EXP_NAME}" ]]; then
    if [[ "${MODEL_SIZE}" == "xformer_longflow" || "${MODEL_SIZE}" == "xformer_incast" ]]; then
        EXP_NAME="stage_xformer_tp${TP}_dp${DP}_pp${PP}_r${RANKS}_it${ITERATIONS}_${MODEL_SIZE}"
    else
        EXP_NAME="stage_llama_tp${TP}_dp${DP}_r${RANKS}_it${ITERATIONS}_${MODEL_SIZE}"
    fi
fi

if [[ -n "${FPCC_CONDA_PREFIX:-}" ]]; then
    CONDA_PREFIX="${FPCC_CONDA_PREFIX}"
elif [[ -n "${CONDA_PREFIX:-}" ]]; then
    CONDA_PREFIX="${CONDA_PREFIX}"
else
    echo "Error: please activate a conda environment (CONDA_PREFIX) or set FPCC_CONDA_PREFIX." >&2
    exit 1
fi

if [[ ! -d "${STAGE_DIR}" ]]; then
    echo "missing ${STAGE_DIR}; clone STAGE next to FAP and astra-sim first" >&2
    exit 1
fi
if [[ ! -d "${ASTRA_DIR}" ]]; then
    echo "missing ${ASTRA_DIR}; clone astra-sim next to FAP first" >&2
    exit 1
fi

WORKLOAD_DIR="${FAP_DIR}/simulation/mix/AstraSimStage/${EXP_NAME}/config/workload"
OUTPUT_ROOT="simulation/mix/AstraSimStage"
CONFIG_DIR="${FAP_DIR}/${OUTPUT_ROOT}/${EXP_NAME}/config"
RESULT_DIR="${FAP_DIR}/${OUTPUT_ROOT}/${EXP_NAME}/result"
WORKLOAD_PREFIX="mix/AstraSimStage/${EXP_NAME}/config/workload/workload"
COMM_GROUP="mix/AstraSimStage/${EXP_NAME}/config/workload/workload.json"
LOGICAL_TOPOLOGY="${CONFIG_DIR}/logical_topology.json"

if [[ "${SYSTEM_CONFIG}" == "auto" ]]; then
    if [[ "${MODEL_SIZE}" == "xformer_longflow" || "${MODEL_SIZE}" == "xformer_incast" ]]; then
        SYSTEM_CONFIG="ring1"
    else
        SYSTEM_CONFIG="ring4"
    fi
fi

case "${SYSTEM_CONFIG}" in
    ring1)
        SYSTEM_CONFIG_PATH="${ASTRA_DIR}/examples/system/native_collectives/Ring_1chunk.json"
        ;;
    ring4)
        SYSTEM_CONFIG_PATH="${ASTRA_DIR}/examples/system/native_collectives/Ring_4chunks.json"
        ;;
    /*)
        SYSTEM_CONFIG_PATH="${SYSTEM_CONFIG}"
        ;;
    *)
        SYSTEM_CONFIG_PATH="${ASTRA_DIR}/${SYSTEM_CONFIG}"
        ;;
esac

if [[ "${DRY_RUN}" != "1" && ! -f "${SYSTEM_CONFIG_PATH}" ]]; then
    echo "missing ASTRA system config: ${SYSTEM_CONFIG_PATH}" >&2
    exit 1
fi

if (( RANKS < 16 )); then
    HOSTS_PER_TOR=2
    TOR_UPLINKS=2
else
    HOSTS_PER_TOR=4
    TOR_UPLINKS=4
fi

run_cmd() {
    echo "+ $*"
    if [[ "${DRY_RUN}" != "1" ]]; then
        "$@"
    fi
}

mkdir -p "${WORKLOAD_DIR}" "${RESULT_DIR}"

echo "Experiment: ${EXP_NAME}"
echo "Ranks=${RANKS}, TP=${TP}, DP=${DP}, PP=${PP}, SP=${SP}, EP=${EP}, iterations=${ITERATIONS}"
echo "Algorithms=${ALGORITHMS}"
echo "Parallel jobs=${PARALLEL_JOBS}"
echo "Model=${MODEL_SIZE}, model_type=${MODEL_TYPE}, approx_params=${EST_PARAMS}, dmodel=${DMODEL}, layers=${NUM_STACKS}, seq=${SEQ}, batch=${BATCH}, experts=${EXPERTS}, kexperts=${KEXPERTS}"
echo "Oversub=${OVERSUB}:1"
echo "SystemConfig=${SYSTEM_CONFIG_PATH}"

(
    cd "${STAGE_DIR}"
    run_cmd "${CONDA_PREFIX}/bin/python" main.py \
        --output_dir "${WORKLOAD_DIR}" \
        --output_name workload.%d.et \
        --dp "${DP}" \
        --tp "${TP}" \
        --pp "${PP}" \
        --sp "${SP}" \
        --ep "${EP}" \
        --weight_sharded false \
        --model_type "${MODEL_TYPE}" \
        --dmodel "${DMODEL}" \
        --dff "${DFF}" \
        --head "${HEAD}" \
        --kvhead "${KVHEAD}" \
        --num_stacks "${NUM_STACKS}" \
        --experts "${EXPERTS}" \
        --kexperts "${KEXPERTS}" \
        --seq "${SEQ}" \
        --batch "${BATCH}" \
        --micro_batch "${MICRO_BATCH}" \
        --mixed_precision true \
        --chakra_schema_version v0.0.4
)

(
    cd "${FAP_DIR}"
    run_cmd python3 tools/generate_astra_fap_configs.py \
        --output-root "${OUTPUT_ROOT}" \
        --exp-name "${EXP_NAME}" \
        --hosts "${RANKS}" \
        --hosts-per-tor "${HOSTS_PER_TOR}" \
        --tor-uplinks "${TOR_UPLINKS}" \
        --oversub "${OVERSUB}" \
        --stop-time "${STOP_TIME}" \
        --algorithms "${ALGORITHMS}"
)

run_cmd env CONDA_PREFIX="${CONDA_PREFIX}" python2 "${SCRIPT_DIR}/waf" build --targets=astra_fap

IFS=',' read -r -a ALG_ARRAY <<< "${ALGORITHMS}"
export LD_LIBRARY_PATH="${SCRIPT_DIR}/build:${CONDA_PREFIX}/lib:${LD_LIBRARY_PATH:-}"

run_algorithm() {
    local ALG="$1"
    local NETWORK_CONFIG="mix/AstraSimStage/${EXP_NAME}/config/config_${EXP_NAME}_${ALG}.txt"
    local LOG_FILE="${RESULT_DIR}/log_${ALG}.txt"
    local ITERATION_SUMMARY_FILE="${RESULT_DIR}/iteration_summary_${EXP_NAME}_${ALG}.csv"
    echo "=== ${EXP_NAME} / ${ALG} start ==="
    if [[ "${DRY_RUN}" == "1" ]]; then
        echo "+ ${SCRIPT_DIR}/build/scratch/astra_fap/astra_fap --workload-configuration=${WORKLOAD_PREFIX} --system-configuration=${SYSTEM_CONFIG_PATH} --network-configuration=${NETWORK_CONFIG} --remote-memory-configuration=${ASTRA_DIR}/examples/remote_memory/analytical/no_memory_expansion.json --logical-topology-configuration=${LOGICAL_TOPOLOGY} --comm-group-configuration=${COMM_GROUP} --iteration-summary-output=${ITERATION_SUMMARY_FILE} --workload-iterations=${ITERATIONS} > ${LOG_FILE} 2>&1"
    else
        "${SCRIPT_DIR}/build/scratch/astra_fap/astra_fap" \
            --workload-configuration="${WORKLOAD_PREFIX}" \
            --system-configuration="${SYSTEM_CONFIG_PATH}" \
            --network-configuration="${NETWORK_CONFIG}" \
            --remote-memory-configuration="${ASTRA_DIR}/examples/remote_memory/analytical/no_memory_expansion.json" \
            --logical-topology-configuration="${LOGICAL_TOPOLOGY}" \
            --comm-group-configuration="${COMM_GROUP}" \
            --iteration-summary-output="${ITERATION_SUMMARY_FILE}" \
            --workload-iterations="${ITERATIONS}" \
            > "${LOG_FILE}" 2>&1
    fi
    echo "=== ${EXP_NAME} / ${ALG} done ==="
}

RUNNING_PIDS=()
RUNNING_ALGS=()
FAILED_ALGS=()
FAILED_CODES=()

wait_for_oldest_job() {
    local pid="${RUNNING_PIDS[0]}"
    local alg="${RUNNING_ALGS[0]}"
    local status=0
    if wait "${pid}"; then
        echo "=== ${EXP_NAME} / ${alg} exit=0 ==="
    else
        status=$?
        echo "=== ${EXP_NAME} / ${alg} exit=${status} ===" >&2
        FAILED_ALGS+=("${alg}")
        FAILED_CODES+=("${status}")
    fi
    RUNNING_PIDS=("${RUNNING_PIDS[@]:1}")
    RUNNING_ALGS=("${RUNNING_ALGS[@]:1}")
}

for ALG in "${ALG_ARRAY[@]}"; do
    while (( ${#RUNNING_PIDS[@]} >= PARALLEL_JOBS )); do
        wait_for_oldest_job
    done
    run_algorithm "${ALG}" &
    RUNNING_PIDS+=("$!")
    RUNNING_ALGS+=("${ALG}")
done

while (( ${#RUNNING_PIDS[@]} > 0 )); do
    wait_for_oldest_job
done

UNFINISHED_ALGS=()
if [[ "${DRY_RUN}" != "1" ]]; then
    for ALG in "${ALG_ARRAY[@]}"; do
        ITERATION_SUMMARY_FILE="${RESULT_DIR}/iteration_summary_${EXP_NAME}_${ALG}.csv"
        if [[ ! -s "${ITERATION_SUMMARY_FILE}" ]] || (( $(wc -l < "${ITERATION_SUMMARY_FILE}") <= 1 )); then
            UNFINISHED_ALGS+=("${ALG}")
        fi
    done
fi

run_optional_cmd() {
    echo "+ $*"
    if [[ "${DRY_RUN}" == "1" ]]; then
        return 0
    fi
    set +e
    "$@"
    local status=$?
    set -e
    if (( status != 0 )); then
        echo "warning: command failed with exit=${status}: $*" >&2
    fi
    return "${status}"
}

PLOT_FAILED=0
if [[ "${DRY_RUN}" != "1" ]]; then
    if ! run_optional_cmd python3 "${FAP_DIR}/analysis/draw_astra_fct_performance.py" \
        -d "${RESULT_DIR}" \
        -e "${EXP_NAME}" \
        -c "${ALG_ARRAY[@]}" \
        -b "${BASELINE}"; then
        PLOT_FAILED=1
    fi
    if ! run_optional_cmd python3 "${FAP_DIR}/analysis/draw_astra_stage_summary.py" \
        -d "${RESULT_DIR}" \
        -e "${EXP_NAME}" \
        -c "${ALG_ARRAY[@]}" \
        -b "${BASELINE}"; then
        PLOT_FAILED=1
    fi
fi

echo "Done: ${FAP_DIR}/simulation/mix/AstraSimStage/${EXP_NAME}"

if (( ${#UNFINISHED_ALGS[@]} > 0 )); then
    echo "warning: algorithms without a completed iteration summary: ${UNFINISHED_ALGS[*]}" >&2
fi
if (( ${#FAILED_ALGS[@]} > 0 )); then
    echo "failed algorithms:" >&2
    for i in "${!FAILED_ALGS[@]}"; do
        echo "  ${FAILED_ALGS[$i]} exit=${FAILED_CODES[$i]}" >&2
    done
    exit 1
fi
if (( PLOT_FAILED != 0 )); then
    exit 1
fi
