#!/usr/bin/env python3
"""Self-test statistics for one run (tools/selftest.ps1 calls it with `python -B -I`).

Reads frametimes.csv (HP2_FRAMETIMES=1: vblank,wall_s,game_s,drift_ms,phase,frame_ms,present_ms,ticks_lost,...)
and the stutter log (STALL / LONGSTALL lines, PHASE lines) and prints ONE JSON line:
  {"phases": {name: {n,p50,p99,max,ticksLost}}, "stall": {phase: n}, "longstall": {phase: n}}
Frames before --from-game (game seconds; the turbo boot) are ignored: their frame_ms is not real time.
A STALL belongs to the phase of the first PHASE line stamped at or after it (a PHASE line closes its phase).
"""
import argparse
import json
import re
import sys


def pct(v, p):
    return v[min(len(v) - 1, int(len(v) * p))]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("csv")
    ap.add_argument("stutter")
    ap.add_argument("--from-game", type=float, default=0.0)
    a = ap.parse_args()
    ph = {}
    with open(a.csv) as f:
        next(f)
        for line in f:
            c = line.strip().split(",")
            if len(c) < 8 or float(c[2]) < a.from_game:
                continue
            d = ph.setdefault(c[4], {"ft": [], "lost": 0})
            d["ft"].append(float(c[5]))
            d["lost"] += int(c[7])
    out = {"phases": {}, "stall": {}, "longstall": {}}
    for k, d in ph.items():
        v = sorted(d["ft"])
        out["phases"][k] = {"n": len(v), "p50": pct(v, 0.5), "p99": pct(v, 0.99), "max": v[-1], "ticksLost": d["lost"]}
    ev = []  # (time, kind) and (time, 'P', name)
    with open(a.stutter, errors="replace") as f:
        for line in f:
            m = re.match(r"\s*([\d.]+)s (STALL|LONGSTALL|PHASE) (\w+)?", line)
            if m:
                ev.append((float(m.group(1)), m.group(2), m.group(3)))
    phases = [(t, n) for t, k, n in ev if k == "PHASE"]
    for t, k, _ in ev:
        if k == "PHASE":
            continue
        name = next((n for pt, n in phases if pt >= t), "MidRace")
        out["stall"][name] = out["stall"].get(name, 0) + 1
        if k == "LONGSTALL":
            out["longstall"][name] = out["longstall"].get(name, 0) + 1
    # (LONGSTALL lines are counted in both: the STALL count is every line, LONGSTALL the subset)
    # mean per-second cost (ms per refresh / % of a core) over the race, from the first PHASE RaceStart line on
    cost = {"game": [], "vu1": [], "gsSetup": [], "gsBusy": [], "gpu": [], "cpuGame": [], "cpuGs": [], "cpuProc": []}
    t0 = next((t for t, n in phases if n == "RaceStart"), None)
    if t0 is not None:
        with open(a.stutter, errors="replace") as f:
            on = False
            for line in f:
                m = re.match(r"\s*([\d.]+)s frames \d+,", line)
                if m:
                    on = float(m.group(1)) > t0
                    if on:
                        for k, rx in (("game", r"game code ([\d.]+)"), ("vu1", r"VU1 ([\d.]+)"), ("gsSetup", r"GS set-up ([\d.]+)"),
                                      ("gsBusy", r"GS busy (\d+)%"), ("gpu", r"GPU frame ([\d.]+)")):
                            mm = re.search(rx, line)
                            if mm:
                                cost[k].append(float(mm.group(1)))
                elif on and "CPU per thread" in line:
                    for k, rx in (("cpuGame", r"game (\d+)%"), ("cpuGs", r"gs (\d+)%"), ("cpuProc", r"process (\d+)%")):
                        mm = re.search(rx, line)
                        if mm:
                            cost[k].append(float(mm.group(1)))
    out["cost"] = {k: round(sum(v) / len(v), 2) for k, v in cost.items() if v}
    out["cost"]["seconds"] = len(cost["game"])
    print(json.dumps(out))


if __name__ == "__main__":
    sys.exit(main())
