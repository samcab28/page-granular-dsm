# Report figures and tables

`generate_figures.py` reads only `code/results/raw/*.csv` and writes the artifacts that `latex/main.tex` includes. Parsing and metrics are shared with the exploratory analysis in `code/analysis/dsm_logs.py`.

## Run (from `proyecto-3/`)

    python3 -m venv .venv
    . .venv/bin/activate
    pip install -r code/figures/requirements.txt
    python code/figures/generate_figures.py
    python code/analysis/run_analysis.py      # optional: summaries in code/analysis/out/

Tested with Python 3.11.13 on macOS 15 (Darwin 24.6). Paths are resolved relative to the script, so the current directory does not matter.

## Output

| File | Content |
|---|---|
| `latex/figures/fig_barrier_time.pdf` | Barrier time vs N: first arrival to release and last arrival to release (per-run medians, mean ± SD over 5 runs) |
| `latex/figures/fig_grant_latency.pdf` | Acquire to grant time by number of invalidations, idle page vs contention |
| `latex/tables/tab_scenarios.tex` | Scenarios, runs, grants and barriers per run, session time |
| `latex/tables/tab_traffic.tex` | Derived traffic per run: messages, header and payload KiB, page transfers, invalidations |
| `latex/tables/tab_trace.tex` | Coordinator log of one READ to WRITE transition (s1, run 1) |

The script uses no random numbers and writes PDFs without a creation date, so two runs with the pinned versions produce identical files (`md5` / `md5sum` to check). Fonts are embedded (Type 42); if Times New Roman is not installed, matplotlib falls back to STIX or DejaVu Serif.

## Notes

- Overleaf does not run Python. Run this script locally and upload `latex/figures/` and `latex/tables/` with `main.tex`.
- `code/scripts/plot.py` and `make figures` belong to the earlier draft and write `latex/figuras/`; they are not used by the current report.
