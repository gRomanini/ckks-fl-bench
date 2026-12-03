#!/usr/bin/env bash
# End-to-end aggregation rounds between containers under emulated network profiles.
# Runs on the host and needs Docker and the benchmark image (make docker-build).
#
# Environment:
#   BENCH_TARGET    platform label (default x86-docker)
#   BENCH_QUICK=1   smoke test: two profiles, one small configuration, one round
#   NET_ROUNDS      recorded rounds per configuration (default 5)
#   CLIENT_THREADS  OpenMP threads per client container (default 1)
#   MAX_UPLOAD_S    skip configurations whose upload alone would exceed this (default 60)
#   NET_CONFIGS     model_dim:num_clients list (default: the full matrix)
#   NET_MODES       modes to run: single, threshold, plain (default: single threshold)
#   NET_KEYS        key directory under results/ (default netkeys)
#   CKKS_DEPTH, CKKS_SCALING, CKKS_SCALE_BITS   passed to the key setup
#                   (defaults: 1, OpenFHE default, 40)
#   NET_PROFILES    name:rate_mbit:delay_ms list (default: the five profiles)
#   NETEM_LOSS, NETEM_JITTER   random loss (percent) and delay variation (ms) on every link
#   CLIENT_CPUS     CPU quota of each client container, e.g. 0.05 (default: unlimited)
set -euo pipefail
cd "$(dirname "$0")/.."

IMAGE="${IMAGE:-ckks-microbench}"
NET="flnet"
SUBNET="172.28.0.0/24"
SERVER_IP="172.28.0.2"
PORT=7000
LABEL="${BENCH_TARGET:-x86-docker}"
ROUNDS="${NET_ROUNDS:-5}"
CLIENT_THREADS="${CLIENT_THREADS:-1}"
MAX_UPLOAD_S="${MAX_UPLOAD_S:-60}"

# name:rate_mbit:one_way_delay_ms (rate 0 = unshaped bridge)
PROFILES=(none:0:0 r100:100:1 r20:20:10 r5:5:25 r1:1:50)
# model_dim:num_clients
CONFIGS=(7850:5 100000:5 7850:3 7850:10)
MODES=(single threshold)
[ -n "${NET_CONFIGS:-}" ] && read -r -a CONFIGS <<< "${NET_CONFIGS}"
[ -n "${NET_PROFILES:-}" ] && read -r -a PROFILES <<< "${NET_PROFILES}"
CPU_ARGS=()
[ -n "${CLIENT_CPUS:-}" ] && CPU_ARGS=(--cpus "${CLIENT_CPUS}")
NETEM_ENV=(-e NETEM_LOSS="${NETEM_LOSS:-}" -e NETEM_JITTER="${NETEM_JITTER:-}")
[ -n "${NET_MODES:-}" ] && read -r -a MODES <<< "${NET_MODES}"

if [ "${BENCH_QUICK:-0}" != "0" ]; then
  LABEL="${LABEL}-quick"
  PROFILES=(none:0:0 r20:20:10)
  CONFIGS=(7850:3)
  ROUNDS=1
fi

mkdir -p results
TS="$(date +%Y%m%d-%H%M%S)"
CSV="results/${LABEL}_net_${TS}.csv"
KEYS="results/${NET_KEYS:-netkeys}"
RES="$(pwd)/results"

cleanup() {
  docker ps -aq --filter "label=flnet" | xargs -r docker rm -f >/dev/null 2>&1 || true
  docker network rm "${NET}" >/dev/null 2>&1 || true
}
trap cleanup EXIT
cleanup
docker network create --subnet "${SUBNET}" "${NET}" >/dev/null

run() {
  docker run --rm --label flnet --entrypoint bash -e BENCH_TARGET="${LABEL}" \
    -v "${RES}:/opt/bench/results" "$@"
}

for cfg in "${CONFIGS[@]}"; do
  K="${cfg#*:}"
  if [ ! -f "${KEYS}/k${K}/cc.bin" ]; then
    mkdir -p "${KEYS}/k${K}"
    run -e CKKS_DEPTH="${CKKS_DEPTH:-1}" -e CKKS_SCALING="${CKKS_SCALING:-}" \
      -e CKKS_SCALE_BITS="${CKKS_SCALE_BITS:-40}" "${IMAGE}" \
      -c "./build/fl_net_round setup ${KEYS}/k${K} ${K}"
  fi
done

for prof in "${PROFILES[@]}"; do
  IFS=: read -r PNAME RATE DELAY <<< "${prof}"
  for cfg in "${CONFIGS[@]}"; do
    D="${cfg%%:*}"; K="${cfg#*:}"
    if [ "${RATE}" != "0" ]; then
      # one 788 kB ciphertext per 8192 parameters
      EST=$(( ( (D + 8191) / 8192 ) * 788 * 8 / (RATE * 1000) ))
      if [ "${EST}" -gt "${MAX_UPLOAD_S}" ]; then
        echo "==> skip ${PNAME} d=${D} K=${K} (upload ~${EST}s)"
        continue
      fi
    fi
    IPS=()
    for i in $(seq 0 $((K - 1))); do IPS+=("172.28.0.$((10 + i))"); done
    for MODE in "${MODES[@]}"; do
      echo "==> profile=${PNAME} mode=${MODE} d=${D} K=${K}"
      docker run -d --label flnet --name flnet-server --network "${NET}" --ip "${SERVER_IP}" \
        --cap-add NET_ADMIN --entrypoint bash -e BENCH_TARGET="${LABEL}" "${NETEM_ENV[@]}" \
        -v "${RES}:/opt/bench/results" "${IMAGE}" -c \
        "bash scripts/netem.sh server ${RATE} ${DELAY} ${IPS[*]} && \
         ./build/fl_net_round server ${KEYS}/k${K} ${CSV} ${PORT} ${K} ${MODE} ${D} ${ROUNDS} ${PNAME}" \
        >/dev/null
      for i in $(seq 0 $((K - 1))); do
        docker run -d --rm --label flnet --network "${NET}" --ip "${IPS[$i]}" \
          --cap-add NET_ADMIN --entrypoint bash -e OMP_NUM_THREADS="${CLIENT_THREADS}" \
          "${NETEM_ENV[@]}" "${CPU_ARGS[@]}" \
          -v "${RES}:/opt/bench/results" "${IMAGE}" -c \
          "bash scripts/netem.sh client ${RATE} ${DELAY} && \
           ./build/fl_net_round client ${KEYS}/k${K} ${SERVER_IP} ${PORT} ${i} ${MODE}" \
          >/dev/null
      done
      STATUS="$(docker wait flnet-server)"
      docker logs flnet-server 2>&1 | sed 's/^/    /'
      docker ps -aq --filter "label=flnet" | xargs -r docker rm -f >/dev/null 2>&1 || true
      [ "${STATUS}" = "0" ] || { echo "server failed (exit ${STATUS})"; exit 1; }
    done
  done
done

echo "==> done: ${CSV}"
