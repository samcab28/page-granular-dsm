#!/usr/bin/env python3
"""Builds the report's figures (vector PDF) and booktabs tables from code/results/raw only.

    python code/figures/generate_figures.py

Writes  latex/figures/fig_barrier_time.pdf, latex/figures/fig_grant_latency.pdf,
        latex/tables/tab_scenarios.tex, latex/tables/tab_traffic.tex, latex/tables/tab_trace.tex
Parsing, the invariant audit and the metrics live in code/analysis/dsm_logs.py (shared with
code/analysis/run_analysis.py). No randomness is used; PDFs carry no creation date, so reruns
are byte-identical with the pinned package versions."""
import sys
from pathlib import Path

import matplotlib
import matplotlib.ticker

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402
import numpy as np  # noqa: E402
import pandas as pd  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]          # proyecto-3/
sys.path.insert(0, str(ROOT / "code" / "analysis"))
import dsm_logs as L  # noqa: E402

FIG, TAB = ROOT / "latex" / "figures", ROOT / "latex" / "tables"
BLUE, ORANGE = "#2a78d6", "#eb6834"                 # validated categorical slots 1-2 (CVD-safe pair)
INK, MUTED, GRID = "#0b0b0b", "#52514e", "#dcdcd8"
W = 3.5                                             # IEEE single column (in)
plt.rcParams.update({
    "font.family": "serif", "font.serif": ["Times New Roman", "Nimbus Roman", "STIXGeneral", "DejaVu Serif"],
    "mathtext.fontset": "stix", "font.size": 8, "axes.labelsize": 8, "xtick.labelsize": 7, "ytick.labelsize": 7,
    "legend.fontsize": 7, "axes.edgecolor": MUTED, "axes.labelcolor": INK, "text.color": INK,
    "xtick.color": MUTED, "ytick.color": MUTED, "axes.spines.top": False, "axes.spines.right": False,
    "axes.linewidth": 0.6, "axes.grid": True, "grid.color": GRID, "grid.linewidth": 0.4, "axes.axisbelow": True,
    "pdf.fonttype": 42, "savefig.bbox": "tight", "savefig.pad_inches": 0.02,
})


def save(fig, name):
    fig.savefig(FIG / f"{name}.pdf", metadata={"CreationDate": None, "ModDate": None})
    plt.close(fig)
    print("wrote", f"latex/figures/{name}.pdf")


def fig_barrier_time():
    """Per-run median barrier time; first arrival->release vs last arrival->release."""
    ns = [1, 2, 4]
    fig, ax = plt.subplots(figsize=(W, 2.1))
    for col, label, color, mk, dx in (("first_us", "first arrival $\\rightarrow$ release", BLUE, "o", -0.06),
                                      ("last_us", "last arrival $\\rightarrow$ release", ORANGE, "s", 0.06)):
        per = [[L.barriers(r)[col].median() for r in L.runs("barrier", n)] for n in ns]
        xs = np.array(ns) * np.exp(dx)
        for x, p in zip(xs, per):
            ax.scatter(np.full(len(p), x), p, s=10, marker=mk, facecolor="none", edgecolor=color, lw=0.7, zorder=3)
        m = [np.mean(p) for p in per]
        s = [np.std(p, ddof=1) for p in per]
        ax.errorbar(xs, m, yerr=s, color=color, marker=mk, ms=4.5, lw=1.4, capsize=2.5, label=label, zorder=4)
        for x, v in zip(xs, m):
            ax.annotate(f"{v:.1f}", (x, v), textcoords="offset points", xytext=(0, -11) if dx > 0 else (-8, 4),
                        ha="center" if dx > 0 else "right", va="center", fontsize=6.5, color=INK)
    ax.set_xscale("log", base=2)
    ax.set_yscale("log")
    ax.set_xticks(ns, [str(n) for n in ns])
    ax.minorticks_off()
    ax.set_xlim(0.75, 5.4)
    ax.set_ylim(1.5, 150)
    ax.yaxis.set_major_formatter(matplotlib.ticker.FuncFormatter(lambda v, _: f"{v:g}"))
    ax.set_xlabel("Worker nodes $N$")
    ax.set_ylabel("Barrier time (µs)")
    ax.legend(loc="upper left", frameon=False)
    save(fig, "fig_barrier_time")


