# Code context: how code/results is produced and what each field means

Scope: only files inside `proyecto-3/`. Read-only inputs: `code/results/`.

## Producers

| Step | File | What it does |
|---|---|---|
| Build | `code/Makefile` | `make all` builds `bin/dsm_manager` and `bin/libdsm.a` with `-std=c17 -Wall -Wextra -Wpedantic -Werror -pthread -O2 -g`. `make test` runs `tests/run_tests.sh`. `make asan`/`make tsan` build sanitized copies. |
| Tests | `code/tests/run_tests.sh` | Runs every `tests/t_*.sh` under `timeout ${TEST_TIMEOUT}`. Its console output is what `results/test_results.log` contains. |
| Measurement runs | `code/scripts/collect_logs.sh` | For `r = 1..REPS` (default 5): `barrier_N{1,2,4}` (`t_04_barrier loop`, 1 page), `coherence_s1_N3` (`t_03_coherence s1`, 2 pages), `contention_s3_N4` (`t_03_coherence s3`, 2 pages). Each run starts a fresh `dsm_manager --log results/raw/<name>_rep<r>.csv`. `DSM_TIMEOUT_MS=20000`. Writes `results/environment.txt` via `scripts/environment_id.sh`. |
| Coordinator log | `code/src/log.c`, `code/src/manager.c` | One CSV row per event; `seq` is a per-run counter, `t_ns` is `CLOCK_MONOTONIC` in nanoseconds, written with `fflush` after every row. |

Workers in the measurement scenarios are **threads of one test process**, each with its own `dsm_ctx_t`, its own TCP socket and its own receiver thread (`tests/t_03_coherence.c`, `tests/t_04_barrier.c`). Pages still travel only over TCP loopback. The session tests (`t_02_session.sh`) use separate worker processes.

## Workloads behind each log

- `barrier_N{n}` (`t_04_barrier loop`): 50 rounds. In round r, node `r mod N` acquires WRITE on page 0 and stores r+1; barrier id 0; every node acquires READ and checks the value; barrier id 0. Then 20 more barriers on id 1. Per run: 120 barrier generations, 50 WRITE grants, 50·N READ grants.
- `coherence_s1_N3` (`t_03_coherence s1`): node 0 writes 0xA1 to page 0; nodes 1 and 2 hold READ on it **at the same time** and check it; node 0 writes 0xB2 (needs 2 invalidation ACKs); nodes 1 and 2 read twice (the second read is a version-match cache hit). 8 grants per run.
- `contention_s3_N4` (`t_03_coherence s3`): each of 4 nodes runs 150 operations: `i mod 3 == 0` WRITE page 0 (increment counter, fill page), `== 1` READ page 0 (check monotonic counter and no torn page), `== 2` WRITE page 1. Node 0 then reads both pages and checks the exact final counts (200 each). 602 grants and 400 publications per run.

## Event semantics (coordinator log)

| event | node_id | request_id | detail |
|---|---|---|---|
| listening | -1 | 0 | port, nodes, pages |
| register | worker | 1 | registered=k/N |
| session_start / session_end | -1 | 0 | |
| acquire | requester | its request | mode=R/W |
| grant | grantee | its request | ver = served version; data=1 if the 4096-byte page was sent; writer/readers/pending = directory state when the action was executed |
| invalidate | node whose copy is dropped | the WRITE request id | for = writer node; pending = ACKs awaited |
| inv_ack | acknowledging node | the WRITE request id | for = node at the queue head; len |
| release | releaser | its request | bytes = 0 (READ) or 4096 (WRITE) |
| publish | writer | release request | ver = new committed version (logged when RELEASE_OK is sent) |
| barrier_arrive / barrier_release | node / -1 | | id, gen |
| bye, reject, error, abort, drop | | | reason |

Request ids are **per node**; an invalidation is identified by (writer node, request id). Bytes on the wire are not logged except the release size; traffic in the report is derived from event counts and the fixed sizes in `include/proto.h` (20-byte header; ACQUIRE 1, GRANT 9 + 4096 when data=1, RELEASE 0 or 4096, RELEASE_OK 8, INVALIDATE 0, INV_ACK 0, BARRIER 8, BARRIER_OK 8, HELLO 4, HELLO_OK 16, BYE 0).

## Time base

All durations are differences of `t_ns` within one log (one process, one monotonic clock). The coordinator logs *after* receiving a message and *before* sending the action, so "acquire to grant" excludes the two network transits and includes coordinator processing, queueing, invalidation round trips and the `fflush` of each log row. Worker-side timing is not logged (all rows have `component=manager`).

## Consumers

- `code/scripts/analyze_logs.py`, `code/scripts/plot.py`: earlier draft pipeline (writes `latex/figuras/`). Superseded by the files below; left unchanged.
- `code/analysis/dsm_logs.py`: loader, invariant audit, metrics (shared).
- `code/analysis/run_analysis.py`: all exploratory analyses; outputs in `code/analysis/out/`.
- `code/figures/generate_figures.py`: final figures and tables for `latex/`.
