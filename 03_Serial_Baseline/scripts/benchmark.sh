#!/usr/bin/env bash
# =====================================================================
# benchmark.sh - baseline timing methodology for Phase 1 (A1.3 / A1.4)
#  * same binary (-O2 -std=c++17), same inputs, same seed every run
#  * 1 warm-up run (discarded), then R timed repetitions
#  * reports MIN (best estimate of pure cost) and MEDIAN (typical run)
#  * records platform + compiler so the numbers can be reproduced
# Usage: bash scripts/benchmark.sh            (S: 16 members x 5 reps, M: 2 members x 3 reps)
# =====================================================================
set -euo pipefail
cd "$(dirname "$0")/.."
make -s serial bandwidth
mkdir -p results
HOST=$(hostname | sed 's/[^A-Za-z0-9_-]/_/g')
CSV=results/benchmark_${HOST}.csv
INFO=results/platform_${HOST}.txt

{
  echo "Date      : $(date)"
  echo "OS        : $(uname -srm)"
  echo "Compiler  : $(${CXX:-g++} --version | head -1)"
  echo "Flags     : -O2 -std=c++17 -Wall -Wextra"
  if command -v lscpu >/dev/null; then
    lscpu | grep -E "Model name|^CPU\(s\)|Thread\(s\)|Core\(s\)|Socket|L1d|L2|L3|max MHz" || true
  fi
  if command -v free >/dev/null; then free -h | head -2; fi
  ./bandwidth
} > "$INFO"
cat "$INFO"

echo "tier,members,hours,rep,total_s,setup_s,inputs_s,boundary_s,stencil_s,reduce_s,output_s,ns_per_update,checksum" > "$CSV"

run_case() {
  local tier=$1 members=$2 reps=$3 hours=${4:-48}
  echo ">> tier $tier, $members members, $hours h: warm-up run (not recorded)"
  ./serial --tier "$tier" --members "$members" --hours "$hours" --quiet --out results/out_bench >/dev/null
  for rep in $(seq 1 "$reps"); do
    line=$(./serial --tier "$tier" --members "$members" --hours "$hours" --quiet --out results/out_bench | grep '^RESULT')
    get() { echo "$line" | tr ' ' '\n' | grep "^$1=" | cut -d= -f2; }
    echo "$tier,$members,$hours,$rep,$(get total_s),$(get setup_s),$(get inputs_s),$(get boundary_s),$(get stencil_s),$(get reduce_s),$(get output_s),$(get ns_per_update),$(get checksum)" >> "$CSV"
    echo "   rep $rep: total $(get total_s) s, stencil $(get stencil_s) s, $(get ns_per_update) ns/update"
  done
}

run_case S 16 5          # full 48 h product, 16 members
run_case M 2 3           # full 48 h, 2 members (time per member x 16 = full product)
run_case L 1 3 3         # 3 simulated hours only: measures ns/update when data no longer fit in cache

echo
echo "Summary (min / median / max of TOTAL seconds, min ns per cell update):"
for t in S M L; do
  grep "^$t," "$CSV" | cut -d, -f5 | sort -g > /tmp/sc_tot.txt
  n=$(wc -l < /tmp/sc_tot.txt)
  min=$(head -1 /tmp/sc_tot.txt); max=$(tail -1 /tmp/sc_tot.txt)
  med=$(sed -n "$(( (n + 1) / 2 ))p" /tmp/sc_tot.txt)
  ns=$(grep "^$t," "$CSV" | cut -d, -f12 | sort -g | head -1)
  echo "  tier $t : min $min  median $med  max $max   (n=$n)   best ns/update $ns"
done
echo
echo "Raw data   : $CSV"
echo "Platform   : $INFO"
echo "Checksums must be identical across repetitions (determinism)."
if command -v gprof >/dev/null; then
  echo; echo ">> gprof profile of tier M (1 member)"; make -s profile >/dev/null && echo "   profile/gprof_M_1member.txt"
fi
if command -v python3 >/dev/null; then
  python3 tools/make_report04.py "$CSV" "$INFO" profile/gprof_M_1member.txt results/04_Baseline_Performance
  echo "Open results/04_Baseline_Performance.html in a browser -> Print -> Save as PDF"
else
  echo "python3 not found: install it (sudo apt install python3) to generate the 04 report."
fi
