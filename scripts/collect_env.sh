#!/usr/bin/env bash
# Print the execution environment (hardware, OS, compiler, library versions).
echo "date: $(date -Iseconds)"
echo "target: ${BENCH_TARGET:-}"
echo "OMP_NUM_THREADS: ${OMP_NUM_THREADS:-<unset: all logical cores>}"
echo "BENCH_QUICK: ${BENCH_QUICK:-0}"
echo "--- uname"; uname -a
if [ -r /proc/device-tree/model ]; then
  echo "--- board"; tr -d '\0' < /proc/device-tree/model; echo
fi
echo "--- os"; ( . /etc/os-release 2>/dev/null && echo "${PRETTY_NAME}" ) || true
echo "--- cpu"
lscpu 2>/dev/null | grep -E 'Architecture|Model name|^CPU\(s\)|Thread\(s\)|Core\(s\)|Socket\(s\)|max MHz|min MHz' || true
echo "--- memory"; free -m 2>/dev/null || true
echo "--- governor"; cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor 2>/dev/null || echo "n/a"
echo "--- compiler"; ( c++ --version 2>/dev/null || g++ --version 2>/dev/null ) | head -1
echo "--- cmake"; cmake --version 2>/dev/null | head -1
echo "--- OpenFHE"
grep -h 'PACKAGE_VERSION "' /usr/local/lib/OpenFHE/OpenFHEConfigVersion.cmake 2>/dev/null | head -1 || echo "not found"
echo "--- SEAL"; ls -d /usr/local/include/SEAL-* 2>/dev/null || echo "not installed"
echo "--- GMP"
grep -h -E '#define __GNU_MP_VERSION(_MINOR|_PATCHLEVEL)? ' /usr/include/gmp.h /usr/include/*/gmp.h 2>/dev/null \
  | awk '{ printf "%s ", $3 }'; echo
if command -v vcgencmd >/dev/null 2>&1; then
  echo "--- vcgencmd"
  vcgencmd version
  vcgencmd get_throttled
  vcgencmd measure_temp
  vcgencmd measure_clock arm
fi
