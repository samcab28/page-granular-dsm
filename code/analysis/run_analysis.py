#!/usr/bin/env python3
"""Exploratory and confirmatory analysis of code/results. Writes CSV/JSON summaries to
code/analysis/out/ and prints a human-readable log (saved as out/analysis_output.txt).

    python3 code/analysis/run_analysis.py

Statistics: each run (repetition) gives one value per metric (e.g. its median latency); we report
mean and sample standard deviation over the runs, the run count n, and min-max. Pooled
percentiles over all operations are given only as descriptive context."""
import json
import sys
from pathlib import Path

import numpy as np
import pandas as pd

sys.path.insert(0, str(Path(__file__).resolve().parent))
import dsm_logs as L  # noqa: E402

OUT = Path(__file__).resolve().parent / "out"
OUT.mkdir(exist_ok=True)
log_lines = []


def say(*a):
    s = " ".join(str(x) for x in a)
    print(s)
    log_lines.append(s)


def stat(xs):
    m, s = L.mean_sd(xs)
    return {"mean": m, "sd": s, "n": len(xs), "min": float(np.min(xs)), "max": float(np.max(xs))}


def self_check_audit():
    """The audit must flag corrupted logs; otherwise a clean result means nothing."""
    base = L.runs("coherence_s1", 3)[0]
    assert L.audit(base) == [], "reference log should pass"
    # 1) move the second WRITE grant of node 0 before the ACKs it waits for
    g = base.index[(base.event == "grant") & (base.node_id == 0) & base.d.map(lambda d: d.get("mode") == "W")][1]
    a = base.index[base.event == "inv_ack"][0]
    order = list(base.index)
    order.remove(g)
    order.insert(order.index(a), g)
    bad = base.loc[order].reset_index(drop=True)
    bad["seq"] = range(1, len(bad) + 1)
    bad.attrs = dict(base.attrs)
    assert any("before all ACKs" in v for v in L.audit(bad)), "grant-before-ACK not detected"
    # 2) claim a cache hit (data=0) on the first READ grant, which had no valid copy
    bad2 = base.copy()
    bad2.attrs = dict(base.attrs)
    i = bad2.index[(bad2.event == "grant") & bad2.d.map(lambda d: d.get("mode") == "R")][0]
    bad2.at[i, "d"] = dict(bad2.at[i, "d"], data="0")
    assert any("without data" in v for v in L.audit(bad2)), "false cache hit not detected"
    # 3) duplicate an ACK
    j = base.index[base.event == "inv_ack"][0]
    bad3 = pd.concat([base.loc[:j], base.loc[[j]], base.loc[j + 1:]]).reset_index(drop=True)
    bad3["seq"] = range(1, len(bad3) + 1)
    bad3.attrs = dict(base.attrs)
    assert any("duplicate ACK" in v for v in L.audit(bad3)), "duplicate ACK not detected"
    say("audit self-check: 3 injected faults detected (grant before ACK, false cache hit, duplicate ACK)")


