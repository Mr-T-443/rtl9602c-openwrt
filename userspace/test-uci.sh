#!/usr/bin/env bash
set -euxo pipefail
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
printf "config test 'fixture'\n\toption mode 'unknown'\n" > "$work/xpon"
uci() {
    qemu-mips-static ./uci-mips -c "$work" -t "$work/delta" "$@"
}
mkdir "$work/delta"
test "$(uci get xpon.fixture.mode)" = unknown
uci set xpon.fixture.mode=EPON
uci commit xpon
test "$(uci get xpon.fixture.mode)" = EPON
uci set xpon.fixture.mode=GPON
uci revert xpon
test "$(uci get xpon.fixture.mode)" = EPON
echo 'Read, set, commit and revert passed under QEMU.'
