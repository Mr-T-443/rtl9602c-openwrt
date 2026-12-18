#!/usr/bin/env bash
# Cross-compile static read-only-SquashFS-safe /sbin/passwd for Lexra RLX5281.
set -euo pipefail
export PATH=/opt/oss/bin:$PATH

SRC_DIR=${SRC_DIR:-../userspace/odi-passwd}
OUT_BIN=${OUT_BIN:-passwd-mips}

cc=mips-linux-uclibc-gcc
strip=mips-linux-uclibc-strip
sysroot=/opt/oss/mips-linux-uclibc/sysroot

crypt_lib=()
if find "$sysroot" -name 'libcrypt.a' | grep -q .; then
    crypt_lib=(-lcrypt)
fi

cflags=(
    -std=c11 -Os
    -march=mips2 -mno-branch-likely -mdivide-breaks
    -fno-isolate-erroneous-paths-dereference -fno-isolate-erroneous-paths-attribute
    -mabi=32 -msoft-float -EB
    -fomit-frame-pointer -fno-unwind-tables -fno-asynchronous-unwind-tables
    -ffunction-sections -fdata-sections
    -Wall -Wextra -Werror
)
ldflags=(-static -Wl,--gc-sections -Wl,--build-id=none -Wl,-z,noexecstack)

"$cc" "${cflags[@]}" "$SRC_DIR/passwd.c" "${ldflags[@]}" "${crypt_lib[@]}" -o "$OUT_BIN"
"$strip" --strip-all --remove-section=.comment --remove-section=.note "$OUT_BIN"
mips-linux-uclibc-readelf -h "$OUT_BIN"
isa-audit "$OUT_BIN"
isa-allowlist "$OUT_BIN"
stat -c 'odi-passwd MIPS executable: %s bytes' "$OUT_BIN"
