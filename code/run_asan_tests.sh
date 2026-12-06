
#!/usr/bin/env bash

set -uo pipefail

# ============================================================
# Configuration
# ============================================================

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TIMESTAMP="$(date +%Y%m%d_%H%M%S)"
LOG_DIR="${PROJECT_DIR}/results/asan_${TIMESTAMP}"

TEST_TIMEOUT="${TEST_TIMEOUT:-600}"

export ASAN_OPTIONS="detect_leaks=1:halt_on_error=1"
export UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1"

TOTAL=0
PASSED=0
FAILED=0

FAILED_TESTS=()

cd "$PROJECT_DIR" || exit 1

mkdir -p "$LOG_DIR"

exec > >(tee "$LOG_DIR/summary.log") 2>&1

START_TIME=$(date +%s)

# ============================================================
# Header
# ============================================================

echo "============================================================"
echo " PROJECT 3 - ASAN AND UBSAN TEST SUITE"
echo "============================================================"
echo "Date: $(date)"
echo "Project: $PROJECT_DIR"
echo "Timeout: $TEST_TIMEOUT seconds"
echo "ASAN_OPTIONS: $ASAN_OPTIONS"
echo "UBSAN_OPTIONS: $UBSAN_OPTIONS"
echo "Logs: $LOG_DIR"
echo

# ============================================================
# Compile instrumented binaries
# ============================================================

echo "[1/2] Compiling ASan and UBSan binaries..."

if ! make asan 2>&1 | tee "$LOG_DIR/build.log"; then
    echo "[ERROR] Compilation failed."
    exit 1
fi

# ============================================================
# Test execution function
# ============================================================

run_test() {

    local TEST_NAME="$1"

    shift

    TOTAL=$((TOTAL + 1))

    echo
    echo "------------------------------------------------------------"
    echo "Running: $TEST_NAME"
    echo "------------------------------------------------------------"

    local TEST_START
    local TEST_END
    local TEST_DURATION
    local STATUS

    TEST_START=$(date +%s)

    timeout --kill-after=10s "${TEST_TIMEOUT}s" \
        "$@" 2>&1 | tee "$LOG_DIR/${TEST_NAME}.log"

    STATUS=${PIPESTATUS[0]}

    TEST_END=$(date +%s)
    TEST_DURATION=$((TEST_END - TEST_START))

    if [ "$STATUS" -eq 0 ]; then

        PASSED=$((PASSED + 1))

        echo "[PASS] $TEST_NAME (${TEST_DURATION}s)"

    else

        FAILED=$((FAILED + 1))

        FAILED_TESTS+=("$TEST_NAME")

        if [ "$STATUS" -eq 124 ]; then

            echo "[TIMEOUT] $TEST_NAME"

        else

            echo "[FAIL] $TEST_NAME (exit code: $STATUS)"

        fi

    fi
}

# ============================================================
# Execute instrumented tests
# ============================================================

echo
echo "[2/2] Running ASan and UBSan tests..."

run_test "t_01_transport" bash -c '
    for c in "" 1 2 3 4 5 6 7; do

        echo "Testing DSM_IO_CHUNK=$c"

        DSM_IO_CHUNK="$c" \
            bin/asan/t_01_transport || exit 1

    done
'

run_test "t_02_session" \
    env BIN=bin/asan bash tests/t_02_session.sh

run_test "t_03_coherence" \
    env BIN=bin/asan bash tests/t_03_coherence.sh

run_test "t_03_dir" \
    bin/asan/t_03_dir

run_test "t_04_barrier" \
    env BIN=bin/asan bash tests/t_04_barrier.sh

run_test "t_04_bar" \
    bin/asan/t_04_bar

# ============================================================
# Final summary
# ============================================================

END_TIME=$(date +%s)
TOTAL_DURATION=$((END_TIME - START_TIME))

echo
echo "============================================================"
echo " ASAN AND UBSAN TEST RESULTS"
echo "============================================================"
echo "Total tests : $TOTAL"
echo "Passed      : $PASSED"
echo "Failed      : $FAILED"
echo "Duration    : $TOTAL_DURATION seconds"
echo "Logs        : $LOG_DIR"

if [ "$FAILED" -gt 0 ]; then

    echo
    echo "Failed tests:"

    printf '  - %s\n' "${FAILED_TESTS[@]}"

    echo
    echo "RESULT: SANITIZER TEST SUITE FAILED"

    exit 1

else

    echo
    echo "RESULT: ALL SANITIZER TESTS PASSED"

    exit 0

fi
