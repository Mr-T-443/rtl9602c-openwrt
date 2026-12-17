#!/usr/bin/env bash
# Cross-compile sfp-telem (JSONL telemetry + embedded HTML + SNTP client)
# for Lexra RLX5281 with size/cache optimization, toolchain capability probes,
# and mandatory isa-audit + isa-allowlist verification. Zero Python dependency.
set -euo pipefail
export PATH=/opt/oss/bin:$PATH

SRC_DIR=${SRC_DIR:-../userspace/sfp-telem}
HTML_FILE=${HTML_FILE:-../web/sfp-dashboard.html}
OUT_BIN=${OUT_BIN:-sfp-telem-mips}

cc=mips-linux-uclibc-gcc
strip=mips-linux-uclibc-strip

mkdir -p sfp-telem-build
sh "$SRC_DIR/embed_html.sh" "$HTML_FILE" sfp-telem-build/dashboard_gz.h

cflags=(
    -std=c11 -Os
    -march=mips2 -mno-branch-likely -mdivide-breaks
    -fno-isolate-erroneous-paths-dereference -fno-isolate-erroneous-paths-attribute
    -mabi=32 -msoft-float -EB
    -fomit-frame-pointer -fno-unwind-tables -fno-asynchronous-unwind-tables
    -ffunction-sections -fdata-sections
    -Wall -Wextra -Werror
    -Isfp-telem-build -I"$SRC_DIR"
)
ldflags=(-static -Wl,--gc-sections -Wl,--build-id=none -Wl,-z,noexecstack)

probe_c="sfp-telem-build/probe.c"
printf '#include <string.h>\nint main(int c, char **v){char b[16]; if(c>1) memcpy(b,v[1],4); return b[0]&0;}\n' > "$probe_c"

# Probe adjtimex() availability in pinned uClibc-ng sysroot.
printf '#include <sys/timex.h>\nint main(void){struct timex t; t.modes=ADJ_OFFSET_SINGLESHOT; return adjtimex(&t);}\n' > sfp-telem-build/p_tx.c
if "$cc" "${cflags[@]}" sfp-telem-build/p_tx.c "${ldflags[@]}" -o sfp-telem-build/p_tx 2>/dev/null; then
    cflags+=(-DHAVE_ADJTIMEX)
    echo "sfp-telem: enabled -DHAVE_ADJTIMEX"
fi

if "$cc" "${cflags[@]}" -flto=auto "$probe_c" "${ldflags[@]}" -flto=auto -o sfp-telem-build/p_lto 2>/dev/null \
   && isa-audit sfp-telem-build/p_lto >/dev/null 2>&1 \
   && isa-allowlist sfp-telem-build/p_lto >/dev/null 2>&1; then
    cflags+=(-flto=auto)
    ldflags+=(-flto=auto)
    echo "sfp-telem: enabled -flto=auto"
fi

if "$cc" "${cflags[@]}" -fstack-protector-strong "$probe_c" "${ldflags[@]}" -o sfp-telem-build/p_ssp 2>/dev/null \
   && isa-audit sfp-telem-build/p_ssp >/dev/null 2>&1 \
   && isa-allowlist sfp-telem-build/p_ssp >/dev/null 2>&1; then
    cflags+=(-fstack-protector-strong)
    echo "sfp-telem: enabled -fstack-protector-strong"
fi
rm -f sfp-telem-build/probe.c sfp-telem-build/p_tx.c sfp-telem-build/p_tx sfp-telem-build/p_lto sfp-telem-build/p_ssp

srcs=(
    "$SRC_DIR/main.c"
    "$SRC_DIR/collect_sys.c"
    "$SRC_DIR/collect_pon.c"
    "$SRC_DIR/json_fmt.c"
    "$SRC_DIR/sntp.c"
    "$SRC_DIR/http.c"
)

"$cc" "${cflags[@]}" "${srcs[@]}" "${ldflags[@]}" -o "$OUT_BIN"
"$strip" --strip-all --remove-section=.comment --remove-section=.note "$OUT_BIN"
mips-linux-uclibc-readelf -h "$OUT_BIN"
isa-audit "$OUT_BIN"
isa-allowlist "$OUT_BIN"
stat -c 'sfp-telem MIPS executable: %s bytes' "$OUT_BIN"
