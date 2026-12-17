#!/bin/sh
# Periodically refresh non-identifying optical DDM and EPON OAM snapshots into RAM (/var/run)
# so /usr/libexec/rpcd/xpon stays bounded, read-only, and never writes to flash.
[ -f /etc/config/xpon-telemetry.off ] && exec /etc/scripts/respawn-off.sh

write_atomic() {
	tmp="$1.tmp.$$"
	if cat > "$tmp" && mv "$tmp" "$1"; then
		return 0
	fi
	rm -f "$tmp"
	return 1
}

while :; do
	if [ -x /bin/diag ]; then
		printf '%s\n' \
			"pon get transceiver temperature" \
			"pon get transceiver voltage" \
			"pon get transceiver bias-current" \
			"pon get transceiver tx-power" \
			"pon get transceiver rx-power" | \
			timeout 5 /bin/diag 2>/dev/null | \
			grep -E '^(Temperature|Voltage|Bias Current|Tx Power|Rx Power):' | \
			write_atomic /var/run/xpon-ddm || true
	fi
	if [ -x /bin/oamd ] && [ -r /proc/odi_epon/status ] && grep -q '^mode epon$' /proc/odi_epon/status 2>/dev/null; then
		timeout 5 /bin/oamd -s 2>/dev/null | \
			grep -E '^(state|oam_complete|auth) ' | \
			write_atomic /var/run/xpon-oam || true
	fi
	sleep 10
done
