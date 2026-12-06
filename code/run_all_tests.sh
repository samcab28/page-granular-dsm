
#!/usr/bin/env bash

set -uo pipefail

# ============================================================
# Configuration
# ============================================================

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TEST_DIR="${PROJECT_DIR}/tests"
RESULTS_DIR="${PROJECT_DIR}/results"
TIMESTAMP="$(date +%Y%m%d_%H%M%S)"
LOG_DIR="${RESULTS_DIR}/tests_${TIMESTAMP}"

TEST_TIMEOUT="${TEST_TIMEOUT:-600}"

TOTAL=0
PASSED=0
FAILED=0

FAILED_TESTS=()

# ============================================================
# Environment preparation
# ============================================================

cd "$PROJECT_DIR" || exit 1

mkdir -p "$LOG_DIR"

exec > >(tee "$LOG_DIR/summary.log") 2>&1

START_TIME=$(date +%s)

echo "============================================================"
echo " PROJECT 3 - AUTOMATED TEST SUITE"
echo "============================================================"
echo "Date: $(date)"
echo "Project: $PROJECT_DIR"
echo "Timeout: $TEST_TIMEOUT seconds per test"
echo "Logs: $LOG_DIR"
echo

# ============================================================
# Environment information
# ============================================================

{
    echo "Kernel:"
    uname -a

    echo
    echo "GCC:"
    gcc --version

    echo
    echo "Make:"
    make --version

    echo
    echo "Git commit:"
    git rev-parse HEAD

    echo
    echo "Git branch:"
    git branch --show-current
} > "$LOG_DIR/environment.log" 2>&1

# ============================================================
# Clean previous compilation
# ============================================================

echo "[1/3] Cleaning project..."

if ! make clean 2>&1 | tee "$LOG_DIR/clean.log"; then
    echo "[ERROR] Cleaning failed."
    exit 1
fi

# ============================================================
# Compile project
# ============================================================

# ============================================================
# Compile project and test binaries
# ============================================================

echo
echo "[2/3] Compiling project and test binaries..."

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
# Execute all individual test scripts
# ============================================================

echo
echo "[3/3] Running test scripts..."
echo

shopt -s nullglob

TEST_FILES=("$TEST_DIR"/t_*.sh)

if [ "${#TEST_FILES[@]}" -eq 0 ]; then
    echo "[ERROR] No test scripts found."
    exit 1
fi

for TEST_PATH in "${TEST_FILES[@]}"; do

    TEST_NAME="$(basename "$TEST_PATH")"

    TOTAL=$((TOTAL + 1))

    echo "------------------------------------------------------------"
    echo "Running: $TEST_NAME"
    echo "------------------------------------------------------------"

    TEST_START=$(date +%s)

    timeout --kill-after=10s "${TEST_TIMEOUT}s" \
        bash "$TEST_PATH" 2>&1 | \
        tee "$LOG_DIR/${TEST_NAME%.sh}.log"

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

    echo

done

# ============================================================
# Final summary
# ============================================================

END_TIME=$(date +%s)
TOTAL_DURATION=$((END_TIME - START_TIME))

echo "============================================================"
echo " TEST RESULTS"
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
    echo "RESULT: TEST SUITE FAILED"

    exit 1

else

    echo
    echo "RESULT: ALL TESTS PASSED"

    exit 0

fi
