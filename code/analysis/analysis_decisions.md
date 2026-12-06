# Analysis decisions

Inputs: `code/results/raw/*.csv` (25 coordinator logs), `code/results/test_results.log`, `code/results/environment.txt`. `code/results/manager.csv` (2 rows: a registration-timeout run with no workers) is not used: it carries no scenario name and no measurement.

Run everything with `python3 code/analysis/run_analysis.py`; the console output is saved to `code/analysis/out/analysis_output.txt`.

Statistics rule: one value per run (for example the run's median latency), then mean, sample standard deviation, n = 5 runs, and min-max. Medians are used inside a run because latency distributions are skewed. Pooled 5th/95th percentiles are descriptive only. No run was discarded.

| # | Analysis | Question it answers | Statement requirement | Decision | Reason |
|---|---|---|---|---|---|
| A1 | Inventory (rows, events, runs, missing values) | Is the data complete and consistent across runs? | "Se conservarán los resultados individuales... número de muestras" (p. 8) | Include (table of scenarios) | 25 logs, 5 per configuration, no missing values, identical workload counts in every run |
| A2 | Independent invariant audit of every log, with a fault-injection self-check | Do the logs satisfy SWMR, grant after ACKs, version +1, freshness, single barrier arrival? | "Un script verificará los invariantes a partir del log del coordinador" (p. 7) | Include (text) | 25/25 logs pass; 3 injected faults detected, so a pass is meaningful |
| A3 | Barrier time, first arrival to release vs last arrival to release | Is the central coordinator the bottleneck for barriers? | Discussion question on the central coordinator (p. 8); 100 barrier generations (p. 6) | Include: **Fig. `fig_barrier_time`** | Shows that completion grows with N (25.8 and 60.2 µs) while coordinator processing stays at 3-4 µs: waiting is caused by arrival skew, not by the coordinator |
| A4 | Acquire to grant time by class and number of invalidations | What does a WRITE cost as copies grow, and what happens under contention? | "¿Cuándo conviene replicar lecturas y cuándo aumenta el costo de escribir?" and centralization question (p. 8) | Include: **Fig. `fig_grant_latency`** | Clear monotonic message: 0 inv. about 4 µs, 1 inv. 31 µs, 3 inv. 60 µs on an idle page; about 115 µs for all classes under contention (queueing) |
| A5 | Distribution of invalidations per WRITE (contention) | How much coherence traffic does sharing cause? | Traffic and invalidations (p. 7, p. 8) | Include as text and table column; figure discarded | Four numbers; a bar chart adds no information |
| A6 | Derived traffic accounting (messages, header and payload bytes, page transfers, invalidations) | How large is control vs data traffic? | "Las métricas de tráfico indicarán si cuentan cabeceras y cargas útiles" (p. 7) | Include: **table `tab_traffic`** | Required metric. Derived from event counts and `include/proto.h` sizes because wire bytes are not logged; stated as such |
| A7 | Fraction of grants that carried the page (cache hits) | Does caching save data, messages, or both? | Read locality experiment, "distinguir... mensajes de control y transferencia de datos" (p. 8) | Include as text; draft figure discarded | Few numbers (0%, 50%, 75%, 66.7%, 95.5%, 99.7%); text is clearer. Does not replace the missing locality experiment |
| A8 | READ to WRITE transition trace and its ordering in all 5 runs | Is the grant after both ACKs? | "El informe reconstruirá una transición READ a WRITE" (p. 7) | Include: **table `tab_trace`** + text | Required |
| A9 | Session time per scenario, variability | Run-to-run stability, workload size | mean, SD, n (p. 8) | Include in `tab_scenarios` | Context for all other numbers |
| A10 | s1 WRITE with 2 invalidations vs without | Isolated cost of an invalidation round | p. 8 | Include as text with all 5 values | n = 5 single events, high spread (41-94 µs); reported with range, not as a precise cost |
| A11 | Timestamp resolution | Are small values quantized? | Validity | Include in threats to validity | ns resolution; the earlier 1 µs claim was wrong |
| A12 | Pooled latency histograms / CDFs | Shape of distributions | none specific | Discard | Box plots already show quartiles and 5-95%; a CDF would be a second figure with the same message |
| A13 | Latency over time within a run (warm-up) | Warm-up effects | none | Discard | Not tied to any required conclusion; would need a separate figure |
| A14 | Per-node fairness under contention | Progress of all nodes | "progreso de todos" (p. 7) | Discard as figure; covered by the test | The contention test already checks that every node completes its 150 operations and the exact counts; all grants are issued (audit) |

## Required analyses that cannot be done with the available data

| Required by the statement | Status |
|---|---|
| Read locality: many reads in one READ interval vs repeated acquires (p. 8) | No logs. Not analysable. |
| False sharing: N=2 and N=4, counters in one page vs one page per node (p. 8) | No logs, no application code. Not analysable. |
| Cost of distribution: sequential vs distributed π, N=1,2,4 (p. 8) | No logs, no π application. Not analysable. |
| Counter N×K with K=1000, π with T=100003 (p. 6) | No application code or results. |
| Fragmented transport for the full suite, disconnection of the coordinator, sanitizers (p. 7, p. 9) | No result files. |
| Bytes and messages logged by workers (p. 7) | Not implemented; traffic is derived. |

These gaps are reported in the paper (Limitations) and in `latex/checklist.md`.
