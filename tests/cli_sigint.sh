#!/usr/bin/env bash
# Starts the CLI with a long animation, interrupts it with SIGINT and verifies
# that it drains the writer and exits cleanly (the run() interrupt path).
set -u

exe="$1"
out="$2"

"$exe" -s 64x64 --maxiter 8 --fps 100 --duration 3000 -o "$out" >"$out.log" 2>"$out.err" &
pid=$!
sleep 1
kill -INT "$pid" 2>/dev/null
wait "$pid"
status=$?

cat "$out.log"
rm -f "$out" "$out.log" "$out.err"

if [ "$status" -ne 0 ]; then
    echo "the CLI did not exit cleanly after SIGINT (status $status)" >&2
    exit 1
fi
