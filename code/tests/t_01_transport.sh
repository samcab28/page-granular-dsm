#!/bin/sh
# Phase 1 (RT-05 at transport level): same results with unlimited and 1..7-byte I/O.
set -u
[ -x bin/t_01_transport ] || exit 1
for c in "" 1 2 3 4 5 6 7; do
  DSM_IO_CHUNK=$c bin/t_01_transport >/dev/null || { echo "failed with DSM_IO_CHUNK='$c'"; exit 1; }
done
