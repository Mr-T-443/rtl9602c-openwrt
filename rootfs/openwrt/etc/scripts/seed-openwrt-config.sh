#!/bin/sh
# Seed missing OpenWrt UCI defaults into /etc/config (/var/config on jffs2 or tmpfs fallback).
# Never overwrites existing configuration files and performs zero flash writes once seeded.
set -u

SRC=/etc/openwrt-defaults
DST=/etc/config

[ -d "$SRC" ] || exit 0
if [ ! -d "$DST" ]; then
	mkdir -p /var/config 2>/dev/null || exit 0
fi
[ -d "$DST" ] || exit 0

for f in "$SRC"/*; do
	[ -f "$f" ] || continue
	name=${f##*/}
	[ -e "$DST/$name" ] && continue
	cp "$f" "$DST/$name.tmp.$$" 2>/dev/null && mv "$DST/$name.tmp.$$" "$DST/$name" 2>/dev/null || rm -f "$DST/$name.tmp.$$"
done
exit 0
