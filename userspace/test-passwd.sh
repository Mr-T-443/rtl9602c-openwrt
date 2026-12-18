#!/usr/bin/env bash
# End-to-end test for odi-passwd (host or QEMU MIPS): set SHA-512, clear (-d), lock (-l), unlock (-u), mismatch rejection.
set -euo pipefail

BIN=${1:-./passwd-mips}
RUNNER=${RUNNER-qemu-mips-static}
[[ -x "$BIN" ]] || { echo "missing binary: $BIN" >&2; exit 1; }

run_bin() {
    if [[ -n "$RUNNER" ]]; then
        "$RUNNER" "$BIN" "$@"
    else
        "$BIN" "$@"
    fi
}

work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
shf="$work/shadow"
export ODI_SHADOW_PATH="$shf"

# 1. Set SHA-512 password on fresh file
printf 'OpenWrtTest1!\nOpenWrtTest1!\n' | run_bin root 2>/dev/null
grep -Eq '^root:\$6\$[^:]{8,}:0:0:99999:7:::$' "$shf"
mode=$(stat -c '%a' "$shf")
[[ "$mode" == "600" ]] || { echo "FAIL: shadow mode $mode != 600" >&2; exit 1; }
echo "  [PASS] set SHA-512 password atomically (mode 600)"

# 2. Reject mismatched passwords without corrupting shadow
before=$(cat "$shf")
! printf 'abc\nxyz\n' | run_bin root 2>/dev/null
[[ "$(cat "$shf")" == "$before" ]]
echo "  [PASS] mismatched password rejected cleanly"

# 3. Clear password (-d) -> OpenWrt blank password
run_bin -d root 2>/dev/null
grep -Fxq 'root::0:0:99999:7:::' "$shf"
echo "  [PASS] passwd -d clears root password to blank"

# 4. Lock (-l) and unlock (-u)
run_bin -l root 2>/dev/null
grep -Fxq 'root:!:0:0:99999:7:::' "$shf"
run_bin -u root 2>/dev/null
grep -Fxq 'root::0:0:99999:7:::' "$shf"
echo "  [PASS] passwd -l / -u lock and unlock work cleanly"
