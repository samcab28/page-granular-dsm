#!/bin/sh
# Phase 4: 100 barrier generations for N=1,2,4 (RT-04, barrier half), misuse, and abort wake-up.
set -u
B=${BIN:-bin}; M=$B/dsm_manager; T=$B/t_04_barrier
D=$(mktemp -d); trap 'kill $(jobs -p) 2>/dev/null; rm -rf "$D"' EXIT
fail() { echo "FAIL: $*"; exit 1; }
export DSM_TIMEOUT_MS=${DSM_TIMEOUT_MS:-8000}

start_mgr() { # N PAGES
  rm -f "$D/mout"; mkfifo "$D/mout"
  $M --nodes $1 --pages $2 --log "$D/mgr.csv" > "$D/mout" & MP=$!
  read -r _ PORT < "$D/mout" || fail "manager did not start"
}

for N in 1 2 4; do
  start_mgr $N 1
  $T loop 127.0.0.1 $PORT $N >/dev/null || fail "N=$N workers"
  wait $MP || fail "N=$N manager rc $?"
  [ "$(grep -c ',barrier_release,id=0 ' "$D/mgr.csv")" -eq 100 ] || fail "N=$N: want 100 releases of id 0"
  [ "$(grep -c ',barrier_release,id=1 ' "$D/mgr.csv")" -eq 20 ] || fail "N=$N: want 20 releases of id 1"
  # every release comes after the N arrivals of its generation
  awk -F, 'NR>1 && $8=="barrier_arrive" { split($9,a,"[= ]"); n[a[2]","a[4]]++ }
           NR>1 && $8=="barrier_release" { split($9,a,"[= ]"); if (n[a[2]","a[4]] != '$N') { print "early release " $9; bad=1 } }
           END { exit bad }' "$D/mgr.csv" || fail "N=$N: release before all arrivals"
done

start_mgr 1 1
$T misuse 127.0.0.1 $PORT 1 >/dev/null || fail "misuse"
wait $MP || fail "misuse: manager rc $?"

# A node dies while the other waits in the barrier: the waiter must fail promptly, not sit out the timeout.
rm -f "$D/go" "$D/out"; mkfifo "$D/go" "$D/out"
DSM_TIMEOUT_MS=30000
export DSM_TIMEOUT_MS
start_mgr 2 1
$T die 127.0.0.1 $PORT 2 1 < "$D/go" & PD=$!
$T wait 127.0.0.1 $PORT 2 0 0 > "$D/out" 2>/dev/null & PW=$!
exec 5<>"$D/go" 7<>"$D/out"
read -r line <&7; [ "$line" = ENTERING ] || fail "waiter did not start: $line"
t0=$(date +%s)
echo go >&5; exec 5>&-
wait $PD; wait $PW; rw=$?
wait $MP; rm_=$?
t1=$(date +%s)
[ "$rw" -eq 1 ] || fail "waiter rc $rw (want 1: barrier failed)"
[ "$rm_" -eq 1 ] || fail "manager rc $rm_ (want 1: session aborted)"
[ $((t1 - t0)) -le 5 ] || fail "waiter took $((t1 - t0))s to learn of the abort"
exec 7>&-
echo "t_04_barrier OK"
