#!/usr/bin/env bash
# End-to-end QEMU MIPS functional test for sfp-telem-mips (zero Python dependency).
# Exercises oneshot JSONL, fixed-point optics dBm, MAC privacy guard, live HTTP API,
# ring-buffer history, CORS OPTIONS, 404 handling, and gzip-embedded HTML byte identity.
set -euo pipefail

BIN=${1:-./sfp-telem-mips}
RUNNER=${RUNNER-qemu-mips-static}
HTML=${HTML:-../web/sfp-dashboard.html}
[[ -x "$BIN" ]] || { echo "missing binary: $BIN" >&2; exit 1; }
[[ -f "$HTML" ]] || { echo "missing dashboard HTML: $HTML" >&2; exit 1; }

run_bin() {
    if [[ -n "$RUNNER" ]]; then
        "$RUNNER" "$BIN" "$@"
    else
        "$BIN" "$@"
    fi
}

work=$(mktemp -d)
pid=""
cleanup() {
    if [[ -n "$pid" ]]; then
        kill "$pid" 2>/dev/null || true
        wait "$pid" 2>/dev/null || true
    fi
    rm -rf -- "$work"
}
trap cleanup EXIT

mkdir -p "$work/proc/odi_epon" "$work/sys/class/hwmon/hwmon0" \
         "$work/sys/module/odi_switch/parameters" "$work/var/run" "$work/etc"

printf 'cpu  1000 10 500 8000 20 50 420 0 0 0\n' > "$work/proc/stat"
cat > "$work/proc/meminfo" <<'MEM'
MemTotal:          26752 kB
MemFree:           15200 kB
MemAvailable:      19840 kB
Cached:             4100 kB
Slab:               1450 kB
MEM
printf '3456.78 3200.10\n' > "$work/proc/uptime"
printf '0.12 0.08 0.05 1/24 412\n' > "$work/proc/loadavg"
printf '68500\n' > "$work/sys/class/hwmon/hwmon0/temp1_input"
printf '1\n' > "$work/sys/module/odi_switch/parameters/host_link"
printf 'N\n' > "$work/sys/module/odi_switch/parameters/host_pause"
printf 'Y\n' > "$work/sys/module/odi_switch/parameters/host_autoneg"
printf 'Y\n' > "$work/sys/module/odi_switch/parameters/host_forced"
printf 'on\n' > "$work/sys/module/odi_switch/parameters/sfp_mirror_state"
printf 'setting=hisgmii\nrunning=hisgmii\nphase=steady\n' > "$work/var/run/host-serdes"
printf 'running=0\nprimary_sw_commit=0\nnext_boot=0\nother_slot_check=ok\n' > "$work/var/run/odi-slot"
printf 'openwrt-rtl9602c-headless-epon-test -- Fri Dec 18 2026\n' > "$work/etc/version"
printf '45125 3225000 13500 68 16218 0 0 0\n' > "$work/var/run/mock-ddm"

cat > "$work/proc/odi_epon/status" <<'EPON'
mode epon
active 1
laser 1
signal 1
signal_detect 1
rx_sync 1
rx_state 0x111
fec_us 0
fec_ds 0
llid 0 valid 1 llid 0x002b mac aa:bb:cc:dd:ee:ff flows 1
mac_discovery_gates_rx 1200
mac_register_req_tx 2
mac_register_ack_tx 2
mac_filter other_llid 999999 0x032914 0 0x032918 123 crc8_errors 0
mac_llid0 reports_tx 50000 gates_rx 50010 frames_rx 75000
mac_llid0_frames_tx_by_queue 25000 0 0 0 0 0 0 0 400 0
los 1
cdr_resets 0
registrations 2
deregistered 0
refused 0
oam_rx 400
oam_tx 400
oam_rx_dropped 0
oam_tx_dropped 0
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
ctr ifInBroadcastPkts 12
ctr etherStatsTxBroadcastPkts 34
ctr etherStatsRxOversizePkts 5
ctr etherStatsTxOversizePkts 6
MIB

