
#!/usr/bin/env bash

set -uo pipefail

# ============================================================
# Configuration
# ============================================================

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TIMESTAMP="$(date +%Y%m%d_%H%M%S)"
LOG_DIR="${PROJECT_DIR}/results/full_validation_${TIMESTAMP}"

export ITERATIONS="${ITERATIONS:-100}"
export TEST_TIMEOUT="${TEST_TIMEOUT:-600}"

RUN_FUNCTIONAL="${RUN_FUNCTIONAL:-1}"
RUN_ASAN="${RUN_ASAN:-1}"
RUN_TSAN="${RUN_TSAN:-1}"
RUN_STRESS="${RUN_STRESS:-1}"
RUN_DOCKER="${RUN_DOCKER:-1}"

TOTAL=0
PASSED=0
FAILED=0
SKIPPED=0

FAILED_STAGES=()

cd "$PROJECT_DIR" || exit 1

mkdir -p "$LOG_DIR" || exit 1

exec > >(tee "$LOG_DIR/summary.log") 2>&1

START_TIME=$(date +%s)

# ============================================================
# Validate configuration
# ============================================================

if ! [[ "$ITERATIONS" =~ ^[1-9][0-9]*$ ]]; then
    echo "[ERROR] ITERATIONS must be a positive integer."
    exit 1
fi

if ! [[ "$TEST_TIMEOUT" =~ ^[1-9][0-9]*$ ]]; then
    echo "[ERROR] TEST_TIMEOUT must be a positive integer."
    exit 1
fi

for FLAG in \
    "$RUN_FUNCTIONAL" \
    "$RUN_ASAN" \
    "$RUN_TSAN" \
    "$RUN_STRESS" \
    "$RUN_DOCKER"; do

    if [[ "$FLAG" != "0" && "$FLAG" != "1" ]]; then
        echo "[ERROR] Execution flags must be 0 or 1."
        exit 1
    fi

done

# ============================================================
# Header
# ============================================================

echo "============================================================"
echo " PROJECT 3 - FULL VALIDATION SUITE"
echo "============================================================"
echo "Date: $(date)"
echo "Project: $PROJECT_DIR"
echo "Stress iterations: $ITERATIONS"
echo "Timeout: $TEST_TIMEOUT seconds per test"
echo "Logs: $LOG_DIR"
echo

# ============================================================
# Environment information
# ============================================================

{
    echo "Date:"
    date

    echo
    echo "Kernel:"
    uname -a

    echo
    echo "Operating system:"
    cat /etc/os-release

    echo
    echo "GCC:"
    gcc --version

    echo
    echo "Make:"
    make --version

    echo
    echo "Docker:"
    docker --version

    echo
    echo "Git commit:"
    git rev-parse HEAD

    echo
    echo "Git branch:"
    git branch --show-current

    echo
    echo "Git status:"
    git status --short

} > "$LOG_DIR/environment.log" 2>&1

# ============================================================
# Initialize CSV report
# ============================================================

CSV_FILE="$LOG_DIR/validation_results.csv"

echo "stage,status,exit_code,duration_seconds" > "$CSV_FILE"

# ============================================================
# Docker execution function
# ============================================================

run_docker() {

    if docker info > /dev/null 2>&1; then

        make docker-test

    else

        sudo make docker-test

    fi
}

# ============================================================
# Stage execution function
# ============================================================

run_stage() {

    local STAGE_NAME="$1"
    local ENABLED="$2"

    shift 2

    echo
    echo "============================================================"
    echo " STAGE: $STAGE_NAME"
    echo "============================================================"

    if [ "$ENABLED" -eq 0 ]; then

        SKIPPED=$((SKIPPED + 1))

        echo "[SKIPPED] $STAGE_NAME"

        printf '%s,SKIPPED,,0\n' \
            "$STAGE_NAME" >> "$CSV_FILE"

        return 0

    fi

    TOTAL=$((TOTAL + 1))

    local STAGE_START
    local STAGE_END
    local DURATION
    local STATUS
    local RESULT

    local PIPE_STATUS=()

    STAGE_START=$(date +%s)

    "$@" 2>&1 | tee "$LOG_DIR/${STAGE_NAME}.log"

    PIPE_STATUS=("${PIPESTATUS[@]}")

    STATUS="${PIPE_STATUS[0]}"

    if [ "${PIPE_STATUS[1]}" -ne 0 ]; then

        echo "[ERROR] Failed to write stage log."

        if [ "$STATUS" -eq 0 ]; then
            STATUS=1
        fi

    fi

    STAGE_END=$(date +%s)

    DURATION=$((STAGE_END - STAGE_START))

    if [ "$STATUS" -eq 0 ]; then

        PASSED=$((PASSED + 1))

        RESULT="PASS"

    else

        FAILED=$((FAILED + 1))

        FAILED_STAGES+=("$STAGE_NAME")

        RESULT="FAIL"

    fi

    echo
    echo "[$RESULT] $STAGE_NAME"
    echo "Exit code: $STATUS"
    echo "Duration: $DURATION seconds"

    printf '%s,%s,%s,%s\n' \
        "$STAGE_NAME" \
        "$RESULT" \
        "$STATUS" \
        "$DURATION" \
        >> "$CSV_FILE"

    return 0
}

# ============================================================
# Stage 1 - Functional tests
# ============================================================

run_stage \
    "01_functional" \
    "$RUN_FUNCTIONAL" \
    bash run_all_tests.sh

# ============================================================
# Stage 2 - ASan and UBSan
# ============================================================

run_stage \
    "02_asan_ubsan" \
    "$RUN_ASAN" \
    bash run_asan_tests.sh

# ============================================================
# Stage 3 - ThreadSanitizer
# ============================================================

run_stage \
    "03_tsan" \
    "$RUN_TSAN" \
    bash run_tsan_tests.sh

# ============================================================
# Stage 4 - Stress tests
# ============================================================

run_stage \
    "04_stress" \
    "$RUN_STRESS" \
    bash run_stress_tests.sh

# ============================================================
# Stage 5 - Docker validation
# ============================================================

run_stage \
    "05_docker" \
    "$RUN_DOCKER" \
    run_docker

# ============================================================
# Final summary
# ============================================================

END_TIME=$(date +%s)

TOTAL_DURATION=$((END_TIME - START_TIME))

echo
echo "============================================================"
echo " FULL VALIDATION RESULTS"
echo "============================================================"

echo "Executed stages : $TOTAL"
echo "Passed stages   : $PASSED"
echo "Failed stages   : $FAILED"
echo "Skipped stages  : $SKIPPED"
echo "Duration        : $TOTAL_DURATION seconds"
echo "CSV report      : $CSV_FILE"
echo "Logs            : $LOG_DIR"

if [ "$FAILED" -gt 0 ]; then

    echo
    echo "Failed stages:"

    printf '  - %s\n' "${FAILED_STAGES[@]}"

    echo
    echo "RESULT: FULL VALIDATION FAILED"

    exit 1

elif [ "$TOTAL" -eq 0 ]; then

    echo
    echo "RESULT: NO VALIDATION STAGES EXECUTED"

    exit 1

elif [ "$SKIPPED" -gt 0 ]; then

    echo
    echo "RESULT: ALL SELECTED VALIDATION STAGES PASSED"

    exit 0

else

    echo
    echo "RESULT: ALL VALIDATION STAGES PASSED"

    exit 0

fi
