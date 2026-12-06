#!/usr/bin/env python3
"""Builds the report's figures and LaTeX tables from the coordinator logs in results/raw/.

    sh scripts/collect_logs.sh        # produces results/raw/*.csv (+ environment.txt)
    python3 scripts/plot.py           # writes ../latex/figuras/*.pdf and ../latex/tables/*.tex

Everything plotted is measured by the coordinator (one CLOCK_MONOTONIC), never invented.
Palette: categorical slots 1-3 of the validated default (blue, orange, aqua), always paired with
a second encoding (hatch / marker / direct label) because the aqua contrast is below 3:1."""
import os
import statistics as st
import sys

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402
import numpy as np  # noqa: E402

sys.path.insert(0, os.path.dirname(__file__))
from analyze_logs import RAW, load, mean_std, runs  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
FIG = os.path.abspath(os.path.join(HERE, "..", "..", "latex", "figuras"))
TAB = os.path.abspath(os.path.join(HERE, "..", "..", "latex", "tables"))
os.makedirs(FIG, exist_ok=True)
os.makedirs(TAB, exist_ok=True)

BLUE, ORANGE, AQUA = "#2a78d6", "#eb6834", "#1baf7a"
INK, MUTED, GRID = "#0b0b0b", "#52514e", "#dcdcd8"
plt.rcParams.update({
    "font.family": "serif", "font.size": 7.5, "axes.labelsize": 7.5, "xtick.labelsize": 7, "ytick.labelsize": 7,
    "axes.edgecolor": MUTED, "axes.labelcolor": INK, "text.color": INK, "xtick.color": MUTED, "ytick.color": MUTED,
    "axes.spines.top": False, "axes.spines.right": False, "axes.linewidth": 0.6,
    "axes.grid": True, "grid.color": GRID, "grid.linewidth": 0.4, "axes.axisbelow": True,
    "pdf.fonttype": 42, "ps.fonttype": 42, "figure.dpi": 150, "savefig.bbox": "tight", "savefig.pad_inches": 0.02,
})
W = 3.45  # IEEE single-column width (in)


def save(fig, name):
    fig.savefig(os.path.join(FIG, name + ".pdf"))
    if os.environ.get("PLOT_PNG"):  # quick visual check without a PDF viewer
        fig.savefig(os.path.join(os.environ["PLOT_PNG"], name + ".png"), dpi=200)
    plt.close(fig)
    print("wrote", name + ".pdf")


def tex(s):
    return s.replace("_", r"\_")


def grants(prefix):
    return [x for r in runs(prefix) for x in r["grants"]]


def pct(xs, q):
    return float(np.percentile(xs, q))


def fig_barrier():
    ns = (1, 2, 4)
    per = {n: [st.median(r["barrier_us"]) for r in runs(f"barrier_N{n}")] for n in ns}
    fig, ax = plt.subplots(figsize=(W, 2.0))
    rng = np.random.default_rng(1)
    for i, n in enumerate(ns):
        ax.scatter(np.full(len(per[n]), n) * np.exp(rng.uniform(-0.05, 0.05, len(per[n]))), per[n], s=9,
                   facecolor="none", edgecolor=BLUE, linewidth=0.7, zorder=3)
    means = [mean_std(per[n])[0] for n in ns]
    sds = [mean_std(per[n])[1] for n in ns]
    ax.errorbar(ns, means, yerr=sds, color=BLUE, marker="o", ms=4, lw=1.3, capsize=2.5, zorder=4)
    for n, m in zip(ns, means):
        ax.annotate(f"{m:.1f}", (n, m), textcoords="offset points", xytext=(5, -9), fontsize=7, color=INK)
    ax.set_xscale("log", base=2)
    ax.set_yscale("log")
    ax.set_xticks(ns)
    ax.set_xticklabels([str(n) for n in ns])
    ax.set_xlabel("Nodes $N$")
    ax.set_ylabel("Barrier completion (µs)")
    ax.set_ylim(1, 60)
    save(fig, "fig_barrier_latency")


def fig_grant_latency():
    g = grants("contention_s3_N4")
    groups = [
        ("READ", [x["us"] for x in g if x["mode"] == "R"], BLUE, ""),
        ("WRITE\nno invalid.", [x["us"] for x in g if x["mode"] == "W" and x["inv"] == 0], ORANGE, "//"),
        ("WRITE\n$\\geq$1 invalid.", [x["us"] for x in g if x["mode"] == "W" and x["inv"] > 0], AQUA, "xx"),
    ]
    fig, ax = plt.subplots(figsize=(W, 2.1))
    bp = ax.boxplot([d for _, d, _, _ in groups], whis=(5, 95), showfliers=False, patch_artist=True, widths=0.55,
                    medianprops=dict(color=INK, lw=1.1), whiskerprops=dict(color=MUTED, lw=0.7), capprops=dict(color=MUTED, lw=0.7))
    for patch, (_, _, c, h) in zip(bp["boxes"], groups):
        patch.set_facecolor(c)
        patch.set_alpha(0.75)
        patch.set_hatch(h)
        patch.set_edgecolor(INK)
        patch.set_linewidth(0.6)
    ax.set_yscale("log")
    ax.set_xticks(range(1, 4))
    ax.set_xticklabels([f"{n}\n($n$={len(d)})" for n, d, _, _ in groups])
    ax.set_ylabel("Acquire→grant (µs)")
    ax.grid(axis="x", visible=False)
    save(fig, "fig_grant_latency")


