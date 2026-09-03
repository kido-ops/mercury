#!/usr/bin/env bash
# Run clang-tidy over Mercury's C++ sources using a compilation database.
#
# Usage: scripts/lint.sh [build-dir]
# If the build directory has no compile_commands.json it is configured first
# (tests on, benchmarks off).
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$repo_root"

clang_tidy="${CLANG_TIDY:-clang-tidy}"
build_dir="${1:-build}"

if [[ ! -f "$build_dir/compile_commands.json" ]]; then
  echo "Configuring $build_dir for a compilation database..."
  cmake -S . -B "$build_dir" \
    -DMERCURY_BUILD_TESTS=ON \
    -DMERCURY_BUILD_BENCHMARKS=OFF >/dev/null
fi

mapfile -d '' files < <(find backend \( -name '*.cpp' -o -name '*.hpp' \) -print0)

"$clang_tidy" -p "$build_dir" "${files[@]}"
echo "clang-tidy OK (${#files[@]} file(s))."
