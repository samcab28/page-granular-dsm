"""Parses coordinator CSV logs (results/raw/*.csv) into per-operation measurements.
Time base: the coordinator's CLOCK_MONOTONIC (t_ns); durations never mix clocks of different machines."""
import csv
import glob
import os
import re
import statistics as st
from collections import defaultdict

RAW = os.path.join(os.path.dirname(__file__), "..", "results", "raw")


def kv(detail):
    return dict(p.split("=", 1) for p in detail.split() if "=" in p)


def load(path):
    with open(path, newline="") as f:
        return [dict(r, seq=int(r["seq"]), t=int(r["t_ns"]), node=int(r["node_id"]),
                     req=int(r["request_id"]), page=int(r["page_id"]), d=kv(r["detail"]))
                for r in csv.DictReader(f)]


def analyze(rows):
    """Returns dict with grants (list), barriers (list of us), counters."""
    acq, inv_for = {}, defaultdict(int)
    out = {"grants": [], "barrier_us": [], "n": defaultdict(int)}
    first_arrive, t0, t1 = {}, None, rows[-1]["t"]
    for r in rows:
        ev = r["event"]
        out["n"][ev] += 1
        if ev == "session_start":
            t0 = r["t"]
        elif ev == "acquire":
            acq[(r["node"], r["req"])] = r["t"]
        elif ev == "invalidate":
            inv_for[(int(r["d"]["for"]), r["req"])] += 1
        elif ev == "grant":
            k = (r["node"], r["req"])
            out["grants"].append({
                "mode": r["d"]["mode"], "data": int(r["d"]["data"]), "us": (r["t"] - acq[k]) / 1e3,
                "inv": inv_for.get(k, 0)})
        elif ev == "barrier_arrive":
            first_arrive.setdefault((r["d"]["id"], r["d"]["gen"]), r["t"])
        elif ev == "barrier_release":
            out["barrier_us"].append((r["t"] - first_arrive[(r["d"]["id"], r["d"]["gen"])]) / 1e3)
    out["run_ms"] = (t1 - t0) / 1e6 if t0 else float("nan")
    return out


def runs(prefix):
    """Analyses of every repetition of a scenario, ordered by repetition."""
    files = sorted(glob.glob(os.path.join(RAW, prefix + "_rep*.csv")), key=lambda p: int(re.search(r"rep(\d+)", p).group(1)))
    return [analyze(load(p)) for p in files]


def mean_std(xs):
    return (st.mean(xs), st.stdev(xs) if len(xs) > 1 else 0.0)


if __name__ == "__main__":
    for n in (1, 2, 4):
        rs = runs(f"barrier_N{n}")
        meds = [st.median(r["barrier_us"]) for r in rs]
        print(f"barrier N={n}: reps={len(rs)} gens/run={len(rs[0]['barrier_us'])} median-of-medians={mean_std(meds)}")
    for name in ("coherence_s1_N3", "contention_s3_N4"):
        rs = runs(name)
        g = [x for r in rs for x in r["grants"]]
        print(name, "reps", len(rs), "grants", len(g), "run_ms", mean_std([r["run_ms"] for r in rs]))
        for m in "RW":
            for hasinv in (0, 1):
                xs = [x["us"] for x in g if x["mode"] == m and (x["inv"] > 0) == bool(hasinv)]
                if xs: print(f"  mode={m} inv>0={hasinv} n={len(xs)} median={st.median(xs):.0f}us p95={sorted(xs)[int(.95*len(xs))]:.0f}us")
        print("  data fraction R/W:", {m: round(sum(x['data'] for x in g if x['mode'] == m) / max(1, sum(1 for x in g if x['mode'] == m)), 3) for m in "RW"})
        print("  inv per W grant:", mean_std([x["inv"] for x in g if x["mode"] == "W"]))
