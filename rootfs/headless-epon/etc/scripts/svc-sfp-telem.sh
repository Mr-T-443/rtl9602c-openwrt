#!/bin/sh
# Supervise sfp-telem (MQTT 3.1.1 JSONL telemetry + remote cmd + SNTP/MQTT clock sync).
# Safe-mode boots keep sfp-telem running even if sfp-telem.off is set on jffs2.
[ -f /etc/config/sfp-telem.off ] && [ ! -f /var/run/safe-mode ] && exec /etc/scripts/respawn-off.sh
[ -x /usr/sbin/sfp-telem ] || exec /etc/scripts/respawn-off.sh

CFG=/etc/config/sfp-telem.ini
exec /etc/scripts/respawn.sh sfp-telem -500 /var/log/services.log \
	/usr/sbin/sfp-telem -c "$CFG"
