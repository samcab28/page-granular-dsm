
#!/usr/bin/env bash

set -uo pipefail

# ============================================================
# Configuration
# ============================================================

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TIMESTAMP="$(date +%Y%m%d_%H%M%S)"
LOG_DIR="${PROJECT_DIR}/results/stress_${TIMESTAMP}"

ITERATIONS="${ITERATIONS:-100}"
TEST_TIMEOUT="${TEST_TIMEOUT:-600}"

TOTAL=0
PASSED=0
FAILED=0

FAILED_TESTS=()

TESTS=(
    "t_01_transport.sh"
    "t_02_session.sh"
    "t_03_coherence.sh"
    "t_03_dir.sh"
    "t_04_barrier.sh"
    "t_04_bar.sh"
)

cd "$PROJECT_DIR" || exit 1

# ============================================================
# Validate configuration
# ============================================================

if ! [[ "$ITERATIONS" =~ ^[1-9][0-9]*$ ]]; then
    echo "[ERROR] ITERATIONS must be a positive integer."
    exit 1
fi

mkdir -p "$LOG_DIR" || exit 1

exec > >(tee "$LOG_DIR/summary.log") 2>&1

START_TIME=$(date +%s)

# ============================================================
# Header
# ============================================================

echo "============================================================"
echo " PROJECT 3 - STRESS TEST SUITE"
echo "============================================================"
echo "Date: $(date)"
echo "Project: $PROJECT_DIR"
echo "Iterations: $ITERATIONS"
echo "Timeout: $TEST_TIMEOUT seconds per test"
echo "Logs: $LOG_DIR"
echo

# ============================================================
# Compile project and test binaries
# ============================================================

echo "[1/2] Compiling project and test binaries..."

shopt -s nullglob

TEST_SOURCES=(tests/t_*.c)
TEST_BINARIES=()

for SOURCE in "${TEST_SOURCES[@]}"; do

    TEST_BINARIES+=("bin/$(basename "$SOURCE" .c)")

done

if ! make all "${TEST_BINARIES[@]}" 2>&1 | \
    tee "$LOG_DIR/build.log"; then

    echo "[ERROR] Compilation failed."
    exit 1

fi

# ============================================================
# Initialize CSV report
# ============================================================

CSV_FILE="$LOG_DIR/results.csv"

echo "iteration,test,status,exit_code,duration_ms" > "$CSV_FILE"

# ============================================================
# Run repeated tests
# ============================================================

echo
echo "[2/2] Running stress tests..."

for ((ITERATION=1; ITERATION<=ITERATIONS; ITERATION++)); do

    echo
    echo "============================================================"
    echo " ITERATION $ITERATION / $ITERATIONS"
    echo "============================================================"

    ITERATION_DIR="$LOG_DIR/iteration_${ITERATION}"

    mkdir -p "$ITERATION_DIR"

    for TEST_NAME in "${TESTS[@]}"; do

        TOTAL=$((TOTAL + 1))

        TEST_START=$(date +%s%3N)

        timeout --kill-after=10s "${TEST_TIMEOUT}s" \
            bash "tests/$TEST_NAME" \
            > "$ITERATION_DIR/${TEST_NAME%.sh}.log" 2>&1

        STATUS=$?

        TEST_END=$(date +%s%3N)

        DURATION=$((TEST_END - TEST_START))

        if [ "$STATUS" -eq 0 ]; then

            PASSED=$((PASSED + 1))

            RESULT="PASS"

        else

            FAILED=$((FAILED + 1))

            FAILED_TESTS+=(
                "Iteration $ITERATION: $TEST_NAME"
            )

            if [ "$STATUS" -eq 124 ]; then

                RESULT="TIMEOUT"

            else

                RESULT="FAIL"

            fi

            cat "$ITERATION_DIR/${TEST_NAME%.sh}.log"

        fi

        printf "[%s] %-25s %s ms\n" \
            "$RESULT" \
            "$TEST_NAME" \
            "$DURATION"

        printf "%s,%s,%s,%s,%s\n" \
            "$ITERATION" \
            "$TEST_NAME" \
            "$RESULT" \
            "$STATUS" \
            "$DURATION" \
            >> "$CSV_FILE"

    done

    echo
    echo "Accumulated passed: $PASSED"
    echo "Accumulated failed: $FAILED"

done

# ============================================================
# Final summary
# ============================================================

END_TIME=$(date +%s)

TOTAL_DURATION=$((END_TIME - START_TIME))

echo
echo "============================================================"
echo " STRESS TEST RESULTS"
echo "============================================================"
echo "Iterations  : $ITERATIONS"
echo "Total tests : $TOTAL"
echo "Passed      : $PASSED"
echo "Failed      : $FAILED"
echo "Duration    : $TOTAL_DURATION seconds"
echo "CSV report  : $CSV_FILE"
echo "Logs        : $LOG_DIR"

if [ "$FAILED" -gt 0 ]; then

    echo
    echo "Failed tests:"

    printf '  - %s\n' "${FAILED_TESTS[@]}"

    echo
    echo "RESULT: STRESS TEST SUITE FAILED"

    exit 1

else

    echo
    echo "RESULT: ALL STRESS TESTS PASSED"

    exit 0

fi
