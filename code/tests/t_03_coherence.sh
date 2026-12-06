#!/bin/sh
# Phase 3 (RT-02 + contention): real manager and workers; then audit the manager log with awk.
set -u
B=${BIN:-bin}; M=$B/dsm_manager; T=$B/t_03_coherence
D=$(mktemp -d); trap 'kill $(jobs -p) 2>/dev/null; rm -rf "$D"' EXIT
fail() { echo "FAIL: $*"; exit 1; }
export DSM_TIMEOUT_MS=${DSM_TIMEOUT_MS:-6000}

# Log audit: (1) a WRITE grant comes after every INV_ACK (or BYE) of its invalidations of its invalidations; (2) replaying grants/releases never
# shows a writer next to anyone else; (3) page versions published increase by exactly one.
audit() {
  awk -F, 'NR>1 {
    ev=$8; node=$5; req=$6; pg=$7
    if (ev=="invalidate") { split($9,a,"[= ]"); inv[a[2]","req","node]=1 }
    else if (ev=="inv_ack") { split($9,a,"[= ]"); acked[a[2]","req","node]=1 }
    else if (ev=="bye") gone[node]=1          # leaving counts as the ACK it will never send
    else if (ev=="grant") {
      m = ($9 ~ /^mode=W/) ? "W" : "R"
      if (m=="W") for (k in inv) { split(k,b,","); if (b[1]==node && b[2]==req && !(k in acked) && !gone[b[3]]) { print "grant before ACK: " k; bad=1 } }
      if (m=="W" && cnt[pg]>0)  { print "writer granted with " cnt[pg] " active on page " pg; bad=1 }
      if (m=="R" && wr[pg])     { print "reader granted during a writer on page " pg; bad=1 }
      cnt[pg]++; hm[pg","node]=m; if (m=="W") wr[pg]=1
    } else if (ev=="release") { if (hm[pg","node]=="W") wr[pg]=0; cnt[pg]--; delete hm[pg","node] }
    else if (ev=="publish") { split($9,a,"="); if (a[2]!=ver[pg]+1) { print "version jump on page " pg; bad=1 } ver[pg]=a[2] }
  } END { exit bad }' "$1"
}

run() { # name nodes pages
  rm -f "$D/mout"; mkfifo "$D/mout"
  $M --nodes $2 --pages $3 --log "$D/$1.csv" > "$D/mout" & MP=$!
  read -r _ PORT < "$D/mout" || fail "$1: manager did not start"
  $T 127.0.0.1 $PORT $1 || fail "$1: workers failed"
  wait $MP || fail "$1: manager rc $?"
  audit "$D/$1.csv" || { cp "$D/$1.csv" "${KEEP:-/dev/null}"; fail "$1: log audit"; }
}

run s1 3 2
grep -q ",invalidate," "$D/s1.csv" || fail "s1: no invalidation logged"
grep -q "^.*,grant,mode=R ver=[0-9]* data=0" "$D/s1.csv" || fail "s1: cache hit (grant without data) never happened"
run s3 4 2
[ "$(grep -c ',publish,' "$D/s3.csv")" -eq 400 ] || fail "s3: expected 400 publications"
run misuse 1 2
echo "t_03_coherence OK"
