#!/usr/bin/env bash
# Further end-to-end runs that complement run_net.sh and run_net_variants.sh:
#   packet loss of 0.5%, 1% and 2% on the 20 and 5 Mbit/s profiles
#   clients limited to 5% of one CPU core, as a stand-in for slower hardware
# Runs on the host and needs Docker and the benchmark image (make docker-build).
set -euo pipefail
cd "$(dirname "$0")/.."

TS="$(date +%Y%m%d-%H%M%S)"
bash scripts/sysmon.sh "results/x86-docker-extra_sysmon_${TS}.csv" &
SYSMON=$!
trap 'kill ${SYSMON} 2>/dev/null || true' EXIT

echo "### slow clients (5% of one core)"
BENCH_TARGET=x86-docker-cpu005 CLIENT_CPUS=0.05 NET_CONFIGS="7850:5" bash scripts/run_net.sh

for LOSS in 0.5 1 2; do
  echo "### packet loss ${LOSS}%"
  BENCH_TARGET="x86-docker-loss${LOSS/./}" NETEM_LOSS="${LOSS}" NET_CONFIGS="7850:5" \
    NET_PROFILES="r20:20:10 r5:5:25" bash scripts/run_net.sh
done

echo "### extra done"
