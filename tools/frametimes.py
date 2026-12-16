#!/usr/bin/env python3
"""Per-phase frame-time statistics from the native runtime's frametimes CSV (DEV-ONLY).

The CSV (.cache/native/frametimes.csv, HP2_FRAMETIMES) has a header row; columns are looked up by name:
vblank,wall_s,game_s,drift_ms,phase,frame_ms,present_ms,ticks_lost,state_creates,hd_upload_ms,swap_ms,swaps

Usage: py -B -I tools/frametimes.py [csv] [--col frame_ms] [--from <wall_s>] [--to <wall_s>] [--label <text>]

For every phase (in order of first appearance) and for ALL rows: count, p50, p99, max of the chosen
column (default frame_ms, the interval between presents), the number of rows over 20 ms and over 33 ms,
and the sum of ticks_lost.
"""
import argparse
import csv
import math
import sys


def pct(sorted_vals, p):
    """Nearest-rank percentile of an ascending list."""
    return sorted_vals[min(len(sorted_vals), max(1, math.ceil(p * len(sorted_vals)))) - 1]


def report(name, vals, lost):
    if not vals:
        print(f"  {name:10} no rows")
        return
    s = sorted(vals)
    print(f"  {name:10} n={len(s):6}  p50={pct(s, 0.50):7.2f}  p99={pct(s, 0.99):8.2f}  max={s[-1]:8.2f} ms  "
          f">20ms={sum(1 for x in s if x > 20.0):5}  >33ms={sum(1 for x in s if x > 33.0):5}  lost={lost}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("csv", nargs="?", default=".cache/native/frametimes.csv")
    ap.add_argument("--col", default="frame_ms", help="column to analyse (default frame_ms)")
    ap.add_argument("--from", dest="t0", type=float, default=0.0, help="first wall_s")
    ap.add_argument("--to", dest="t1", type=float, default=float("inf"), help="last wall_s")
    ap.add_argument("--label", default="")
    a = ap.parse_args()
    phases = {}  # name -> ([values], lost)
    allv, alll = [], 0
    with open(a.csv, newline="") as f:
        rd = csv.DictReader(f)
        for need in (a.col, "phase", "wall_s"):
            if rd.fieldnames is None or need not in rd.fieldnames:
                sys.exit(f"column '{need}' not in header: {rd.fieldnames}")
        for row in rd:
            try:
                wall, v = float(row["wall_s"]), float(row[a.col])
                lost = int(float(row.get("ticks_lost") or 0))
            except ValueError:
                continue
            if not a.t0 <= wall <= a.t1:
                continue
            vals, tot = phases.setdefault(row["phase"], ([], 0))
            vals.append(v)
            phases[row["phase"]] = (vals, tot + lost)
            allv.append(v)
            alll += lost
    print(f"{a.label or a.csv}  [{a.col}]")
    for name, (vals, lost) in phases.items():
        report(name, vals, lost)
    report("ALL", allv, alll)


if __name__ == "__main__":
    main()
