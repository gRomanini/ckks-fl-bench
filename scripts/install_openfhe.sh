#!/usr/bin/env bash
# Build and install a pinned OpenFHE release. Idempotent.
# Usage: ./scripts/install_openfhe.sh [PREFIX]   (default PREFIX=/usr/local)
set -euo pipefail

OPENFHE_TAG="${OPENFHE_TAG:-v1.1.4}"
PREFIX="${1:-/usr/local}"
SRC="${OPENFHE_SRC:-/tmp/openfhe-development}"
JOBS="${JOBS:-$(nproc)}"

echo "==> OpenFHE ${OPENFHE_TAG} -> ${PREFIX} (jobs=${JOBS})"

if [ ! -d "${SRC}/.git" ]; then
  git clone --depth 1 --branch "${OPENFHE_TAG}" \
    https://github.com/openfheorg/openfhe-development.git "${SRC}"
fi

cmake -S "${SRC}" -B "${SRC}/build" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX="${PREFIX}" \
  -DBUILD_UNITTESTS=OFF \
  -DBUILD_EXAMPLES=OFF \
  -DBUILD_BENCHMARKS=OFF

cmake --build "${SRC}/build" -j "${JOBS}"
cmake --install "${SRC}/build"
ldconfig 2>/dev/null || true
echo "==> OpenFHE installed."
