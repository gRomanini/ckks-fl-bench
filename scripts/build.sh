#!/usr/bin/env bash
# Configure and build the microbenchmark. Requires OpenFHE installed.
set -euo pipefail
cd "$(dirname "$0")/.."

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j "$(nproc)"
echo "==> binary: $(pwd)/build/ckks_microbench"
