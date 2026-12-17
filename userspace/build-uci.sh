#!/usr/bin/env bash
# Run inside the pinned ODI uClibc toolchain container.
set -euo pipefail
export PATH=/opt/oss/bin:$PATH
cc=mips-linux-uclibc-gcc
cflags=(-Os -march=mips2 -mno-branch-likely -mdivide-breaks -fno-isolate-erroneous-paths-dereference -fno-isolate-erroneous-paths-attribute -mabi=32 -msoft-float -EB
        -Wall -Wextra -Werror -Wno-unused-parameter -std=gnu99 -I. -Iuci
        -ffunction-sections -fdata-sections)
# Both optional debug settings in uci_config.h.in are off.
printf '/* Release defaults */\n' > uci/uci_config.h
"$cc" "${cflags[@]}" '-DUCI_PREFIX="/usr"' -static -Wl,--gc-sections \
    uci/{cli,libuci,file,util,delta,parse,blob}.c \
    libubox/{blob,blobmsg,utils}.c -o uci-mips
mips-linux-uclibc-strip uci-mips
mips-linux-uclibc-readelf -h uci-mips
isa-audit uci-mips
isa-allowlist uci-mips
stat -c 'UCI executable: %s bytes' uci-mips
