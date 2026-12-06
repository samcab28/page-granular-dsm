#!/bin/sh
# Phase 2 (RT-01): registration, validation, late join, registration timeout, loss of a node.
# No sleep anywhere: synchronization is by FIFOs, wait and blocking reads.
set -u
B=${BIN:-bin}; M=$B/dsm_manager; P=$B/t_02_session
D=$(mktemp -d); trap 'kill $(jobs -p) 2>/dev/null; rm -rf "$D"' EXIT
fail() { echo "FAIL: $*"; exit 1; }
expect() { [ "$2" = "$3" ] || fail "$1: got '$2', want '$3'"; }

start_mgr() { # N PAGES [extra opts] -> sets MPID, PORT
  n=$1; pg=$2; shift 2
  rm -f "$D/mout"; mkfifo "$D/mout"
  $M --nodes "$n" --pages "$pg" --log "$D/mgr.csv" "$@" > "$D/mout" & MPID=$!
  read -r _ PORT < "$D/mout" || fail "manager did not start"
}

# --- manager argument validation
for a in "--nodes 0 --pages 1" "--nodes 5 --pages 1" "--nodes 1 --pages 0" "--nodes 1 --pages 257" \
         "--nodes 1 --pages 1 --port 70000" "--nodes x --pages 1" "--nodes 1 --pages 1 --bogus 1" "--nodes 1"; do
  $M $a >/dev/null 2>&1; expect "manager args '$a'" $? 2
done

# --- library-side validation (no connection attempted)
for a in "127.0.0.1 9 5 0" "127.0.0.1 9 0 0" "127.0.0.1 9 2 2" "127.0.0.1 9 2 -1" "127.0.0.1 0 1 0"; do
  $P lib $a >/dev/null 2>&1; expect "DSM_init args '$a'" $? 1
done

# --- happy path N=1,2,4 (concurrent workers, unordered)
for N in 1 2 4; do
  start_mgr $N 8
  pids=""; i=0
  while [ $i -lt $N ]; do $P lib 127.0.0.1 $PORT $N $i > "$D/o$i" & pids="$pids $!"; i=$((i+1)); done
  for p in $pids; do wait $p || fail "N=$N worker rc"; done
  wait $MPID; expect "N=$N manager rc" $? 0
  i=0; while [ $i -lt $N ]; do grep -q "^OK nid=$i pages=8$" "$D/o$i" || fail "N=$N worker $i output"; i=$((i+1)); done
  grep -q ",session_end," "$D/mgr.csv" || fail "N=$N no session_end in log"
done
head -1 "$D/mgr.csv" | grep -q '^run_id,component,seq,t_ns,node_id,request_id,page_id,event,detail$' || fail "csv header"

# --- manager-side validation: bad ids / counts / junk do not break the session
start_mgr 2 4
expect "raw nid out of range" "$($P raw 127.0.0.1 $PORT 2 7)" "ERROR code=1"
expect "raw nodes mismatch"   "$($P raw 127.0.0.1 $PORT 3 0)" "ERROR code=3"
expect "junk header"          "$($P junk 127.0.0.1 $PORT)" "EOF"
$P lib 127.0.0.1 $PORT 2 0 > "$D/a0" & p0=$!
$P lib 127.0.0.1 $PORT 2 0 > "$D/b0" 2>"$D/b0e" & p0b=$!   # duplicate id: exactly one of the two must lose
$P lib 127.0.0.1 $PORT 2 1 > "$D/a1" & p1=$!
wait $p1; r1=$?; wait $p0; ra=$?; wait $p0b; rb=$?
expect "valid node 1" $r1 0
[ $((ra + rb)) -eq 1 ] || fail "duplicate: rc $ra,$rb (want exactly one failure)"
cat "$D/b0e" "$D/a0" >/dev/null; wait $MPID; expect "manager rc after rejects" $? 0
grep -q ",reject," "$D/mgr.csv" || fail "rejects not logged"

# --- late join rejected; session unaffected
rm -f "$D/hold" "$D/out0"; mkfifo "$D/hold" "$D/out0"
start_mgr 1 4
$P lib 127.0.0.1 $PORT 1 0 hold < "$D/hold" > "$D/out0" & p0=$!   # redirect order matters: hold first
exec 5> "$D/hold"; read -r line < "$D/out0"; expect "late: first worker" "$line" "OK nid=0 pages=4"
expect "late join" "$($P raw 127.0.0.1 $PORT 1 0)" "ERROR code=5"
echo go >&5; exec 5>&-
wait $p0; expect "late: worker rc" $? 0; wait $MPID; expect "late: manager rc" $? 0

# --- registration timeout: N=2 but only one worker shows up
start_mgr 2 4 --timeout-ms 300
$P lib 127.0.0.1 $PORT 2 0 >/dev/null 2>"$D/te" & p0=$!
wait $p0; expect "timeout: worker rc" $? 1
wait $MPID; expect "timeout: manager rc" $? 1
grep -q "session aborted" "$D/te" || fail "timeout: worker message: $(cat "$D/te")"

# --- a node dies after the session started: manager aborts, never hangs
rm -f "$D/h0" "$D/h1" "$D/o0" "$D/o1"; mkfifo "$D/h0" "$D/h1" "$D/o0" "$D/o1"
start_mgr 2 4
$P lib 127.0.0.1 $PORT 2 0 hold < "$D/h0" > "$D/o0" & p0=$!
$P lib 127.0.0.1 $PORT 2 1 hold < "$D/h1" > "$D/o1" & p1=$!
exec 5<>"$D/h0" 6<>"$D/h1" 7<>"$D/o0" 8<>"$D/o1"   # <> never blocks on a FIFO: both workers can open theirs
read -r _ <&7; read -r _ <&8
kill -9 $p1; wait $p1 2>/dev/null
wait $MPID; expect "loss: manager rc" $? 1
grep -q ",abort," "$D/mgr.csv" || fail "loss: abort not logged"
echo go >&5; wait $p0; r=$?; [ $r -eq 0 ] || [ $r -eq 3 ] || fail "loss: survivor rc $r"
exec 5>&- 6>&- 7>&- 8>&-
echo "t_02_session OK"
