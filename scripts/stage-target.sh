#!/usr/bin/env bash
# Apply to a fresh, pinned OpenWrt checkout. Never overwrite an existing port.
set -euo pipefail
cd "$(dirname "$0")/.."
ow=build/openwrt
odi=build/odi-oss
target="$ow/target/linux/rtl9602c"
test "$(git -C "$ow" rev-parse HEAD)" = 3bff3809f0dfe21d480188157b0b9213deff0799
test "$(git -C "$odi" rev-parse HEAD)" = 020efe1f51833db0cb29ec4aae44a9b1d62c1036
grep -q '^VERSION=6.18.68$' "$odi/kernel/618/fetch.sh"
grep -q '^LINUX_VERSION-6.18 = .68$' "$ow/target/linux/generic/kernel-6.18"
test ! -e "$target"
test ! -e "$ow/package/luci-app-xpon"
cp -R port/rtl9602c "$target"
cp -R "$odi/kernel/extra" "$target/files"
find "$target/files" -name README.md -type f -delete
cp "$odi"/kernel/618/patches/*.patch "$target/patches-6.18/"
grep -E '^(CONFIG_|# CONFIG_)' "$odi/kernel/618/config" > "$target/config-6.18"
# libubox uloop uses epoll and timerfd. procd watches paths with inotify.
sed -i -E "s/^# CONFIG_(EPOLL|INOTIFY_USER|TIMERFD|EVENTFD|SIGNALFD) is not set$/CONFIG_\\1=y/" "$target/config-6.18"
cp -R package/luci-app-xpon "$ow/package/"
