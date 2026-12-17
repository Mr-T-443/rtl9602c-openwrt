#!/usr/bin/env bash
set -euo pipefail
socket=/tmp/ubus-lab.sock
qemu-mips-static ./ubusd-mips -s "$socket" &
daemon=$!
trap 'kill "$daemon" 2>/dev/null || true; wait "$daemon" || true' EXIT
for i in {1..50}; do
    if [[ -S "$socket" ]]; then break; fi
    sleep 0.1
done
test -S "$socket"
timeout 10 qemu-mips-static ./ubus-mips -s "$socket" list | grep -Fx 'ubus'
