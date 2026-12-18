#!/usr/bin/env bash
# End-to-end QEMU MIPS test for MQTT sfp-telem-mips (zero Python dependency).
set -euo pipefail

BIN=${1:-./sfp-telem-mips}
RUNNER=${RUNNER-qemu-mips-static}
[[ -x "$BIN" ]] || { echo "missing binary: $BIN" >&2; exit 1; }

run_bin() {
    if [[ -n "$RUNNER" ]]; then
        "$RUNNER" "$BIN" "$@"
    else
        "$BIN" "$@"
    fi
}

work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT

mkdir -p "$work/proc/odi_epon" "$work/proc/odi_wdt" "$work/proc/net" \
         "$work/sys/class/hwmon/hwmon0" "$work/sys/module/odi_switch/parameters" \
         "$work/var/run/respawn" "$work/etc"

cat > "$work/sfp-telem.ini" <<'INI'
broker: 127.0.0.1:1883
user: testuser
pass: testpass
prefix: sfp/onu
interval_ms: 1500
time_mode: both
INI

printf 'cpu  1000 10 500 8000 20 50 420 0 0 0\n' > "$work/proc/stat"
cat > "$work/proc/meminfo" <<'MEM'
MemTotal:          26752 kB
MemFree:           16400 kB
MemAvailable:      20100 kB
Cached:             3800 kB
Slab:               1400 kB
MEM
printf '3456.78 3200.10\n' > "$work/proc/uptime"
printf '0.12 0.08 0.05 1/24 412\n' > "$work/proc/loadavg"
printf 'userland_ok=1 deadline=120 uptime=3456\n' > "$work/proc/odi_wdt/userland_ok"
printf 'watchdog_flag=1\n' > "$work/proc/odi_wdt/watchdog_flag"
printf 'state=ok starts=1 fast=0\n' > "$work/var/run/respawn/oamd"
printf 'irq_entries 2285\nnapi_polls 2132\nrx_taken 2075\nrx_pon_dropped 0\nrx_missed 0\nstorm_tripped 0\n' > "$work/proc/odi_nic"
printf 'Inter-|\n face |bytes\n   br0:  220913 2033 0 0 0 0 0 0 1146427 2257 0 0 0 0 0 0\n' > "$work/proc/net/dev"
printf '68500\n' > "$work/sys/class/hwmon/hwmon0/temp1_input"
printf '95000\n' > "$work/sys/class/hwmon/hwmon0/temp1_max"
printf '110000\n' > "$work/sys/class/hwmon/hwmon0/temp1_crit"
printf '0\n' > "$work/sys/class/hwmon/hwmon0/temp1_max_alarm"
printf '0\n' > "$work/sys/class/hwmon/hwmon0/temp1_crit_alarm"
printf '1\n' > "$work/sys/module/odi_switch/parameters/host_link"
printf 'N\n' > "$work/sys/module/odi_switch/parameters/host_pause"
printf 'Y\n' > "$work/sys/module/odi_switch/parameters/host_autoneg"
printf 'Y\n' > "$work/sys/module/odi_switch/parameters/host_forced"
printf 'on\n' > "$work/sys/module/odi_switch/parameters/sfp_mirror_state"
printf 'setting=hisgmii\nrunning=hisgmii\nphase=steady\n' > "$work/var/run/host-serdes"
printf 'running=1\nprimary_sw_commit=1\nnext_boot=1\nother_slot_check=ok\n' > "$work/var/run/odi-slot"
printf 'openwrt-rtl9602c-headless-epon-test -- Fri Dec 18 2026\n' > "$work/etc/version"
printf 'profile=headless-epon\n' > "$work/etc/odi-build"
printf '45125 3225000 13500 68 16218 0 0 0\n' > "$work/var/run/mock-ddm"

cat > "$work/proc/odi_epon/status" <<'EPON'
mode epon
switch_init 1
active 1
laser 1
laser_held_off 0
dying_gasp 0
data_hold 0
signal 1
signal_detect 1
rx_sync 1
rx_state 0x111
fec_us 1
fec_ds 1
mac_fec 0x032904 12 0x032908 0
llid 0 valid 1 llid 0x002b mac aa:bb:cc:dd:ee:ff flows 1
mac_discovery_gates_rx 1200
mac_register_req_tx 2
mac_register_ack_tx 2
mac_filter other_llid 999999 0x032914 0 0x032918 123 crc8_errors 0
mac_llid0 reports_tx 50000 gates_rx 50010 frames_rx 75000
mac_llid0_frames_tx_by_queue 25000 0 0 0 0 0 0 0 400 0
mac_sync_time 0x1 laser_time 0x8a0 drift 0x00000002 errors 0x00000000
los 1
cdr_resets 0
registrations 2
registrations_failed 0
deregistered 0
refused 0
oam_rx 400
oam_tx 400
oam_rx_dropped 0
oam_tx_dropped 0
events_dropped 0
queue_drains_failed 0
EPON

cat > "$work/var/run/oamd.status" <<'OAMD'
state up
mac aa:bb:cc:dd:ee:ff
oam_complete 1
olt_oui 00:13:25
ctc_version 0x30
auth accepted
olt_vlan_mode transparent
ctc_get 12
ctc_set 8
ctc_get_unknown 2
ctc_set_unknown 0
oam_unanswered 0
OAMD

cat > "$work/proc/odi_sw_mib" <<'MIB'
ctr ifInOctets 12345678
ctr etherStatsTxOctets 87654321
ctr etherStatsDropEvents 0
ctr etherStatsCRCAlignErrors 0
MIB

echo "== 1. Verify zero embedded HTML/HTTP in sfp-telem binary =="
! grep -qa 'Content-Encoding: gzip' "$BIN"
! grep -qa '<!doctype html>' "$BIN"
echo "  [PASS] no HTTP server or embedded HTML in binary"

echo "== 2. Oneshot JSONL + INI config + expanded diagnostics + privacy gate =="
one=$(run_bin -1 -c "$work/sfp-telem.ini" -R "$work")
printf '%s\n' "$one" | grep -F '"tot":26752' >/dev/null
printf '%s\n' "$one" | grep -F '"avail":20100' >/dev/null
printf '%s\n' "$one" | grep -F '"wdt":{"ok":true,"fl":true,"dl":120' >/dev/null
printf '%s\n' "$one" | grep -F '"rsp":{"st":1,"fast":0}' >/dev/null
printf '%s\n' "$one" | grep -F '"rx":-21.67' >/dev/null
printf '%s\n' "$one" | grep -F '"tx":2.10' >/dev/null
printf '%s\n' "$one" | grep -F '"fec":{"us":true,"ds":true,"cor":12,"unc":0}' >/dev/null
printf '%s\n' "$one" | grep -F '"llid_ok":true,"llid":43' >/dev/null
printf '%s\n' "$one" | grep -F '"oui":"00:13:25"' >/dev/null
printf '%s\n' "$one" | grep -F '"br_rb":220913' >/dev/null
printf '%s\n' "$one" | grep -F '"iv":1500' >/dev/null
! printf '%s\n' "$one" | grep -iq 'aa:bb:cc:dd:ee:ff'
! printf '%s\n' "$one" | grep -iq 'testpass'
echo "  [PASS] QEMU MIPS oneshot JSONL, INI config, diagnostics & privacy checks"
