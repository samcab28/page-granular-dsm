# Proyecto 3 — DSM. Run `make help`.
CC      ?= gcc
CFLAGS  := -std=c17 -Wall -Wextra -Wpedantic -Werror -pthread -O2 -g -Iinclude
LDFLAGS := -pthread
SAN_A   := -fsanitize=address,undefined -fno-omit-frame-pointer
SAN_T   := -fsanitize=thread
LIBSRC  := src/dsm_lib.c src/proto.c src/net.c src/log.c src/page_dir.c src/barrier.c
HDRS    := $(wildcard include/*.h)
TESTSRC := $(wildcard tests/t_*.c)
TESTBIN := $(TESTSRC:tests/%.c=bin/%)
# Global test time limit (seconds), enforced by tests/run_tests.sh
TEST_TIMEOUT ?= 300

.DEFAULT_GOAL := all
.PHONY: all test clean asan tsan docker-test figures help

help: ## List targets
	@awk -F':.*## ' '/^[a-zA-Z_-]+:.*## /{printf "  %-12s %s\n", $$1, $$2}' $(MAKEFILE_LIST)

all: bin/dsm_manager bin/libdsm.a ## Build manager and library

bin:
	mkdir -p bin

bin/dsm_manager: src/manager.c bin/libdsm.a $(HDRS) | bin
	$(CC) $(CFLAGS) $< bin/libdsm.a -o $@ $(LDFLAGS)

bin/libdsm.a: $(LIBSRC) $(HDRS) | bin
	mkdir -p bin/obj
	for f in $(LIBSRC); do $(CC) $(CFLAGS) -c $$f -o bin/obj/$$(basename $$f .c).o || exit 1; done
	ar rcs $@ bin/obj/*.o

bin/t_%: tests/t_%.c bin/libdsm.a $(HDRS) | bin
	$(CC) $(CFLAGS) $< bin/libdsm.a -o $@ $(LDFLAGS)

asan: ## Build with ASan+UBSan into bin/asan/
	mkdir -p bin/asan
	$(CC) $(CFLAGS) $(SAN_A) src/manager.c $(LIBSRC) -o bin/asan/dsm_manager $(LDFLAGS)
	for t in $(TESTSRC); do $(CC) $(CFLAGS) $(SAN_A) $$t $(LIBSRC) -o bin/asan/$$(basename $$t .c) $(LDFLAGS) || exit 1; done

tsan: ## Build with ThreadSanitizer into bin/tsan/
	mkdir -p bin/tsan
	$(CC) $(CFLAGS) $(SAN_T) src/manager.c $(LIBSRC) -o bin/tsan/dsm_manager $(LDFLAGS)
	for t in $(TESTSRC); do $(CC) $(CFLAGS) $(SAN_T) $$t $(LIBSRC) -o bin/tsan/$$(basename $$t .c) $(LDFLAGS) || exit 1; done

test: all $(TESTBIN) ## Build and run all tests (global time limit)
	TEST_TIMEOUT=$(TEST_TIMEOUT) sh tests/run_tests.sh

docker-test: ## Run `make test` on Linux x86_64 in Docker
	sh scripts/docker_test.sh

figures: ## Collect coordinator logs and regenerate ../latex/figuras and ../latex/tables
	sh scripts/collect_logs.sh
	python3 scripts/plot.py

clean: ## Remove build artifacts
	rm -rf bin
