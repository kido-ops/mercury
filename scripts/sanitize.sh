#!/usr/bin/env bash
# Configure, build and test Mercury with AddressSanitizer + UndefinedBehaviorSanitizer.
#
# Usage: scripts/sanitize.sh [build-dir]
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$repo_root"

build_dir="${1:-build-san}"

cmake -S . -B "$build_dir" \
  -DCMAKE_BUILD_TYPE=Debug \
  -DMERCURY_BUILD_TESTS=ON \
  -DMERCURY_BUILD_BENCHMARKS=OFF \
  -DMERCURY_ENABLE_ASAN=ON \
  -DMERCURY_ENABLE_UBSAN=ON

cmake --build "$build_dir"

ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=1}" \
UBSAN_OPTIONS="${UBSAN_OPTIONS:-print_stacktrace=1:halt_on_error=1}" \
  ctest --test-dir "$build_dir" --output-on-failure