def fig_invalidations():
    g = [x for x in grants("contention_s3_N4") if x["mode"] == "W"]
    cnt = [sum(1 for x in g if x["inv"] == k) / len(g) * 100 for k in range(4)]
    fig, ax = plt.subplots(figsize=(W, 1.8))
    ax.bar(range(4), cnt, color=BLUE, width=0.6, edgecolor=INK, linewidth=0.5)
    for k, v in enumerate(cnt):
        ax.text(k, v + 1.2, f"{v:.0f}%", ha="center", fontsize=7)
    ax.set_xticks(range(4))
    ax.set_xlabel("Invalidations sent per WRITE grant ($N{=}4$)")
    ax.set_ylabel("WRITE grants (%)")
    ax.set_ylim(0, max(cnt) + 12)
    ax.grid(axis="x", visible=False)
    save(fig, "fig_invalidations")


def fig_cache_hits():
    rows = []
    for label, prefix in (("3 nodes\nreaders/writer", "coherence_s1_N3"), ("4 nodes\ncontention", "contention_s3_N4")):
        g = grants(prefix)
        for m, name in (("R", "READ"), ("W", "WRITE")):
            sub = [x for x in g if x["mode"] == m]
            rows.append((f"{name}\n{label}", 100 * sum(x["data"] for x in sub) / len(sub), len(sub)))
    fig, ax = plt.subplots(figsize=(W, 2.2))
    xs = np.arange(len(rows))
    data = [r[1] for r in rows]
    ax.bar(xs, data, color=BLUE, width=0.62, edgecolor=INK, linewidth=0.5, label="page sent")
    ax.bar(xs, [100 - d for d in data], bottom=data, color=ORANGE, width=0.62, edgecolor=INK, linewidth=0.5,
           hatch="//", label="permission only (cache hit)")
    for x, d, (_, _, n) in zip(xs, data, rows):
        ax.text(x, 3, f"{d:.0f}%", ha="center", color="white", fontsize=7, fontweight="bold")
    ax.set_xticks(xs)
    ax.set_xticklabels([f"{r[0]}\n($n$={r[2]})" for r in rows], fontsize=6)
    ax.set_ylabel("Grants (%)")
    ax.set_ylim(0, 128)
    ax.set_yticks([0, 25, 50, 75, 100])
    ax.legend(loc="upper center", ncol=2, fontsize=6.5, frameon=False, handlelength=1.2, columnspacing=1.0)
    ax.grid(axis="x", visible=False)
    save(fig, "fig_cache_hits")


def table_measurements():
    lines = [r"\begin{tabular}{@{}lrrrr@{}}", r"\toprule",
             r"Scenario & Reps & Ops/run & Run (ms) & Median (\textmu s) \\", r"\midrule"]
    for label, prefix, kind in (("Barrier $N{=}1$", "barrier_N1", "b"), ("Barrier $N{=}2$", "barrier_N2", "b"),
                                ("Barrier $N{=}4$", "barrier_N4", "b"),
                                ("Readers/writer $N{=}3$", "coherence_s1_N3", "g"), ("Contention $N{=}4$", "contention_s3_N4", "g")):
        rs = runs(prefix)
        if kind == "b":
            ops = len(rs[0]["barrier_us"])
            med = st.median([x for r in rs for x in r["barrier_us"]])
        else:
            ops = len(rs[0]["grants"])
            med = st.median([x["us"] for r in rs for x in r["grants"]])
        m, s = mean_std([r["run_ms"] for r in rs])
        lines.append(f"{label} & {len(rs)} & {ops} & {m:.1f} $\\pm$ {s:.1f} & {med:.1f} \\\\")
    lines += [r"\bottomrule", r"\end{tabular}"]
    open(os.path.join(TAB, "measurements.tex"), "w").write("\n".join(lines) + "\n")
    print("wrote measurements.tex")


def table_trace():
    rows = load(os.path.join(RAW, "coherence_s1_N3_rep1.csv"))
    w0 = [i for i, r in enumerate(rows) if r["event"] == "grant" and r["d"]["mode"] == "W" and r["node"] == 0]
    gi = w0[1]  # node 0's second WRITE: the one that must invalidate the two readers' copies
    ai = max(i for i in range(gi) if rows[i]["event"] == "acquire" and rows[i]["node"] == 0 and rows[i]["req"] == rows[gi]["req"])
    start = ai
    back = [i for i in range(ai) if rows[i]["event"] == "release" and rows[i]["page"] == 0 and rows[i]["d"]["bytes"] == "0"][-2:]
    pi = next(i for i in range(gi, len(rows)) if rows[i]["event"] == "publish")
    sel = back + list(range(start, pi + 1))
    sel = [i for i in sel if rows[i]["page"] == 0]
    t0 = rows[ai]["t"]
    lines = [r"\begin{tabular}{@{}rrllp{6.3cm}@{}}", r"\toprule",
             r"Seq & $\Delta t$ (\textmu s) & Event & Node & Detail \\", r"\midrule"]
    for i in sel:
        r = rows[i]
        d = " ".join(f"{k}={v}" for k, v in r["d"].items())
        lines.append(f"{r['seq']} & {(r['t'] - t0) / 1e3:+.1f} & {tex(r['event'])} & {r['node']} & {tex(d)} \\\\")
    lines += [r"\bottomrule", r"\end{tabular}"]
    open(os.path.join(TAB, "trace.tex"), "w").write("\n".join(lines) + "\n")
    print("wrote trace.tex (", len(sel), "events )")


if __name__ == "__main__":
    if not os.path.isdir(RAW):
        sys.exit("no results/raw: run `sh scripts/collect_logs.sh` first")
    fig_barrier()
    fig_grant_latency()
    fig_invalidations()
    fig_cache_hits()
    table_measurements()
    table_trace()
