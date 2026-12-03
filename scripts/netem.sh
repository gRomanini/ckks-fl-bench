#!/usr/bin/env bash
# Shape this container's egress on eth0 (needs CAP_NET_ADMIN and iproute2).
#   netem.sh client <rate_mbit> <delay_ms>
#   netem.sh server <rate_mbit> <delay_ms> <client_ip>...
# A client shapes its uplink; the server shapes one downlink per client, so
# clients do not share a bottleneck. Rate 0 means no shaping.
# NETEM_LOSS (percent) and NETEM_JITTER (ms) add random loss and delay variation.
set -euo pipefail
ROLE="$1"; RATE="$2"; DELAY="$3"; shift 3
DEV="${NETEM_DEV:-eth0}"

[ "${RATE}" = "0" ] && exit 0
EXTRA=""
[ -n "${NETEM_JITTER:-}" ] && [ "${NETEM_JITTER}" != "0" ] && EXTRA="${NETEM_JITTER}ms"
[ -n "${NETEM_LOSS:-}" ] && [ "${NETEM_LOSS}" != "0" ] && EXTRA="${EXTRA} loss ${NETEM_LOSS}%"

if [ "${ROLE}" = "client" ]; then
  # shellcheck disable=SC2086
  tc qdisc replace dev "${DEV}" root netem delay "${DELAY}ms" ${EXTRA} rate "${RATE}mbit"
else
  tc qdisc replace dev "${DEV}" root handle 1: htb
  i=10
  for ip in "$@"; do
    tc class add dev "${DEV}" parent 1: classid "1:${i}" htb rate "${RATE}mbit" ceil "${RATE}mbit" quantum 1514
    # shellcheck disable=SC2086
    tc qdisc add dev "${DEV}" parent "1:${i}" handle "${i}:" netem delay "${DELAY}ms" ${EXTRA}
    tc filter add dev "${DEV}" protocol ip parent 1: prio 1 u32 match ip dst "${ip}/32" flowid "1:${i}"
    i=$((i + 1))
  done
fi
