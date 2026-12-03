#!/usr/bin/env bash
# Build and run the benchmark under emulated ARM64 (QEMU + buildx).
# Timing measured here is NOT representative of real hardware; use only the
# portable metrics (RAM, sizes, communication). See docker/README.md.
set -euo pipefail
cd "$(dirname "$0")/.."

IMAGE="${IMAGE:-ckks-microbench-arm64}"
BUILDER="${BUILDER:-ckks-arm-builder}"

echo "==> registering ARM64 binfmt (qemu)"
docker run --privileged --rm tonistiigi/binfmt --install arm64 >/dev/null

if ! docker buildx inspect "${BUILDER}" >/dev/null 2>&1; then
  echo "==> creating buildx builder ${BUILDER}"
  docker buildx create --name "${BUILDER}" --use >/dev/null
else
  docker buildx use "${BUILDER}"
fi

echo "==> building arm64 image (slow under emulation; OpenFHE compiles from source)"
docker buildx build --platform linux/arm64 -f docker/Dockerfile \
  -t "${IMAGE}" --load .

mkdir -p results
echo "==> running benchmark under emulated arm64"
docker run --rm --platform linux/arm64 -e BENCH_TARGET=qemu-arm64 \
  -v "$(pwd)/results:/opt/bench/results" "${IMAGE}"

echo "==> done. CSVs labeled BENCH_TARGET=qemu-arm64 in results/"
