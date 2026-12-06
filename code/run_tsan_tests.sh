
#!/usr/bin/env bash

set -uo pipefail

# ============================================================
# Configuration
# ============================================================

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TIMESTAMP="$(date +%Y%m%d_%H%M%S)"
LOG_DIR="${PROJECT_DIR}/results/tsan_${TIMESTAMP}"

TEST_TIMEOUT="${TEST_TIMEOUT:-600}"

TOTAL=0
PASSED=0
FAILED=0

FAILED_TESTS=()

cd "$PROJECT_DIR" || exit 1

mkdir -p "$LOG_DIR" || exit 1

exec > >(tee "$LOG_DIR/summary.log") 2>&1

START_TIME=$(date +%s)

# ============================================================
# Header
# ============================================================

echo "============================================================"
echo " PROJECT 3 - THREADSANITIZER TEST SUITE"
echo "============================================================"
echo "Date: $(date)"
echo "Project: $PROJECT_DIR"
echo "Timeout: $TEST_TIMEOUT seconds"
echo "Logs: $LOG_DIR"
echo

# ============================================================
# Compile instrumented binaries
# ============================================================

echo "[1/2] Compiling ThreadSanitizer binaries..."

if ! make tsan 2>&1 | tee "$LOG_DIR/build.log"; then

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

    local REPORTS=()

    TEST_START=$(date +%s)

    timeout --kill-after=10s "${TEST_TIMEOUT}s" \
        env TSAN_OPTIONS="halt_on_error=1:exitcode=66:log_path=${LOG_DIR}/${TEST_NAME}_tsan" \
        "$@" 2>&1 | tee "$LOG_DIR/${TEST_NAME}.log"

    STATUS=${PIPESTATUS[0]}

    TEST_END=$(date +%s)
    TEST_DURATION=$((TEST_END - TEST_START))

    shopt -s nullglob

    REPORTS=("$LOG_DIR/${TEST_NAME}_tsan".*)

    for REPORT in "${REPORTS[@]}"; do

        if [ -s "$REPORT" ]; then

            echo "[TSAN REPORT] $REPORT"

            cat "$REPORT"

            if [ "$STATUS" -eq 0 ]; then
                STATUS=66
            fi

        fi

    done

    if [ "$STATUS" -eq 0 ]; then

        PASSED=$((PASSED + 1))

        echo "[PASS] $TEST_NAME (${TEST_DURATION}s)"

    else

        FAILED=$((FAILED + 1))

        FAILED_TESTS+=("$TEST_NAME")

        case "$STATUS" in

            124)
                echo "[TIMEOUT] $TEST_NAME"
                ;;

            66)
                echo "[TSAN ERROR] $TEST_NAME"
                ;;

            *)
                echo "[FAIL] $TEST_NAME (exit code: $STATUS)"
                ;;

        esac

    fi
}

# ============================================================
# Execute instrumented tests
# ============================================================

echo
echo "[2/2] Running ThreadSanitizer tests..."

run_test "t_01_transport" bash -c '
    for c in "" 1 2 3 4 5 6 7; do

        echo "Testing DSM_IO_CHUNK=$c"

        DSM_IO_CHUNK="$c" \
            bin/tsan/t_01_transport || exit $?

    done
'

run_test "t_02_session" \
    env BIN=bin/tsan bash tests/t_02_session.sh

run_test "t_03_coherence" \
    env BIN=bin/tsan bash tests/t_03_coherence.sh

run_test "t_03_dir" \
    bin/tsan/t_03_dir

run_test "t_04_barrier" \
    env BIN=bin/tsan bash tests/t_04_barrier.sh

run_test "t_04_bar" \
    bin/tsan/t_04_bar

# ============================================================
# Final summary
# ============================================================

END_TIME=$(date +%s)
TOTAL_DURATION=$((END_TIME - START_TIME))

echo
echo "============================================================"
echo " THREADSANITIZER TEST RESULTS"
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
    echo "RESULT: THREADSANITIZER TEST SUITE FAILED"

    exit 1

else

    echo
    echo "RESULT: ALL THREADSANITIZER TESTS PASSED"

    exit 0

fi
