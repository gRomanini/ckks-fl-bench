#!/usr/bin/env bash
# Run every benchmark and save the CSVs labeled by target and timestamp.
#
# Environment:
#   BENCH_TARGET     platform label (x86-native, x86-docker, ...). Default x86-native.
#   OMP_NUM_THREADS  OpenMP threads for OpenFHE; when set it is appended to the label (-t<N>).
#   BENCH_QUICK=1    smoke test: few configurations and repetitions (label gets -quick).
#   SKIP_PAILLIER=1  skip the Paillier baseline (its rounds take several minutes).
#   IDLE_SECONDS=N   record N seconds of an idle system first (idle baseline for sysmon).
#
# Outputs in results/: <label>_{micro,microfixed,model,mk,seal,paillier}_<ts>.csv, plus
# <label>_env_<ts>.txt (hardware/software), <label>_sysmon_<ts>.csv (1 Hz CPU, frequency,
# temperature) and <label>_phases_<ts>.csv (start/end of each benchmark, to align with sysmon).
set -euo pipefail
cd "$(dirname "$0")/.."

[ -x "build/ckks_microbench" ] || { echo "binary not found; run scripts/build.sh first"; exit 1; }

LABEL="${BENCH_TARGET:-x86-native}"
[ -n "${OMP_NUM_THREADS:-}" ] && LABEL="${LABEL}-t${OMP_NUM_THREADS}"
[ "${BENCH_QUICK:-0}" != "0" ] && LABEL="${LABEL}-quick"
export BENCH_TARGET="${LABEL}"

mkdir -p results
TS="$(date +%Y%m%d-%H%M%S)"
P="results/${BENCH_TARGET}"
PHASES="${P}_phases_${TS}.csv"

echo "==> target=${BENCH_TARGET}  arch=$(uname -m)  ts=${TS}"
bash scripts/collect_env.sh > "${P}_env_${TS}.txt"

bash scripts/sysmon.sh "${P}_sysmon_${TS}.csv" &
SYSMON_PID=$!
trap 'kill "${SYSMON_PID}" 2>/dev/null || true' EXIT

echo "phase,start_epoch,end_epoch" > "${PHASES}"
phase() {
  local name="$1"; shift
  local t0; t0="$(date +%s.%N)"
  echo "==> ${name}"
  "$@"
  echo "${name},${t0},$(date +%s.%N)" >> "${PHASES}"
}

if [ -n "${IDLE_SECONDS:-}" ]; then
  phase idle sleep "${IDLE_SECONDS}"
fi

# Primitives with OpenFHE's default scaling (FLEXIBLEAUTOEXT) and with FIXEDMANUAL,
# whose RNS layout matches the SEAL baseline.
phase micro ./build/ckks_microbench "${P}_micro_${TS}.csv"
phase microfixed env CKKS_SCALING=FIXEDMANUAL ./build/ckks_microbench "${P}_microfixed_${TS}.csv"

# FL rounds: one process per configuration, so memory is measured from a fresh process.
MODEL="${P}_model_${TS}.csv"
model_configs() {
  ./build/ckks_model_bench --list-configs | while read -r dim clients; do
    ./build/ckks_model_bench "${MODEL}" "${dim}" "${clients}"
  done
}
phase model model_configs

phase mk ./build/mkckks_bench "${P}_mk_${TS}.csv"

if [ -x "build/seal_microbench" ]; then
  phase seal ./build/seal_microbench "${P}_seal_${TS}.csv"
else
  echo "==> seal: skipped (seal_microbench not built; install SEAL and rebuild)"
fi

if [ "${SKIP_PAILLIER:-0}" = "0" ]; then
  phase paillier ./build/paillier_model_bench "${P}_paillier_${TS}.csv"
fi

echo "==> done: ${P}_*_${TS}.*"