def main():
    rs = L.runs()
    # --- A1 inventory
    inv = pd.DataFrame([{**r.attrs, "rows": len(r), "run_id": r.run_id.iloc[0],
                         **{f"ev_{k}": v for k, v in r.event.value_counts().items()}} for r in rs]).fillna(0)
    inv.to_csv(OUT / "inventory.csv", index=False)
    say(f"logs: {len(rs)}; per scenario/N:", inv.groupby(["scenario", "N"]).size().to_dict())
    say("missing values in raw logs:", int(sum(r.drop(columns="d").isna().sum().sum() for r in rs)))

    # --- A2 invariant audit (all runs)
    self_check_audit()
    aud = pd.DataFrame([{"file": r.attrs["file"], "violations": len(v), "first": v[0] if v else ""}
                        for r in rs for v in [L.audit(r)]])
    aud.to_csv(OUT / "audit.csv", index=False)
    say(f"invariant audit: {int((aud.violations == 0).sum())}/{len(aud)} logs without violations")
    unacked = {r.attrs["file"]: int((r.event == "invalidate").sum() - (r.event == "inv_ack").sum()) for r in rs}
    say("invalidations without ACK (resolved by BYE):", {k: v for k, v in unacked.items() if v})

    summary = {}
    # --- A3 barrier completion
    rows = []
    for n in (1, 2, 4):
        b = [L.barriers(r) for r in L.runs("barrier", n)]
        first = [x.first_us.median() for x in b]
        last = [x.last_us.median() for x in b]
        pooled = pd.concat(b)
        sess = [L.session_ms(r)[0] for r in L.runs("barrier", n)]
        rows.append({"N": n, "runs": len(b), "gens_per_run": len(b[0]),
                     **{f"first_med_{k}": v for k, v in stat(first).items()},
                     **{f"last_med_{k}": v for k, v in stat(last).items()},
                     "first_p95_pooled": float(np.percentile(pooled.first_us, 95)),
                     **{f"session_ms_{k}": v for k, v in stat(sess).items()}})
    bar = pd.DataFrame(rows)
    bar.to_csv(OUT / "barrier_summary.csv", index=False)
    say("barrier (us, per-run median, mean+-sd over runs):")
    for _, x in bar.iterrows():
        say(f"  N={x.N}: first->release {x.first_med_mean:.1f}+-{x.first_med_sd:.1f} [{x.first_med_min:.1f},{x.first_med_max:.1f}]"
            f"  last->release {x.last_med_mean:.2f}+-{x.last_med_sd:.2f}  p95 pooled {x.first_p95_pooled:.1f}"
            f"  session {x.session_ms_mean:.1f}+-{x.session_ms_sd:.1f} ms")

    # --- A4 grant latency by class, A5 invalidations per WRITE, A7 cache hits
    rows = []
    for sc, n in (("barrier", 1), ("barrier", 2), ("barrier", 4), ("coherence_s1", 3), ("contention_s3", 4)):
        G = [L.grants(r) for r in L.runs(sc, n)]
        for cls, f in (("READ", lambda g: g[g["mode"] == "R"]),
                       ("WRITE, no inv.", lambda g: g[(g["mode"] == "W") & (g.inv == 0)]),
                       ("WRITE, >=1 inv.", lambda g: g[(g["mode"] == "W") & (g.inv > 0)])):
            sub = [f(g) for g in G]
            cnt = [len(s) for s in sub]
            if sum(cnt) == 0:
                continue
            meds = [s.lat_us.median() for s in sub if len(s)]
            pooled = pd.concat(sub)
            rows.append({"scenario": sc, "N": n, "class": cls, "runs": len(G), "per_run_count_mean": float(np.mean(cnt)),
                         "total": int(sum(cnt)), **{f"med_{k}": v for k, v in stat(meds).items()},
                         "pooled_p5": float(np.percentile(pooled.lat_us, 5)), "pooled_p95": float(np.percentile(pooled.lat_us, 95)),
                         "data_frac_pooled": float(pooled.data.mean()),
                         "inv_mean_pooled": float(pooled.inv.mean())})
    gs = pd.DataFrame(rows)
    gs.to_csv(OUT / "grant_summary.csv", index=False)
    say("grant latency acquire->grant (us; per-run median mean+-sd; data fraction):")
    for _, x in gs.iterrows():
        say(f"  {x.scenario} N={x.N} {x['class']}: n={x.total} ({x.per_run_count_mean:.1f}/run) "
            f"med {x.med_mean:.1f}+-{x.med_sd:.1f} [{x.med_min:.1f},{x.med_max:.1f}] p5-p95 {x.pooled_p5:.1f}-{x.pooled_p95:.1f} "
            f"data {x.data_frac_pooled:.3f} inv/grant {x.inv_mean_pooled:.2f}")

    W = pd.concat([L.grants(r) for r in L.runs("contention_s3", 4)])
    W = W[W["mode"] == "W"]
    hist = W.inv.value_counts().sort_index()
    per_run_mean_inv = [L.grants(r).query("mode == 'W'").inv.mean() for r in L.runs("contention_s3", 4)]
    summary["contention_inv_hist"] = {int(k): int(v) for k, v in hist.items()}
    summary["contention_inv_per_write"] = stat(per_run_mean_inv)
    say("contention invalidations per WRITE grant:", summary["contention_inv_hist"],
        "mean per run", {k: round(v, 3) for k, v in summary["contention_inv_per_write"].items()})

    # --- A6 traffic accounting (derived)
    rows = []
    for r in rs:
        rows.append({"scenario": r.attrs["scenario"], "N": r.attrs["N"], "rep": r.attrs["rep"], **L.traffic(r)})
    tr = pd.DataFrame(rows)
    tr.to_csv(OUT / "traffic_per_run.csv", index=False)
    trs = tr.drop(columns="rep").groupby(["scenario", "N"]).agg(["mean", "std"])
    trs.columns = ["_".join(c) for c in trs.columns]
    trs.to_csv(OUT / "traffic_summary.csv")
    say("traffic per run (mean, sd over 5 runs):")
    for (sc, n), x in trs.iterrows():
        say(f"  {sc} N={n}: msgs {x.messages_mean:.0f}+-{x.messages_std:.1f} header {x.header_B_mean / 1024:.1f} KiB"
            f" payload {x.payload_B_mean / 1024:.1f} KiB page transfers {x.page_transfers_mean:.1f}+-{x.page_transfers_std:.1f}"
            f" inval {x.invalidations_mean:.1f}+-{x.invalidations_std:.1f}  page share of bytes "
            f"{x.page_B_mean / (x.payload_B_mean + x.header_B_mean):.3f}")

    # --- A10 s1: cost of a WRITE that invalidates two copies vs a WRITE without invalidations
    s1 = [L.grants(r) for r in L.runs("coherence_s1", 3)]
    w_inv = [float(g[(g["mode"] == "W") & (g.inv == 2)].lat_us.iloc[0]) for g in s1]
    w_no = [float(g[(g["mode"] == "W") & (g.inv == 0)].lat_us.iloc[0]) for g in s1]
    summary["s1_write_2inv_us"] = stat(w_inv)
    summary["s1_write_0inv_us"] = stat(w_no)
    summary["s1_write_2inv_values"] = w_inv
    summary["s1_write_0inv_values"] = w_no
    say(f"s1 WRITE with 2 invalidations: {np.round(w_inv, 1).tolist()} us; WRITE without: {np.round(w_no, 1).tolist()} us")

    # --- A8 READ->WRITE transition in every s1 run: ACK-to-grant ordering
    tr_rows = []
    for r in L.runs("coherence_s1", 3):
        gi = r.index[(r.event == "grant") & (r.node_id == 0) & r.d.map(lambda d: d.get("mode") == "W")][1]
        q = r.at[gi, "request_id"]
        acks = r[(r.event == "inv_ack") & (r.request_id == q)]
        invs = r[(r.event == "invalidate") & (r.request_id == q)]
        acq = r[(r.event == "acquire") & (r.node_id == 0) & (r.request_id == q)]
        tr_rows.append({"rep": r.attrs["rep"], "acq_seq": int(acq.seq.iloc[0]), "grant_seq": int(r.at[gi, "seq"]),
                        "inv_seqs": invs.seq.tolist(), "ack_seqs": acks.seq.tolist(),
                        "grant_after_all_acks": bool(r.at[gi, "seq"] > acks.seq.max()),
                        "inv_to_ack_us": ((acks.t_ns.values - invs.t_ns.values) / 1e3).round(1).tolist(),
                        "last_ack_to_grant_us": round((r.at[gi, "t_ns"] - acks.t_ns.max()) / 1e3, 1),
                        "acq_to_grant_us": round((r.at[gi, "t_ns"] - acq.t_ns.iloc[0]) / 1e3, 1)})
    pd.DataFrame(tr_rows).to_csv(OUT / "s1_transition.csv", index=False)
    say("s1 READ->WRITE transitions:", [(x["rep"], x["grant_after_all_acks"], x["last_ack_to_grant_us"]) for x in tr_rows])

    # --- A9 run time variability and timestamp resolution
    for sc, n in (("coherence_s1", 3), ("contention_s3", 4)):
        summary[f"session_ms_{sc}_N{n}"] = stat([L.session_ms(r)[0] for r in L.runs(sc, n)])
    say("session time (ms):", {k: round(v["mean"], 2) for k, v in summary.items() if k.startswith("session_ms")})
    allt = np.concatenate([r.t_ns.values for r in rs])
    summary["t_ns_multiple_of_1000_frac"] = float((allt % 1000 == 0).mean())
    say(f"fraction of t_ns that are whole microseconds: {summary['t_ns_multiple_of_1000_frac']:.4f} (ns-resolution clock)")

    # --- other files in results/
    other = sorted(p.name for p in L.CODE.joinpath("results").iterdir() if p.is_file())
    say("other files in results/:", other)

    (OUT / "summary.json").write_text(json.dumps(summary, indent=2))
    (OUT / "analysis_output.txt").write_text("\n".join(log_lines) + "\n")


if __name__ == "__main__":
    main()
