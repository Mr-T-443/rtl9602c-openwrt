#!/bin/sh
# Supervise rpcd under BusyBox init respawn after ubusd socket appears.
[ -f /etc/config/rpcd.off ] && [ ! -f /var/run/safe-mode ] && exec /etc/scripts/respawn-off.sh
[ -x /sbin/rpcd ] || exec /etc/scripts/respawn-off.sh
mkdir -p /var/run/rpcd /tmp/luci-sessions
i=0
while [ ! -S /var/run/ubus/ubus.sock ] && [ "$i" -lt 30 ]; do
	sleep 1
	i=$((i + 1))
done
exec /etc/scripts/respawn.sh rpcd -600 /var/log/services.log /sbin/rpcd -s /var/run/ubus/ubus.sock -t 30
