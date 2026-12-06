"""Loader, invariant audit and metrics for the coordinator CSV logs in code/results/raw/.

Read-only with respect to code/results. All durations use the coordinator's CLOCK_MONOTONIC
column t_ns (one clock per run), so no duration mixes clocks of different processes.

Log semantics (from src/manager.c, src/page_dir.c):
  acquire      node_id = requester, request_id = its request, detail mode=R|W
  grant        node_id = grantee, detail ver (served version), data (1: 4096-byte page sent),
               writer/readers/pending = directory state after the grant
  invalidate   node_id = node whose copy is invalidated, request_id = the WRITE request that
               caused it, detail for = node that requested the WRITE
  inv_ack      node_id = acknowledging node, request_id = the WRITE request
  release      detail bytes = 0 (READ) or 4096 (WRITE); publish detail ver = new version
  barrier_arrive / barrier_release  detail id, gen
"""
import re
from pathlib import Path

import numpy as np
import pandas as pd

CODE = Path(__file__).resolve().parents[1]
RAW = CODE / "results" / "raw"
PAGE = 4096
HDR = 20  # fixed protocol header (include/proto.h, PROTO_HDR_LEN)
NAME = re.compile(r"(?P<scenario>barrier|coherence_s1|contention_s3)_N(?P<N>\d)_rep(?P<rep>\d+)\.csv$")

# Payload bytes per message, from include/proto.h. Used to derive traffic, because the log
# records events, not wire bytes. Each message is counted once (the log has one writer).
PAYLOAD = {"HELLO": 4, "HELLO_OK": 16, "ACQUIRE": 1, "GRANT": 9, "RELEASE_OK": 8,
           "INVALIDATE": 0, "INV_ACK": 0, "BARRIER": 8, "BARRIER_OK": 8, "BYE": 0}


def kv(detail):
    return dict(p.split("=", 1) for p in str(detail).split() if "=" in p)


def load(path):
    df = pd.read_csv(path, keep_default_na=False, dtype={"run_id": str})
    df["d"] = df["detail"].map(kv)
    m = NAME.search(Path(path).name).groupdict()
    df.attrs.update(scenario=m["scenario"], N=int(m["N"]), rep=int(m["rep"]), file=Path(path).name)
    return df


def runs(scenario=None, N=None):
    """All logs (optionally filtered), ordered by scenario, N, repetition."""
    out = [load(p) for p in RAW.glob("*_rep*.csv")]
    out = [r for r in out if (scenario is None or r.attrs["scenario"] == scenario) and (N is None or r.attrs["N"] == N)]
    return sorted(out, key=lambda r: (r.attrs["scenario"], r.attrs["N"], r.attrs["rep"]))


def audit(df):
    """Replays one coordinator log and returns a list of invariant violations (empty = pass).

    Checks: sequence +1 and monotonic time; SWMR per page (INV-1); every WRITE grant after the ACK
    (or BYE) of each invalidation it caused (INV-4); no duplicate ACK; served version equals the
    last published version (INV-2); a grant without data only when the node's copy has that
    version; publish increments the version by one (INV-3); every acquire granted exactly once;
    one barrier arrival per node and generation, release after all N arrivals."""
    N, bad = df.attrs["N"], []
    if not (df["seq"].diff().dropna() == 1).all():
        bad.append("sequence not strictly +1")
    if not df["t_ns"].is_monotonic_increasing:
        bad.append("time not monotonic")
    readers, writer, ver = {}, {}, {}          # per page
    copy = {}                                  # (node, page) -> version of a valid copy
    inv_open, gone, granted, pending_acq = set(), set(), set(), set()
    arrivals = {}
    for r in df.itertuples():
        ev, n, q, p, d = r.event, r.node_id, r.request_id, r.page_id, r.d
        if ev == "acquire":
            pending_acq.add((n, q))
        elif ev == "invalidate":                # key: (target, requesting writer, its request, page)
            inv_open.add((n, int(d["for"]), q, p))
        elif ev == "inv_ack":
            k = (n, int(d["for"]), q, p)
            if k not in inv_open:
                bad.append(f"seq {r.seq}: unexpected or duplicate ACK")
            inv_open.discard(k)
            copy.pop((n, p), None)
        elif ev == "bye":
            gone.add(n)
            for k in [k for k in copy if k[0] == n]:
                copy.pop(k)
        elif ev == "grant":
            mode, v, data = d["mode"], int(d["ver"]), int(d["data"])
            if (n, q) not in pending_acq or (n, q) in granted:
                bad.append(f"seq {r.seq}: grant without acquire or granted twice")
            pending_acq.discard((n, q))
            granted.add((n, q))
            if v != ver.get(p, 0):
                bad.append(f"seq {r.seq}: served version {v} != committed {ver.get(p, 0)}")
            if data == 0 and copy.get((n, p)) != v:
                bad.append(f"seq {r.seq}: grant without data but node copy is not version {v}")
            if writer.get(p) is not None:
                bad.append(f"seq {r.seq}: grant while node {writer[p]} writes page {p}")
            if mode == "W":
                if readers.get(p):
                    bad.append(f"seq {r.seq}: WRITE granted with active readers")
                if any(k[1:] == (n, q, p) and k[0] not in gone for k in inv_open):
                    bad.append(f"seq {r.seq}: WRITE granted before all ACKs")
                if any(k[1] == p and k[0] != n for k in copy):
                    bad.append(f"seq {r.seq}: WRITE granted while other valid copies exist")
                writer[p] = n
            else:
                readers.setdefault(p, set()).add(n)
            copy[(n, p)] = v
        elif ev == "release":
            if writer.get(p) == n:
                writer[p] = None
            else:
                readers.get(p, set()).discard(n)
        elif ev == "publish":
            v = int(d["ver"])
            if v != ver.get(p, 0) + 1:
                bad.append(f"seq {r.seq}: version jump on page {p}")
            ver[p] = v
            copy[(n, p)] = v                   # the writer keeps the copy it published
        elif ev == "barrier_arrive":
            key = (d["id"], d["gen"])
            if n in arrivals.setdefault(key, set()):
                bad.append(f"seq {r.seq}: duplicate barrier arrival")
            arrivals[key].add(n)
        elif ev == "barrier_release":
            if len(arrivals.get((d["id"], d["gen"]), ())) != N:
                bad.append(f"seq {r.seq}: barrier released before {N} arrivals")
    if pending_acq:
        bad.append(f"{len(pending_acq)} acquires never granted")
    if inv_open - {k for k in inv_open if k[0] in gone}:
        bad.append("invalidations never acknowledged by a live node")
    return bad


