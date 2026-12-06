#!/bin/sh
# Runs every tests/t_*.sh under a global time limit. Each test exits 0 on success.
set -u
cd "$(dirname "$0")/.." || exit 1
if command -v timeout >/dev/null 2>&1; then TMO="timeout ${TEST_TIMEOUT:-300}"
else TMO=""; echo "WARN: no 'timeout' (not GNU/Linux): no time limit; use 'make docker-test'"; fi
fail=0; n=0
for t in tests/t_*.sh; do
  [ -e "$t" ] || continue
  n=$((n+1))
  if $TMO sh "$t"; then echo "PASS $t"; else echo "FAIL $t"; fail=$((fail+1)); fi
done
echo "tests: $n run, $fail failed"
[ "$fail" -eq 0 ]
