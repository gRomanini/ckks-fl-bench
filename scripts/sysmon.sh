#!/usr/bin/env bash
# Sample system metrics into a CSV until killed (started by run_bench.sh):
#   epoch, CPU utilization of the whole machine (%), CPU0 frequency (MHz),
#   CPU temperature (C) and, where vcgencmd exists, its throttling flags.
# Inside Docker, /proc/stat reflects the host and the temperature may be empty.
OUT="${1:?usage: sysmon.sh out.csv}"
INTERVAL="${SYSMON_INTERVAL:-1}"

echo "epoch,cpu_util_pct,freq_mhz,temp_c,throttled" > "${OUT}"

read_cpu() {
  awk '/^cpu /{ idle = $5 + $6; total = 0; for (i = 2; i <= NF; i++) total += $i; print total, idle }' /proc/stat
}

temp_c() {
  if command -v vcgencmd >/dev/null 2>&1; then
    vcgencmd measure_temp | sed -E 's/temp=([0-9.]+).*/\1/'
  elif [ -r /sys/class/thermal/thermal_zone0/temp ]; then
    awk '{ printf "%.1f", $1 / 1000 }' /sys/class/thermal/thermal_zone0/temp
  fi
}

freq_mhz() {
  local f=/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq
  [ -r "${f}" ] && awk '{ printf "%.0f", $1 / 1000 }' "${f}"
}

throttled() {
  command -v vcgencmd >/dev/null 2>&1 && vcgencmd get_throttled | cut -d= -f2
}

read -r t0 i0 < <(read_cpu)
while true; do
  sleep "${INTERVAL}"
  read -r t1 i1 < <(read_cpu)
  util="$(awk -v dt="$((t1 - t0))" -v di="$((i1 - i0))" \
    'BEGIN { if (dt > 0) printf "%.1f", 100 * (dt - di) / dt }')"
  echo "$(date +%s.%N),${util},$(freq_mhz),$(temp_c),$(throttled)" >> "${OUT}"
  t0="${t1}"; i0="${i1}"
done
