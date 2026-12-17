#!/bin/sh
# Supervise uhttpd serving LuCI (/cgi-bin/luci) and /ubus JSON-RPC on port 80.
# Safe-mode boots start uhttpd even if uhttpd.off is set on jffs2.
[ -f /etc/config/uhttpd.off ] && [ ! -f /var/run/safe-mode ] && exec /etc/scripts/respawn-off.sh
[ -x /usr/sbin/uhttpd ] || exec /etc/scripts/respawn-off.sh
i=0
while [ ! -S /var/run/ubus/ubus.sock ] && [ "$i" -lt 30 ]; do
	sleep 1
	i=$((i + 1))
done
exec /etc/scripts/respawn.sh uhttpd -500 /var/log/services.log /usr/sbin/uhttpd -f -h /www -p 0.0.0.0:80 -c /cgi-bin -u /ubus -U /var/run/ubus/ubus.sock -r OpenWrt
