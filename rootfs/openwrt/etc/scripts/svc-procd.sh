#!/bin/sh
# Run procd in non-PID-1 mode to expose OpenWrt system/service ubus objects
# while preserving ODI's hardware-validated BusyBox init and watchdog ordering.
[ -f /etc/config/procd.off ] && [ ! -f /var/run/safe-mode ] && exec /etc/scripts/respawn-off.sh
[ -x /sbin/procd ] || exec /etc/scripts/respawn-off.sh
i=0
while [ ! -S /var/run/ubus/ubus.sock ] && [ "$i" -lt 30 ]; do
	sleep 1
	i=$((i + 1))
done
exec /etc/scripts/respawn.sh procd -600 /var/log/services.log /sbin/procd -s /var/run/ubus/ubus.sock -S