def grants(df):
    """One row per grant: mode, data flag, acquire->grant latency (us), invalidations caused."""
    acq = {(r.node_id, r.request_id): r.t_ns for r in df[df.event == "acquire"].itertuples()}
    # request ids are per node: an invalidation belongs to (requesting node `for`, request_id)
    inv = pd.Series([(int(d["for"]), q) for d, q in zip(df[df.event == "invalidate"].d,
                                                        df[df.event == "invalidate"].request_id)]).value_counts()
    g = df[df.event == "grant"]
    return pd.DataFrame({
        "node": g.node_id.values, "page": g.page_id.values,
        "mode": [d["mode"] for d in g.d], "data": [int(d["data"]) for d in g.d],
        "lat_us": [(t - acq[(n, q)]) / 1e3 for n, q, t in zip(g.node_id, g.request_id, g.t_ns)],
        "inv": [int(inv.get((n, q), 0)) if d["mode"] == "W" else 0 for n, q, d in zip(g.node_id, g.request_id, g.d)],
    })


def barriers(df):
    """Per barrier generation: first arrival->release (includes worker skew) and
    last arrival->release (coordinator processing only), in microseconds."""
    rows, first, last = [], {}, {}
    for r in df.itertuples():
        if r.event == "barrier_arrive":
            k = (r.d["id"], r.d["gen"])
            first.setdefault(k, r.t_ns)
            last[k] = r.t_ns
        elif r.event == "barrier_release":
            k = (r.d["id"], r.d["gen"])
            rows.append({"id": int(k[0]), "gen": int(k[1]), "first_us": (r.t_ns - first[k]) / 1e3,
                         "last_us": (r.t_ns - last[k]) / 1e3})
    return pd.DataFrame(rows)


def session_ms(df):
    t = df.set_index("event")["t_ns"]
    return (t["session_end"] - t["session_start"]) / 1e6, (t["session_end"] - t["listening"]) / 1e6


def traffic(df):
    """Messages and bytes of one run, derived from logged events and the payload sizes in
    include/proto.h. Header and payload bytes are reported separately; each page transmission
    is counted once."""
    N, ev = df.attrs["N"], df.event.value_counts()
    c = lambda e: int(ev.get(e, 0))  # noqa: E731
    g = df[df.event == "grant"]
    grants_data = sum(int(d["data"]) for d in g.d)
    rel = df[df.event == "release"]
    rel_w = sum(1 for d in rel.d if d["bytes"] == str(PAGE))
    msgs = {"HELLO": c("register"), "HELLO_OK": N, "ACQUIRE": c("acquire"), "GRANT": c("grant"),
            "RELEASE": c("release"), "RELEASE_OK": c("publish"), "INVALIDATE": c("invalidate"),
            "INV_ACK": c("inv_ack"), "BARRIER": c("barrier_arrive"), "BARRIER_OK": N * c("barrier_release"),
            "BYE": c("bye")}
    payload = sum(PAYLOAD.get(k, 0) * v for k, v in msgs.items()) + grants_data * PAGE + rel_w * PAGE
    total = sum(msgs.values())
    data_msgs = msgs["ACQUIRE"] + msgs["GRANT"] + msgs["RELEASE"] + msgs["RELEASE_OK"]
    return {"messages": total, "header_B": HDR * total, "payload_B": payload,
            "page_B": (grants_data + rel_w) * PAGE, "page_transfers": grants_data + rel_w,
            "grants_with_page": grants_data, "write_releases": rel_w,
            "invalidations": msgs["INVALIDATE"], "inv_acks": msgs["INV_ACK"],
            "acq_rel_msgs": data_msgs, "coherence_msgs": msgs["INVALIDATE"] + msgs["INV_ACK"],
            "barrier_msgs": msgs["BARRIER"] + msgs["BARRIER_OK"]}


def mean_sd(xs):
    xs = np.asarray(xs, float)
    return float(xs.mean()), float(xs.std(ddof=1)) if len(xs) > 1 else 0.0
