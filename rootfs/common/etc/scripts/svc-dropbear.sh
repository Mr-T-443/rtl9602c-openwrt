#!/bin/sh
# Supervise Dropbear SSH with standard OpenWrt default behavior:
# - Seeds /etc/config/shadow with blank root password once if missing (zero flash wear afterwards).
# - Default (ROOT_PW=openwrt): runs with -B so SSH keys AND passwords work; blank password is
#   accepted only until the user sets a password with `passwd`, matching standard OpenWrt.
# - Explicit locked builds (/etc/odi-keys-only): runs with -s (keys-only), unless a power-cycle
#   safe-mode boot requests login=default.
[ -f /etc/config/dropbear.off ] && [ ! -f /var/run/safe-mode ] && exec /etc/scripts/respawn-off.sh
[ -x /sbin/dropbear ] || exec /etc/scripts/respawn-off.sh

mkdir -p /etc/config/dropbear.d
KEY=/etc/config/dropbear.d/ed25519
[ -e "$KEY" ] && [ ! -s "$KEY" ] && rm -f "$KEY"
[ -s "$KEY" ] || /sbin/dropbearkey -t ed25519 -f "$KEY" >/dev/null
if [ ! -s "$KEY" ] && [ -f /var/run/safe-mode ]; then
	KEY=/var/run/dropbear-safe-mode.ed25519
	[ -e "$KEY" ] && [ ! -s "$KEY" ] && rm -f "$KEY"
	[ -s "$KEY" ] || /sbin/dropbearkey -t ed25519 -f "$KEY" >/dev/null
fi
[ -s "$KEY" ] || exec /etc/scripts/respawn-off.sh

# Seed /etc/config/shadow once if absent/empty on non-locked builds (OpenWrt blank root default)
SHADOW=/etc/config/shadow
if [ ! -f /etc/odi-keys-only ] && [ ! -s "$SHADOW" ] && [ -d /etc/config ]; then
	umask 077
	printf 'root::0:0:99999:7:::\n' > "$SHADOW.tmp.$$" 2>/dev/null && \
		mv "$SHADOW.tmp.$$" "$SHADOW" 2>/dev/null || rm -f "$SHADOW.tmp.$$"
	umask 022
fi

if [ -f /etc/odi-keys-only ] && ! grep -q '^login=default$' /var/run/safe-mode 2>/dev/null; then
	exec /etc/scripts/respawn.sh dropbear -1000 /var/log/services.log \
		/sbin/dropbear -s -F -r "$KEY" -D /etc/config/dropbear.d -p 22
else
	exec /etc/scripts/respawn.sh dropbear -1000 /var/log/services.log \
		/sbin/dropbear -B -F -r "$KEY" -D /etc/config/dropbear.d -p 22
fi
