#!/usr/bin/env bash
# Exercise scripts/verify-firmware.sh positive and negative gates with synthetic archives.
# Runs locally with zero Docker, QEMU or physical device dependencies.
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT

make_synthetic_uimage() {
    python3 - "$1" "${2:-0x27051956}" "${3:-0x80000000}" "${4:-0x802e12e0}" "${5:-1024}" <<'PY'
import struct, sys, zlib
out = sys.argv[1]
magic = int(sys.argv[2], 0)
load = int(sys.argv[3], 0)
ep = int(sys.argv[4], 0)
payload_len = int(sys.argv[5], 0)
payload = b"\x5d\x00\x00\x80\x00" + b"\x00" * (payload_len - 5)
dcrc = zlib.crc32(payload) & 0xFFFFFFFF
hdr = bytearray(struct.pack(">IIIIIIIBBBB32s", magic, 0, 1700000000, len(payload), load, ep, dcrc, 5, 5, 2, 3, b"Linux 6.18"))
hcrc = zlib.crc32(hdr) & 0xFFFFFFFF
struct.pack_into(">I", hdr, 4, hcrc)
open(out, "wb").write(hdr + payload)
PY
}

make_synthetic_rootfs() {
    python3 - "$1" "${2:-0x73717368}" "${3:-4}" "${4:-262144}" "${5:-4096}" <<'PY'
import struct, sys
out = sys.argv[1]
magic = int(sys.argv[2], 0)
comp = int(sys.argv[3], 0)
blk = int(sys.argv[4], 0)
total = int(sys.argv[5], 0)
sb = struct.pack("<IIIIIHHHHHH", magic, 10, 1700000000, blk, 0, comp, 18, 0, 1, 4, 0)
open(out, "wb").write(sb + b"\x00" * (total - len(sb)))
PY
}

pack_tar() {
    local dir=$1 tar_out=$2
    (
        cd "$dir"
        : > md5.txt
        for f in fwu.sh fwu_ver rootfs uImage; do
            [[ -f "$f" ]] && md5sum "$f" >> md5.txt
        done
        tar -cf "$tar_out" fwu.sh fwu_ver md5.txt rootfs uImage
    )
}

expect_fail() {
    local name=$1
    shift
    if "$ROOT/scripts/verify-firmware.sh" "$@" >/dev/null 2>&1; then
        echo "FAIL: verify-firmware.sh unexpectedly succeeded for: $name" >&2
        exit 1
    fi
    echo "  ok (rejected): $name"
}

# Build valid synthetic fixture
good="$work/good"
mkdir -p "$good"
printf '#!/bin/sh\nexit 0\n' > "$good/fwu.sh"
printf 'openwrt-test\n' > "$good/fwu_ver"
make_synthetic_uimage "$good/uImage"
make_synthetic_rootfs "$good/rootfs"
printf '802e12e0 T kernel_entry\n' > "$work/System.map"
pack_tar "$good" "$work/good.tar"

echo "== Positive verification =="
"$ROOT/scripts/verify-firmware.sh" --system-map "$work/System.map" "$work/good.tar"

echo "== Negative gates =="
# 1. Credential file beside tarball
touch "$work/root-password-test.txt"
expect_fail "credential file beside tarball" "$work/good.tar"
rm "$work/root-password-test.txt"

# 2. Entry point mismatch vs System.map
printf '80000000 T kernel_entry\n' > "$work/bad.map"
expect_fail "uImage entry point mismatch" --system-map "$work/bad.map" "$work/good.tar"

# 3. Bad uImage magic
d="$work/bad_magic"; cp -a "$good" "$d"
make_synthetic_uimage "$d/uImage" 0xdeadbeef
pack_tar "$d" "$work/bad_magic.tar"
expect_fail "bad uImage magic" "$work/bad_magic.tar"

# 4. Wrong load address
d="$work/bad_load"; cp -a "$good" "$d"
make_synthetic_uimage "$d/uImage" 0x27051956 0x80100000
pack_tar "$d" "$work/bad_load.tar"
expect_fail "wrong uImage load address" "$work/bad_load.tar"

# 5. Oversized uImage (> 1,359,872)
d="$work/big_k"; cp -a "$good" "$d"
make_synthetic_uimage "$d/uImage" 0x27051956 0x80000000 0x802e12e0 1359873
pack_tar "$d" "$work/big_k.tar"
expect_fail "oversized uImage" "$work/big_k.tar"

# 6. Bad rootfs magic
d="$work/bad_rf"; cp -a "$good" "$d"
make_synthetic_rootfs "$d/rootfs" 0x12345678
pack_tar "$d" "$work/bad_rf.tar"
expect_fail "bad rootfs magic" "$work/bad_rf.tar"

# 7. Oversized rootfs (> 2,572,288)
d="$work/big_rf"; cp -a "$good" "$d"
make_synthetic_rootfs "$d/rootfs" 0x73717368 4 262144 2572289
pack_tar "$d" "$work/big_rf.tar"
expect_fail "oversized rootfs" "$work/big_rf.tar"

# 8. Corrupted md5.txt
d="$work/bad_md5"; cp -a "$good" "$d"
pack_tar "$d" "$work/tmp.tar"
printf '00000000000000000000000000000000  uImage\n' > "$d/md5.txt"
(cd "$d" && tar -cf "$work/bad_md5.tar" fwu.sh fwu_ver md5.txt rootfs uImage)
expect_fail "corrupted md5.txt" "$work/bad_md5.tar"

# 9. Missing member
d="$work/missing"; cp -a "$good" "$d"
(cd "$d" && tar -cf "$work/missing.tar" fwu.sh fwu_ver md5.txt uImage)
expect_fail "missing rootfs archive member" "$work/missing.tar"

echo "All positive and negative firmware gate tests passed."
