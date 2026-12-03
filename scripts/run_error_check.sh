#!/usr/bin/env bash
# Complementary single-process checks:
#   ckks_error_check        decryption error by scaling technique, depth and scaling factor
#   ckks_deserialize_check  cost of deserializing a message, split into its parts
#   mkckks_bench            multiparty operations with a single OpenMP thread
# Runs on the host and needs Docker and the benchmark image (make docker-build).
set -euo pipefail
cd "$(dirname "$0")/.."

TS="$(date +%Y%m%d-%H%M%S)"
mkdir -p results/singlethread
docker run --rm -v "$(pwd)/results:/opt/bench/results" --entrypoint bash \
  "${IMAGE:-ckks-microbench}" -c "
    ./build/ckks_error_check results/x86-docker_errcheck_${TS}.csv &&
    ./build/ckks_deserialize_check results/x86-docker_desercheck_${TS}.csv &&
    OMP_NUM_THREADS=1 BENCH_TARGET=x86-docker-t1 ./build/mkckks_bench results/singlethread/mk_${TS}.csv &&
    chmod a+r results/*check_${TS}.csv results/singlethread/mk_${TS}.csv"
echo "==> done: results/x86-docker_errcheck_${TS}.csv results/x86-docker_desercheck_${TS}.csv results/singlethread/mk_${TS}.csv"
