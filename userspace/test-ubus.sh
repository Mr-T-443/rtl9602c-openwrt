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
client() {
    timeout 10 qemu-mips-static ./ubus-mips -s "$socket" -t 3 "$@"
}
client list
client listen xpon.fixture > /tmp/events &
listener=$!
for i in {1..10}; do
    sleep 0.1
    client send xpon.fixture '{"state":"O5"}'
    if grep -q 'O5' /tmp/events; then break; fi
done
wait "$listener"
grep -F 'xpon.fixture' /tmp/events | grep -F 'O5'
