#!/usr/bin/env bash
# One command: build, run the verification suite, run tiers S and M,
# and save the sample output.   Usage: bash scripts/run_baseline.sh
set -euo pipefail
cd "$(dirname "$0")/.."
make -s all
mkdir -p sample_output
echo "===== 1) verification suite ====="
./tests | tee sample_output/tests_output.txt
echo "===== 2) work table ====="
./serial --work-table | tee sample_output/work_table.txt
echo "===== 3) tier S, 16 members ====="
./serial --tier S --members 16 --seed 2026 --out out_S | tee sample_output/run_S_16members.txt
echo "===== 4) tier M, 1 member ====="
./serial --tier M --members 1 --seed 2026 --out out_M | tee sample_output/run_M_1member.txt
head -12 out_S/district_stats.csv > sample_output/district_stats_S_head.csv
head -21 out_S/hotspots.csv       > sample_output/hotspots_S_head.csv
cp out_S/checksums.csv sample_output/checksums_S.csv
echo "Done. Full outputs are in out_S/ and out_M/, short samples in sample_output/."
