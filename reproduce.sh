#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SIM="$ROOT/simulation"
PYTHON2="${PYTHON2:-python2}"
PYTHON3="${PYTHON3:-python3}"

QUICK_FIGS=(3 18 19 20 27)
STANDARD_FIGS=(3 4 10 13 14 15 16 17 18 19 20 21 22 23 25 26 27)
LONG_FIGS=(12)
ALL_FIGS=(3 4 10 12 13 14 15 16 17 18 19 20 21 22 23 25 26 27)

usage() {
  cat <<'EOF'
Usage: ./reproduce.sh [MODE] [OPTIONS]

Modes:
  quick       Build (if needed) and reproduce microbenchmark figures (Figs 3, 18, 19, 20, 27; ~2 min on 10+ cores)
  standard    Build (if needed) and reproduce all 17 standard ns-3 figures (Figs 3, 4, 10, 13-23, 25-27)
  long        Build (if needed) and reproduce the long-running trace figure (Fig 12: WebSearch & CacheFollower)
  all         Build (if needed) and reproduce all 18 pure ns-3 figures (standard + Fig 12)
  build       Configure and build the ns-3 simulator only
  dry-run     Validate all inputs and list planned simulations without running

Options (passed through to tools/reproduce_paper.py):
  --figures N [N ...]   Select specific paper figure numbers (overrides mode figure list)
  --jobs J              Number of parallel ns-3 workers (default: min(nproc, 8))
  --run-dir DIR         Output directory for raw simulation runs (must not exist)
  --output DIR          Output directory for final PDF/CSV figures (default: paper_figure)
  --marshal-name NAME   Legend display name for Marshal (default: Marshal)
  --skip-build          Skip checking/building the ns-3 binary
  --build-jobs J        Parallelism for waf build (default: nproc)
  -h, --help            Show this help message
EOF
}

build_ns3() {
  local bjobs="$1"
  if ! command -v "$PYTHON2" >/dev/null 2>&1; then
    echo "Error: python2 not found (required by ns-3.18 waf). Set PYTHON2=/path/to/python2." >&2
    exit 1
  fi
  echo "==> Building ns-3 simulator in $SIM (jobs=$bjobs)..."
  (
    cd "$SIM"
    if [ ! -f build/c4che/_cache.py ]; then
      "$PYTHON2" ./waf configure --build-profile=optimized --out=build
    fi
    "$PYTHON2" ./waf build -j "$bjobs"
  )
}

MODE="standard"
if [ $# -gt 0 ]; then
  case "$1" in
    quick|standard|long|all|build|dry-run)
      MODE="$1"
      shift
      ;;
    -h|--help)
      usage
      exit 0
      ;;
  esac
fi

DEFAULT_CORES="$(nproc 2>/dev/null || echo 4)"
BUILD_JOBS="$DEFAULT_CORES"
SKIP_BUILD=0
CUSTOM_FIGS=0
HAS_JOBS=0
EXTRA_ARGS=()

while [ $# -gt 0 ]; do
  case "$1" in
    -h|--help)
      usage
      exit 0
      ;;
    --skip-build)
      SKIP_BUILD=1
      shift
      ;;
    --build-jobs)
      BUILD_JOBS="$2"
      shift 2
      ;;
    --figures)
      CUSTOM_FIGS=1
      EXTRA_ARGS+=("$1")
      shift
      while [ $# -gt 0 ] && [[ "$1" != --* ]]; do
        EXTRA_ARGS+=("$1")
        shift
      done
      ;;
    --jobs)
      HAS_JOBS=1
      EXTRA_ARGS+=("$1" "$2")
      shift 2
      ;;
    *)
      EXTRA_ARGS+=("$1")
      shift
      ;;
  esac
done

if [ "$MODE" = "build" ]; then
  build_ns3 "$BUILD_JOBS"
  exit 0
fi

if [ "$MODE" = "dry-run" ]; then
  exec "$PYTHON3" "$ROOT/tools/reproduce_paper.py" run --dry-run "${EXTRA_ARGS[@]}"
fi

if [ "$SKIP_BUILD" -eq 0 ] && [ ! -x "$SIM/build/scratch/third" ]; then
  build_ns3 "$BUILD_JOBS"
fi

FIG_ARGS=()
if [ "$CUSTOM_FIGS" -eq 0 ]; then
  case "$MODE" in
    quick)    FIG_ARGS=(--figures "${QUICK_FIGS[@]}") ;;
    standard) FIG_ARGS=(--figures "${STANDARD_FIGS[@]}") ;;
    long)     FIG_ARGS=(--figures "${LONG_FIGS[@]}") ;;
    all)      FIG_ARGS=(--figures "${ALL_FIGS[@]}") ;;
  esac
fi

if [ "$HAS_JOBS" -eq 0 ]; then
  DEFAULT_JOBS=$(( DEFAULT_CORES < 8 ? DEFAULT_CORES : 8 ))
  EXTRA_ARGS+=(--jobs "$DEFAULT_JOBS")
fi

exec "$PYTHON3" "$ROOT/tools/reproduce_paper.py" run "${FIG_ARGS[@]}" "${EXTRA_ARGS[@]}"
