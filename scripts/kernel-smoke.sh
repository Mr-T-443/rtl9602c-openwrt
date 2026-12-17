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
make -C "$odi" kernel
out="$odi/build/kernel-618"
grep -Fx CONFIG_MACH_RTL8686=y "$out/config"
grep -Fx CONFIG_CPU_R3000=y "$out/config"
grep -Fx CONFIG_CPU_BIG_ENDIAN=y "$out/config"
size=$(stat -c %s "$out/uImage")
echo "Kernel uses $size of 1359872 bytes on the reference layout."
((size > 0 && size <= 1359872))