echo "== 1. Oneshot JSONL + fixed-point optics + privacy check =="
one=$(run_bin -1 -R "$work")
printf '%s\n' "$one" | grep -F '"total_kb":26752' >/dev/null
printf '%s\n' "$one" | grep -F '"avail_kb":19840' >/dev/null
printf '%s\n' "$one" | grep -F '"rx_dbm":-21.67' >/dev/null
printf '%s\n' "$one" | grep -F '"tx_dbm":2.10' >/dev/null
printf '%s\n' "$one" | grep -F '"soc_c":68.500' >/dev/null
printf '%s\n' "$one" | grep -F '"llid_valid":true,"llid":43' >/dev/null
printf '%s\n' "$one" | grep -F '"oam_ok":true' >/dev/null
printf '%s\n' "$one" | grep -F '"olt_oui":"00:13:25"' >/dev/null
printf '%s\n' "$one" | grep -F '"mode":"hisgmii"' >/dev/null
printf '%s\n' "$one" | grep -F '"rx_b":12345678' >/dev/null
! printf '%s\n' "$one" | grep -iq 'aa:bb:cc:dd:ee:ff'
echo "  [PASS] oneshot JSONL & privacy check"

port=$((18400 + ($$ % 1000)))
if [[ -n "$RUNNER" ]]; then
    "$RUNNER" "$BIN" -p "$port" -i 500 -n none -R "$work" -T &
else
    "$BIN" -p "$port" -i 500 -n none -R "$work" -T &
fi
pid=$!

http_fetch() {
    local method=$1 path=$2 hdr_out=$3 body_out=$4 line
    : > "$hdr_out"
    : > "$body_out"
    exec 3<>"/dev/tcp/127.0.0.1/$port"
    printf '%s %s HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n' "$method" "$path" >&3
    while IFS= read -r line <&3; do
        line=${line%$'\r'}
        [[ -z "$line" ]] && break
        printf '%s\n' "$line" >> "$hdr_out"
    done
    cat <&3 > "$body_out"
    exec 3>&-
}

ready=0
for _ in $(seq 1 40); do
    if http_fetch GET /health "$work/h.hdr" "$work/h.body" 2>/dev/null \
       && grep -Eq '"samples":[2-9]|"samples":[1-9][0-9]' "$work/h.body"; then
        ready=1
        break
    fi
    sleep 0.25
done
[[ "$ready" -eq 1 ]] || { echo "FAIL: sfp-telem HTTP did not become ready with >=2 samples" >&2; exit 1; }
echo "  [PASS] HTTP /health ready ($(cat "$work/h.body"))"

http_fetch GET /telemetry.jsonl "$work/t.hdr" "$work/t.body"
grep -F '200 OK' "$work/t.hdr" >/dev/null
grep -F 'Access-Control-Allow-Origin: *' "$work/t.hdr" >/dev/null
grep -F '"llid_valid":true,"llid":43' "$work/t.body" >/dev/null
! grep -iq 'aa:bb:cc:dd:ee:ff' "$work/t.body"

http_fetch GET '/telemetry.jsonl?history=10' "$work/hi.hdr" "$work/hi.body"
grep -F '200 OK' "$work/hi.hdr" >/dev/null
hist_lines=$(grep -c '^{' "$work/hi.body")
[[ "$hist_lines" -ge 2 ]] || { echo "FAIL: expected >=2 history lines, got $hist_lines" >&2; exit 1; }
echo "  [PASS] /telemetry.jsonl & history ring buffer ($hist_lines lines)"

http_fetch GET / "$work/idx.hdr" "$work/idx.gz"
grep -F '200 OK' "$work/idx.hdr" >/dev/null
grep -F 'Content-Encoding: gzip' "$work/idx.hdr" >/dev/null
gzip -dc "$work/idx.gz" > "$work/idx.html"
cmp -s "$work/idx.html" "$HTML"
echo "  [PASS] embedded gzip HTML matches web/sfp-dashboard.html byte-for-byte ($(wc -c < "$work/idx.gz") B gz)"

http_fetch OPTIONS /telemetry.jsonl "$work/opt.hdr" "$work/opt.body"
grep -F '204 No Content' "$work/opt.hdr" >/dev/null
http_fetch GET /does-not-exist "$work/404.hdr" "$work/404.body"
grep -F '404 Not Found' "$work/404.hdr" >/dev/null
echo "  [PASS] CORS OPTIONS (204) & 404 negative checks"

kill -TERM "$pid"
wait "$pid"
pid=""
echo "All sfp-telem MIPS runtime tests passed."
