# Page-Granular DSM — code

## Build / test
    make            # bin/dsm_manager + bin/libdsm.a
    make test       # local (needs GNU timeout)
    make docker-test  # Linux x86_64 reference environment
    make asan | tsan

    bin/dsm_manager --nodes N --pages P [--port 0] [--bind 127.0.0.1] [--timeout-ms 10000] [--log f.csv]
    # prints "LISTENING <port>"; workers: DSM_init(host, port, N, nid). env DSM_TIMEOUT_MS, DSM_IO_CHUNK
