#!/bin/sh
# Runs the integration scenarios REPS times and keeps the coordinator CSV of every run in
# results/raw/<scenario>_rep<r>.csv (plus results/environment.txt). Feed for scripts/plot.py.
# No sleep: each run is synchronized by the manager's "LISTENING" line and by wait.
set -eu
cd "$(dirname "$0")/.."
REPS=${REPS:-5}
OUT=results/raw
make -s all bin/t_03_coherence bin/t_04_barrier >/dev/null
rm -rf "$OUT"; mkdir -p "$OUT"
sh scripts/environment_id.sh > results/environment.txt
echo "reps=$REPS" >> results/environment.txt
export DSM_TIMEOUT_MS=${DSM_TIMEOUT_MS:-20000}
D=$(mktemp -d); trap 'rm -rf "$D"' EXIT

run() { # name nodes pages cmd...   (cmd gets host and port appended)
  name=$1; n=$2; pg=$3; shift 3
  rm -f "$D/f"; mkfifo "$D/f"
  bin/dsm_manager --nodes "$n" --pages "$pg" --log "$OUT/$name.csv" > "$D/f" & mp=$!
  read -r _ port < "$D/f"
  "$@" 127.0.0.1 "$port" "$n" >/dev/null 2>&1 || { echo "FAILED: $name"; exit 1; }
  wait $mp
}

r=1
while [ "$r" -le "$REPS" ]; do
  for n in 1 2 4; do
    run "barrier_N${n}_rep${r}" $n 1 sh -c 'bin/t_04_barrier loop "$1" "$2" "$3"' sh
  done
  run "coherence_s1_N3_rep${r}" 3 2 sh -c 'bin/t_03_coherence "$1" "$2" s1' sh
  run "contention_s3_N4_rep${r}" 4 2 sh -c 'bin/t_03_coherence "$1" "$2" s3' sh
  r=$((r + 1))
done
echo "collected $(ls "$OUT" | wc -l | tr -d ' ') logs in $OUT"
