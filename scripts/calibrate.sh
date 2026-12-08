#!/usr/bin/env bash
# Median stylized facts over several seeds, in parallel.
#   scripts/calibrate.sh [steps] [name=value ...]
set -euo pipefail
BIN="$(dirname "$0")/../build/backend/sim/mercury_stylized_facts"
STEPS="${1:-1170000}"; shift || true
TMP="$(mktemp -d)"
for seed in 1 2 3 4 5 6 7 8; do "$BIN" "$STEPS" "$seed" "$@" > "$TMP/$seed.json" 2>/dev/null & done
wait
python3 - "$TMP" <<'PY'
import json, sys, glob, statistics as st
rs=[json.load(open(f)) for f in glob.glob(sys.argv[1]+'/*.json')]
def med(k): return st.median(r[k] for r in rs)
def medf(f): return st.median(f(r) for r in rs)
print(f"kurt {med('excess_kurtosis'):6.2f} | tail {med('tail_exponent'):5.2f} | acf1 {medf(lambda r:r['return_acf'][0]):+.3f} "
      f"| |r|acf1 {medf(lambda r:r['abs_acf'][0]):+.3f} |r|acf~60 {medf(lambda r:r['abs_acf'][-8]):+.3f} "
      f"| sign gamma {med('sign_acf_gamma'):.2f} | impact delta {med('impact_delta'):.2f} "
      f"| seeds kurt {sorted(round(r['excess_kurtosis'],1) for r in rs)} acf1 {sorted(round(r['return_acf'][0],2) for r in rs)} delta {sorted(round(r['impact_delta'],2) for r in rs)}")
PY
rm -rf "$TMP"