def fig_grant_latency():
    """Acquire->grant time by number of copies invalidated, idle vs contended page."""
    def sel(sc, n, f):
        return pd.concat([L.grants(r) for r in L.runs(sc, n)]).pipe(f).lat_us.to_numpy()
    R = lambda g: g[g["mode"] == "R"]                        # noqa: E731
    Wk = lambda k: (lambda g: g[(g["mode"] == "W") & (g.inv == k)])  # noqa: E731
    groups = [
        ("READ\n0 inv.", sel("barrier", 4, R), False),
        ("WRITE\n1 inv.", sel("barrier", 2, Wk(1)), False),
        ("WRITE\n2 inv.", sel("coherence_s1", 3, Wk(2)), False),
        ("WRITE\n3 inv.", sel("barrier", 4, Wk(3)), False),
        ("READ\n0 inv.", sel("contention_s3", 4, R), True),
        ("WRITE\n1–3 inv.", sel("contention_s3", 4, lambda g: g[(g["mode"] == "W") & (g.inv > 0)]), True),
    ]
    fig, ax = plt.subplots(figsize=(W, 2.3))
    for i, (_, d, cont) in enumerate(groups, start=1):
        color, hatch = (ORANGE, "////") if cont else (BLUE, "")
        if len(d) < 20:  # too few samples for quartiles: show every point
            ax.scatter(np.full(len(d), i), d, s=12, marker="D", facecolor="none", edgecolor=color, lw=0.8, zorder=3)
            ax.hlines(np.median(d), i - 0.25, i + 0.25, color=INK, lw=1.1, zorder=4)
            continue
        bp = ax.boxplot([d], positions=[i], whis=(5, 95), showfliers=False, patch_artist=True, widths=0.55,
                        medianprops=dict(color=INK, lw=1.1), whiskerprops=dict(color=MUTED, lw=0.7),
                        capprops=dict(color=MUTED, lw=0.7))
        b = bp["boxes"][0]
        b.set(facecolor=color, alpha=0.8, hatch=hatch, edgecolor=INK, linewidth=0.5)
    ax.set_yscale("log")
    ax.set_ylim(2, 400)
    ax.yaxis.set_major_formatter(matplotlib.ticker.FuncFormatter(lambda v, _: f"{v:g}"))
    ax.set_xticks(range(1, len(groups) + 1), [f"{lab}\n$n$={len(d)}" for lab, d, _ in groups], fontsize=6.5)
    ax.axvline(4.5, color=MUTED, lw=0.6, ls=":")
    ax.text(2.5, 330, "idle page (barrier, s1 runs)", ha="center", fontsize=7, color=INK)
    ax.text(5.5, 330, "contention ($N$=4)", ha="center", fontsize=7, color=INK)
    ax.set_ylabel("Acquire $\\rightarrow$ grant (µs)")
    ax.grid(axis="x", visible=False)
    save(fig, "fig_grant_latency")


def pm(m, s, fmt="{:.1f}"):
    return fmt.format(m) if s == 0 else f"{fmt.format(m)} $\\pm$ {fmt.format(s)}"


def write(name, lines):
    (TAB / name).write_text("\n".join(lines) + "\n")
    print("wrote", f"latex/tables/{name}")


SCEN = [("Barrier", "barrier", 1), ("Barrier", "barrier", 2), ("Barrier", "barrier", 4),
        ("Rd/wr (s1)", "coherence_s1", 3), ("Contention (s3)", "contention_s3", 4)]


def tab_scenarios():
    lines = [r"\begin{tabular}{@{}lrrrrr@{}}", r"\toprule",
             r"Scenario & $N$ & Runs & Grants & Barriers & Session (ms) \\", r"\midrule"]
    for label, sc, n in SCEN:
        rs = L.runs(sc, n)
        g = {len(L.grants(r)) for r in rs}
        b = {len(L.barriers(r)) for r in rs}
        assert len(g) == 1 and len(b) == 1, "workload differs between repetitions"
        m, s = L.mean_sd([L.session_ms(r)[0] for r in rs])
        lines.append(f"{label} & {n} & {len(rs)} & {g.pop()} & {b.pop()} & {m:.2f} $\\pm$ {s:.2f} \\\\")
    write("tab_scenarios.tex", lines + [r"\bottomrule", r"\end{tabular}"])


def tab_traffic():
    lines = [r"\begin{tabular}{@{}lrrrrrr@{}}", r"\toprule",
             r"Scenario & $N$ & Msgs & Hdr KiB & Payl. KiB & Pages & Inval. \\", r"\midrule"]
    for label, sc, n in SCEN:
        t = pd.DataFrame([L.traffic(r) for r in L.runs(sc, n)])
        sd = t.std(ddof=1)
        mn = t.mean()
        lines.append(f"{label} & {n} & {pm(mn.messages, round(sd.messages, 1), '{:.0f}')} & "
                     f"{mn.header_B / 1024:.1f} & {mn.payload_B / 1024:.1f} & "
                     f"{pm(mn.page_transfers, round(sd.page_transfers, 1), '{:.0f}')} & "
                     f"{pm(mn.invalidations, round(sd.invalidations, 1), '{:.0f}')} \\\\")
    write("tab_traffic.tex", lines + [r"\bottomrule", r"\end{tabular}"])


def tab_trace():
    """Coordinator log of node 0's second WRITE in s1 run 1 (two cached copies to invalidate)."""
    rows = L.runs("coherence_s1", 3)[0]
    gi = rows.index[(rows.event == "grant") & (rows.node_id == 0) & rows.d.map(lambda d: d.get("mode") == "W")][1]
    q = rows.at[gi, "request_id"]
    ai = rows.index[(rows.event == "acquire") & (rows.node_id == 0) & (rows.request_id == q)][0]
    pi = rows.index[(rows.index > gi) & (rows.event == "publish")][0]
    back = list(rows.index[(rows.index < ai) & (rows.event == "release") & (rows.page_id == 0)][-2:])
    sel = [i for i in back + list(range(ai, pi + 1)) if rows.at[i, "page_id"] == 0]
    t0 = rows.at[ai, "t_ns"]
    lines = [r"\begin{tabular}{@{}rrllp{3.9cm}@{}}", r"\toprule",
             r"Seq & $\Delta t$ (\textmu s) & Event & Node & Detail \\", r"\midrule"]
    for i in sel:
        r = rows.loc[i]
        d = " ".join(f"{k}={v}" for k, v in r.d.items()).replace("_", r"\_")
        lines.append(f"{r.seq} & {(r.t_ns - t0) / 1e3:+.1f} & {r.event.replace('_', chr(92) + '_')} & {r.node_id} & {d} \\\\")
    write("tab_trace.tex", lines + [r"\bottomrule", r"\end{tabular}"])


if __name__ == "__main__":
    if not L.RAW.is_dir():
        sys.exit(f"missing {L.RAW}")
    FIG.mkdir(parents=True, exist_ok=True)
    TAB.mkdir(parents=True, exist_ok=True)
    fig_barrier_time()
    fig_grant_latency()
    tab_scenarios()
    tab_traffic()
    tab_trace()
