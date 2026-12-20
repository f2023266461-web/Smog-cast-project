#!/usr/bin/env python3
"""
compare.py - compare two SmogCast output folders (reference vs test).

Tolerance policy (see 01_Problem_Analysis, acceptance criterion AC4):
- means / population-weighted exposure / checksums : relative difference <= 1e-9
    (sums of up to 5.8 million doubles; worst-case reordering error ~ n * 1.1e-16 = 6e-10)
- max values and hotspot values                    : relative difference <= 1e-12
- threshold counts (cells > 150, > 250)            : must match exactly; a mismatch is
    accepted ONLY if it is explained by borderline cells (|C - T| <= 1e-9 * T),
    and it is always reported, never hidden.
- hotspot ranks                                    : same cells in the same order, except
    where two values are equal within 1e-12 (rank swap is reported).
Usage: python3 tools/compare.py REF_DIR TEST_DIR
Exit code 0 = PASS, 1 = FAIL.  Uses only the Python standard library.
"""
import csv
import sys

REL_SUM, REL_MAX = 1e-9, 1e-12


def rel(a, b):
    a, b = float(a), float(b)
    return abs(a - b) / max(abs(a), abs(b), 1e-300)


def load(path):
    with open(path, newline="") as f:
        return list(csv.DictReader(f))


def main(ref, test):
    fails, notes = 0, []

    r, t = load(f"{ref}/district_stats.csv"), load(f"{test}/district_stats.csv")
    if len(r) != len(t):
        print(f"FAIL district_stats: {len(r)} vs {len(t)} rows"); return 1
    worst = {"mean": 0.0, "max": 0.0, "pop_weighted_exposure": 0.0}
    for a, b in zip(r, t):
        key = (a["member"], a["hour"], a["district"])
        if key != (b["member"], b["hour"], b["district"]):
            print("FAIL district_stats row order differs at", key); return 1
        for col, tol in (("mean", REL_SUM), ("pop_weighted_exposure", REL_SUM), ("max", REL_MAX)):
            d = rel(a[col], b[col]); worst[col] = max(worst[col], d)
            if d > tol:
                fails += 1; notes.append(f"{key} {col}: {a[col]} vs {b[col]} (rel {d:.2e})")
        for col in ("cells_gt150", "cells_gt250"):
            if a[col] != b[col]:
                notes.append(f"{key} {col}: {a[col]} vs {b[col]}  -> THRESHOLD FLIP, check borderline cells")
                fails += 1
    print("district_stats : worst relative differences " +
          ", ".join(f"{k}={v:.2e}" for k, v in worst.items()))

    r, t = load(f"{ref}/hotspots.csv"), load(f"{test}/hotspots.csv")
    swaps = 0
    for a, b in zip(r, t):
        if (a["row_iy"], a["col_ix"]) != (b["row_iy"], b["col_ix"]):
            if rel(a["value"], b["value"]) <= REL_MAX:
                swaps += 1
            else:
                fails += 1; notes.append(f"hotspot m{a['member']} h{a['hour']} rank {a['rank']} differs")
    print(f"hotspots       : {len(r)} rows, {swaps} tie swaps")

    r, t = load(f"{ref}/checksums.csv"), load(f"{test}/checksums.csv")
    worst = max(rel(a["final_field_sum"], b["final_field_sum"]) for a, b in zip(r, t))
    print(f"checksums      : worst relative difference {worst:.2e}")
    if worst > REL_SUM:
        fails += 1

    for n in notes[:20]:
        print("  ", n)
    print("RESULT:", "PASS" if fails == 0 else f"FAIL ({fails} problems)")
    return 0 if fails == 0 else 1


if __name__ == "__main__":
    if len(sys.argv) != 3:
        print(__doc__); sys.exit(2)
    sys.exit(main(sys.argv[1], sys.argv[2]))
