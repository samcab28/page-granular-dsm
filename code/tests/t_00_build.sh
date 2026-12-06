#!/bin/sh
# Phase 0: artifacts exist and the manager rejects a call without required options (usage, exit 2).
set -u
[ -x bin/dsm_manager ] && [ -f bin/libdsm.a ] || exit 1
bin/dsm_manager >/dev/null 2>&1; [ "$?" -eq 2 ]
