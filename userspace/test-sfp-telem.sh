#!/usr/bin/env bash
# End-to-end QEMU MIPS functional test for sfp-telem-mips (oneshot JSONL + HTTP + mock SNTP).
set -euo pipefail
BIN=${1:-./sfp-telem-mips}
[[ -x "$BIN" ]] || { echo "missing binary: $BIN" >&2; exit 1; }
exec python3 ../tests/test-sfp-telem.py --runner qemu-mips-static "$BIN"
