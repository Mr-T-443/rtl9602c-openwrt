#!/bin/sh
# Run procd in non-PID-1 mode to expose OpenWrt system/service ubus objects
# while preserving ODI's hardware-validated BusyBox init and watchdog ordering.
[ -f /etc/config/procd.off ] && [ ! -f /var/run/safe-mode ] && exec /etc/scripts/respawn-off.sh
[ -x /sbin/procd ] || exec /etc/scripts/respawn-off.sh
mkdir -p /tmp/sysinfo 2>/dev/null || true
if [ ! -s /tmp/sysinfo/model ]; then
	model=$(sed -n 's/^system type[[:space:]]*:[[:space:]]*//p' /proc/cpuinfo 2>/dev/null | head -n 1)
	printf '%s\n' "${model:-Realtek RTL9602C (ODI DFP-34X-2C2)}" > /tmp/sysinfo/model 2>/dev/null || true
fi
i=0
while [ ! -S /var/run/ubus/ubus.sock ] && [ "$i" -lt 30 ]; do
	sleep 1
	i=$((i + 1))
done
exec /etc/scripts/respawn.sh procd -600 /var/log/services.log /sbin/procd -s /var/run/ubus/ubus.sock -S
