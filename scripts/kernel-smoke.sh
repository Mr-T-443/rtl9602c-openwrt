#!/usr/bin/env bash
# Exercise OpenWrt generic patches before ODI platform patches in an isolated CI checkout.
set -euo pipefail
cd "$(dirname "$0")/.."
ow=build/openwrt
odi=build/odi-oss
tree="$odi/kernel/618/mainline"
generic="$ow/target/linux/generic"
test ! -e "$tree"
"$odi/kernel/618/fetch.sh"
cp -a "$generic/files/." "$tree/"
for group in backport pending hack; do
    "$ow/scripts/patch-kernel.sh" "$tree" "$generic/$group-6.18"
done
cp port/rtl9602c/patches-6.18/*.patch "$odi/kernel/618/patches/"
# The ODI kernel builder applies the platform patches and overlay after this step.
cp "$ow/target/linux/rtl9602c/config-6.18" "$odi/kernel/618/config"
make -C "$odi" kernel
out="$odi/build/kernel-618"

grep -Fx CONFIG_MACH_RTL8686=y "$out/config"
grep -Fx CONFIG_CPU_R3000=y "$out/config"
grep -Fx CONFIG_CPU_BIG_ENDIAN=y "$out/config"
for feature in EPOLL TIMERFD INOTIFY_USER EVENTFD SIGNALFD ODI_NIC ODI_SWITCH \
               SQUASHFS SQUASHFS_XZ JFFS2_FS TMPFS SHMEM DEVTMPFS UNIX PACKET; do
    grep -Fx "CONFIG_$feature=y" "$out/config"
done

echo "--- optional kernel flags ---"
for opt in OVERLAY_FS MODULES IPV6; do
    grep -E "^(CONFIG_${opt}=|# CONFIG_${opt} is not set)" "$out/config" || echo "CONFIG_${opt} (unset)"
done

echo "--- compiler warnings in build.log ---"
warnings=$(grep -n "warning:" "$out/build.log" || true)
warn_total=0
warn_other=0
if [[ -n "$warnings" ]]; then
    echo "$warnings"
    warn_total=$(printf '%s\n' "$warnings" | wc -l)
    other=$(printf '%s\n' "$warnings" | grep -v "'retain' attribute ignored" || true)
    if [[ -n "$other" ]]; then
        warn_other=$(printf '%s\n' "$other" | wc -l)
        echo "--- non-retain warnings ($warn_other) ---"
        echo "$other"
    fi
    echo "Total warning lines: $warn_total (non-retain: $warn_other)"
else
    echo "None"
fi

echo "--- uImage header and entry point check ---"
entry=$(sed -n 's/^\([0-9a-f]*\) T kernel_entry$/\1/p' "$out/System.map")
test -n "$entry"
python3 - "$out/uImage" "$entry" <<'PY'
import struct, sys
data = open(sys.argv[1], "rb").read(64)
magic, hcrc, ts, size, load, ep, dcrc, os_t, arch, img_t, comp = struct.unpack(">IIIIIIIBBBB", data[:32])
expected_ep = int(sys.argv[2], 16)
print(f"uImage magic=0x{magic:08x} size={size} load=0x{load:08x} ep=0x{ep:08x} arch={arch} comp={comp}")
assert magic == 0x27051956, f"bad uImage magic 0x{magic:08x}"
assert load == 0x80000000, f"unexpected load address 0x{load:08x}"
assert ep == expected_ep, f"uImage ep 0x{ep:08x} != System.map kernel_entry 0x{expected_ep:08x}"
assert size > 0 and size + 64 <= 1359872, f"uImage size {size + 64} out of range"
PY

echo "--- Lexra instruction checks on vmlinux ---"
img=$("$odi/toolchain/image.sh" oss)
read -r eret_count tne_count < <(docker run --rm -v "$PWD/$out:/k:ro" "$img" \
    bash -c 'export PATH=/opt/oss/bin:$PATH
             dis=$(mips-linux-uclibc-objdump -d /k/vmlinux)
             printf "%s %s\n" "$(printf "%s\n" "$dis" | grep -cw eret || true)" \
                              "$(printf "%s\n" "$dis" | grep -cw tne || true)"')
echo "vmlinux eret count: $eret_count, tne count: $tne_count"
test "$eret_count" -eq 0
test "$tne_count" -eq 0
"$odi/packages/isa-audit.sh" "$out/vmlinux"

size=$(stat -c %s "$out/uImage")
echo "Kernel uses $size of 1359872 bytes ($((1359872 - size)) free) on the reference layout."
((size > 0 && size <= 1359872))
if [[ -n "${GITHUB_STEP_SUMMARY:-}" ]]; then
    {
        echo "### Kernel smoke summary"
        echo "* uImage: \`$size\` / \`1359872\` bytes (\`$((1359872 - size))\` free)"
        echo "* kernel_entry: \`0x$entry\`"
        echo "* vmlinux eret / tne counts: \`$eret_count\` / \`$tne_count\`"
        echo "* build.log warnings: \`$warn_total\` total (\`$warn_other\` outside GCC 16 retain attribute)"
    } >> "$GITHUB_STEP_SUMMARY"
fi
