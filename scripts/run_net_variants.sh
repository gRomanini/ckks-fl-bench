#!/usr/bin/env bash
# Extra end-to-end runs that complement run_net.sh, on the same configurations:
#   d0     CKKS depth 0, default scaling technique (two limbs)
#   fm0    CKKS depth 0, FIXEDMANUAL (one limb)
#   fm1s59, fm0s50  FIXEDMANUAL with integer headroom (two limbs at 2^59, one at 2^50)
#   plain  no encryption (baseline for the same message flow)
# and the primitive microbenchmarks with a single OpenMP thread.
# Runs on the host and needs Docker and the benchmark image (make docker-build).
set -euo pipefail
cd "$(dirname "$0")/.."

CONFIGS="${NET_CONFIGS:-7850:3 7850:5 7850:10 100000:5}"
HEADROOM_CONFIGS="${NET_HEADROOM_CONFIGS:-7850:5}"
TS="$(date +%Y%m%d-%H%M%S)"
mkdir -p results/singlethread

bash scripts/sysmon.sh "results/x86-docker-variants_sysmon_${TS}.csv" &
SYSMON=$!
trap 'kill ${SYSMON} 2>/dev/null || true' EXIT

echo "### single-thread microbenchmarks"
docker run --rm -e BENCH_TARGET=x86-docker-t1 -e OMP_NUM_THREADS=1 \
  -v "$(pwd)/results:/opt/bench/results" --entrypoint bash "${IMAGE:-ckks-microbench}" -c "
    ./build/ckks_microbench results/singlethread/micro_${TS}.csv >/dev/null &&
    CKKS_SCALING=FIXEDMANUAL ./build/ckks_microbench results/singlethread/microfixed_${TS}.csv >/dev/null &&
    ./build/seal_microbench results/singlethread/seal_${TS}.csv >/dev/null &&
    chmod a+r results/singlethread/*_${TS}.csv"

echo "### depth 0, default scaling"
BENCH_TARGET=x86-docker-d0 NET_KEYS=netkeys-d0 CKKS_DEPTH=0 NET_CONFIGS="${CONFIGS}" \
  bash scripts/run_net.sh
echo "### depth 0, FIXEDMANUAL"
BENCH_TARGET=x86-docker-fm0 NET_KEYS=netkeys-fm0 CKKS_DEPTH=0 CKKS_SCALING=FIXEDMANUAL \
  NET_CONFIGS="${CONFIGS}" bash scripts/run_net.sh
echo "### FIXEDMANUAL with integer headroom: two limbs (2^59) and one limb (2^50), 5 clients"
BENCH_TARGET=x86-docker-fm1s59 NET_KEYS=netkeys-fm1s59 CKKS_DEPTH=1 CKKS_SCALING=FIXEDMANUAL \
  CKKS_SCALE_BITS=59 NET_CONFIGS="${HEADROOM_CONFIGS}" bash scripts/run_net.sh
BENCH_TARGET=x86-docker-fm0s50 NET_KEYS=netkeys-fm0s50 CKKS_DEPTH=0 CKKS_SCALING=FIXEDMANUAL \
  CKKS_SCALE_BITS=50 NET_CONFIGS="${HEADROOM_CONFIGS}" bash scripts/run_net.sh
echo "### plaintext baseline"
BENCH_TARGET=x86-docker-plain NET_KEYS=netkeys-d0 NET_MODES=plain NET_CONFIGS="${CONFIGS}" \
  bash scripts/run_net.sh
echo "### variants done"
