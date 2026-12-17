#!/bin/sh
# Supervise ubusd under BusyBox init respawn.
[ -f /etc/config/ubusd.off ] && [ ! -f /var/run/safe-mode ] && exec /etc/scripts/respawn-off.sh
[ -x /sbin/ubusd ] || exec /etc/scripts/respawn-off.sh
mkdir -p /var/run/ubus
exec /etc/scripts/respawn.sh ubusd -800 /var/log/services.log /sbin/ubusd -s /var/run/ubus/ubus.sock
