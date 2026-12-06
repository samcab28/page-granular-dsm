# Page-Granular Distributed Shared Memory

**A Page-Granular Distributed Shared Memory with a Central Directory: Protocol, Verification and Coordinator-Side Measurements**

📄 [Read the paper (PDF)](page-granular-dsm.pdf)

A user-space distributed shared memory (DSM) written in C17 over TCP. A single coordinator keeps a directory per 4096-byte page — committed data, version, active readers/writer, cached copies and a FIFO of pending requests. Up to four workers access pages through explicit `DSM_acquire` / `DSM_release` calls and synchronize with barriers.

## Highlights

- **Coherence:** single-writer/multiple-readers (SWMR) per page; read copies are replicated, every other copy is invalidated and acknowledged before an exclusive grant, and a write is published before its release is confirmed.
- **Design:** the coordinator is a single-threaded event loop whose page logic is a pure state machine, so it can be tested without a network.
- **Verification:** directed unit tests, a randomized model check (106,327 grants in one run), loopback integration tests and an independent log audit that found no invariant violation in 25 logs and detected three injected faults.

## Key results (x86_64 Linux, loopback)

| Measurement | Value |
|---|---|
| Coordinator barrier release after last arrival | ~3–4 µs |
| Barrier completion, 4 nodes (arrival skew) | ~60 µs |
| Exclusive acquire, idle page: 0 / 1 / 3 invalidations | ~4 / 31 / 60 µs |
| Acquire under 4-node contention | ~115 µs (queueing-dominated) |

## Build and run

Requirements: GCC (C17), `make`, GNU `timeout` for tests, Python 3 for analysis/figures. Docker is optional.

```bash
cd code
make                 # bin/dsm_manager + bin/libdsm.a
make test            # unit, model-check and integration tests
make asan            # AddressSanitizer + UBSan build
make tsan            # ThreadSanitizer build
make docker-test     # tests on the Linux x86_64 reference environment
```

Run the coordinator:

```bash
bin/dsm_manager --nodes N --pages P [--port 0] [--bind 127.0.0.1] [--timeout-ms 10000] [--log f.csv]
```

## Repository layout

```
code/        C sources, headers, Makefile, Dockerfile, tests, analysis scripts and results
latex_code/  LaTeX source of the paper (IEEEtran), figures and tables
page-granular-dsm.pdf   compiled paper
```

## Authors

- Samir Cabrera — Costa Rica Institute of Technology
- Andrés Chavarría — Costa Rica Institute of Technology
