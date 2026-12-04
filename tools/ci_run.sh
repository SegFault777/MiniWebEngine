#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# CI helper: run a command, show its output, and on failure repeat the last lines as a GitHub annotation (the job log itself is
# not reachable from the API, annotations are).  Usage: sh tools/ci_run.sh COMMAND [ARGS...]
out=$(mktemp)
"$@" >"$out" 2>&1; rc=$?
cat "$out"
if [ $rc -ne 0 ]; then
  msg=$(tail -n 40 "$out" | sed 's/%/%25/g' | awk '{printf "%s%%0A", $0}')
  echo "::error title=exit $rc::${msg}"
fi
rm -f "$out"
exit $rc
