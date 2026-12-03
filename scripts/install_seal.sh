#!/usr/bin/env bash
# Build and install a pinned Microsoft SEAL release. Idempotent.
# Usage: ./scripts/install_seal.sh [PREFIX]   (default PREFIX=/usr/local)
set -euo pipefail

SEAL_TAG="${SEAL_TAG:-v4.1.1}"
PREFIX="${1:-/usr/local}"
SRC="${SEAL_SRC:-/tmp/seal-src}"
JOBS="${JOBS:-$(nproc)}"

echo "==> SEAL ${SEAL_TAG} -> ${PREFIX} (jobs=${JOBS})"

if [ ! -d "${SRC}/.git" ]; then
  git clone --depth 1 --branch "${SEAL_TAG}" \
    https://github.com/microsoft/SEAL.git "${SRC}"
fi

cmake -S "${SRC}" -B "${SRC}/build" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX="${PREFIX}" \
  -DSEAL_BUILD_DEPS=ON \
  -DSEAL_USE_INTEL_HEXL=OFF \
  -DSEAL_BUILD_EXAMPLES=OFF \
  -DSEAL_BUILD_TESTS=OFF \
  -DSEAL_BUILD_BENCH=OFF

cmake --build "${SRC}/build" -j "${JOBS}"
cmake --install "${SRC}/build"
ldconfig 2>/dev/null || true
echo "==> SEAL installed."
