#!/usr/bin/env bash
# Check (default) or apply (--fix) clang-format over Mercury's C++ sources.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$repo_root"

clang_format="${CLANG_FORMAT:-clang-format}"

mode="check"
if [[ "${1:-}" == "--fix" ]]; then
  mode="fix"
fi

mapfile -d '' files < <(find backend \( -name '*.cpp' -o -name '*.hpp' \) -print0)

if [[ ${#files[@]} -eq 0 ]]; then
  echo "No C++ sources found."
  exit 0
fi

if [[ "$mode" == "fix" ]]; then
  "$clang_format" -i "${files[@]}"
  echo "Formatted ${#files[@]} file(s)."
else
  "$clang_format" --dry-run --Werror "${files[@]}"
  echo "Formatting OK (${#files[@]} file(s))."
fi
