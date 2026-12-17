#!/bin/sh
# Supervise sfp-telem (JSONL telemetry HTTP server + embedded dashboard + SNTP sync).
# Safe-mode boots keep sfp-telem running even if sfp-telem.off is set on jffs2.
[ -f /etc/config/sfp-telem.off ] && [ ! -f /var/run/safe-mode ] && exec /etc/scripts/respawn-off.sh
[ -x /usr/sbin/sfp-telem ] || exec /etc/scripts/respawn-off.sh

cfg_get() {
	/etc/scripts/flash get "$1" 2>/dev/null | sed 's/^[^=]*=//' | grep . || true
}

PORT=$(cfg_get TELEM_PORT)
[ -n "$PORT" ] || PORT=80
INTERVAL=$(cfg_get TELEM_INTERVAL_MS)
[ -n "$INTERVAL" ] || INTERVAL=2000
NTP_SRV=$(cfg_get NTP_SERVER)
[ -n "$NTP_SRV" ] || NTP_SRV=192.168.0.2

exec /etc/scripts/respawn.sh sfp-telem -500 /var/log/services.log \
	/usr/sbin/sfp-telem -p "$PORT" -i "$INTERVAL" -n "$NTP_SRV"
