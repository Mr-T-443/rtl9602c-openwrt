#!/usr/bin/env bash
# Probe the pinned ODI uClibc-ng toolchain capabilities (static vs shared, libs, headers).
set -euo pipefail
export PATH=/opt/oss/bin:$PATH
cc=mips-linux-uclibc-gcc
sysroot=$("$cc" -print-sysroot)

echo "=== Toolchain identity ==="
"$cc" -v 2>&1 | grep -E '^(Configured with:|Thread model:|gcc version )'
echo "Sysroot: $sysroot"

echo "=== Sysroot libraries ==="
find "$sysroot" -maxdepth 3 \( -name '*.a' -o -name '*.so*' -o -name 'ld-*' \) | sort

echo "=== Shared runtime library ISA audit and size ==="
for so in "$sysroot/lib/ld-uClibc-1.0.59.so" "$sysroot/lib/libuClibc-1.0.59.so"; do
    if [[ -f "$so" ]]; then
        isa-audit "$so"
        isa-allowlist "$so"
        raw=$(stat -c %s "$so")
        xz=$(xz -9 -c "$so" | wc -c)
        printf '  %-24s raw=%7d bytes  xz-9=%7d bytes\n' "$(basename "$so")" "$raw" "$xz"
    fi
done

echo "=== Key headers ==="
for hdr in shadow.h crypt.h dlfcn.h sys/epoll.h sys/timerfd.h sys/eventfd.h sys/signalfd.h sys/inotify.h; do
    if [[ -f "$sysroot/usr/include/$hdr" ]]; then
        echo "  present: $hdr"
    else
        echo "  missing: $hdr"
    fi
done

echo "=== Dynamic link probe ==="
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
printf 'int main(void) { return 0; }\n' > "$work/probe.c"
if "$cc" -Os -march=mips2 -mno-branch-likely -mdivide-breaks -mabi=32 -msoft-float -EB \
        "$work/probe.c" -o "$work/probe-dyn" 2>"$work/dyn.err"; then
    echo "Dynamic linking: SUPPORTED"
    mips-linux-uclibc-readelf -l "$work/probe-dyn" | grep -E 'INTERP|Requesting' || true
    isa-audit "$work/probe-dyn"
    isa-allowlist "$work/probe-dyn"
else
    echo "Dynamic linking: UNAVAILABLE (static-only sysroot)"
    head -n 10 "$work/dyn.err"
fi
