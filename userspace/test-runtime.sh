#!/usr/bin/env bash
# End-to-end QEMU MIPS runtime test:
#   jshn, ucode (fs/math/log/uci/ubus/html/lucihttp/luci.core/render),
#   ubusd, rpcd (+ file, rpc-sys, rpcd-mod-ucode luci, and luci-app-xpon backend + ACLs),
#   procd (system/service), and uhttpd (static HTTP + /ubus JSON-RPC + ACL boundary + live /cgi-bin/luci).
set -euo pipefail

socket=/var/run/ubus/ubus.sock
work=$(mktemp -d)
pids=()
cleanup() {
    for p in "${pids[@]:-}"; do
        kill "$p" 2>/dev/null || true
    done
    wait 2>/dev/null || true
    rm -rf -- "$work" "$socket"
}
trap cleanup EXIT

mkdir -p "$work/proc/odi_epon" "$work/proc/odi_gpon" "$work/sys/module/odi_switch/parameters" \
         "$work/www" /var/run/ubus /usr/libexec/rpcd /usr/share/rpcd/acl.d \
         /usr/share/rpcd/ucode /usr/share/ucode/luci /usr/share/luci/menu.d \
         /var/run/rpcd /etc/config /tmp/luci-sessions

cat > "$work/proc/odi_epon/status" <<'EOF'
mode epon
active 1
laser 1
signal 1
signal_detect 1
rx_sync 1
llid 0 valid 0 llid 0x0000 mac 00:00:00:00:00:00 flows 0
llid 1 valid 0 llid 0x0000 mac 00:00:00:00:00:00 flows 0
llid 2 valid 1 llid 0x1234 mac PRIVATE flows 1
llid 3 valid 0 llid 0x0000 mac 00:00:00:00:00:00 flows 0
llid 4 valid 0 llid 0x0000 mac 00:00:00:00:00:00 flows 0
llid 5 valid 0 llid 0x0000 mac 00:00:00:00:00:00 flows 0
llid 6 valid 0 llid 0x0000 mac 00:00:00:00:00:00 flows 0
llid 7 valid 0 llid 0x0000 mac 00:00:00:00:00:00 flows 0
EOF
printf 'state 5 (O5)\nsn PRIVATE\n' > "$work/proc/odi_gpon/status"
printf '1\n' > "$work/sys/module/odi_switch/parameters/host_link"

sed -e "s|/proc/odi_epon/status|$work/proc/odi_epon/status|g" \
    -e "s|/proc/odi_gpon/status|$work/proc/odi_gpon/status|g" \
    -e "s|/sys/module/odi_switch/parameters/host_link|$work/sys/module/odi_switch/parameters/host_link|g" \
    ../package/luci-app-xpon/files/usr/libexec/rpcd/xpon > /usr/libexec/rpcd/xpon
chmod 755 /usr/libexec/rpcd/xpon

cp rpcd/unauthenticated.json /usr/share/rpcd/acl.d/unauthenticated.json
cp ../package/luci-app-xpon/files/usr/share/rpcd/acl.d/luci-app-xpon.json /usr/share/rpcd/acl.d/luci-app-xpon.json
cp ../package/luci-app-xpon/files/usr/share/luci/menu.d/luci-app-xpon.json /usr/share/luci/menu.d/luci-app-xpon.json

# Stage pinned LuCI base + status + bootstrap theme into container filesystem so both rpcd-mod-ucode and /cgi-bin/luci run live.
if [[ -d luci/modules/luci-base ]]; then
    cp -a luci/modules/luci-base/ucode/. /usr/share/ucode/luci/
    cp -a luci/modules/luci-mod-status/ucode/. /usr/share/ucode/luci/
    cp -a luci/themes/luci-theme-bootstrap/ucode/. /usr/share/ucode/luci/
    printf "export const revision = 'rtl9602c-lab', branch = 'OpenWrt SNAPSHOT';\n" > /usr/share/ucode/luci/version.uc
    cp -a luci/modules/luci-base/root/usr/share/rpcd/ucode/. /usr/share/rpcd/ucode/
    cp -a luci/modules/luci-base/root/usr/share/rpcd/acl.d/. /usr/share/rpcd/acl.d/
    cp -a luci/modules/luci-base/root/usr/share/luci/menu.d/. /usr/share/luci/menu.d/
    cp -a luci/modules/luci-mod-status/root/usr/share/luci/menu.d/. /usr/share/luci/menu.d/
    cp -a luci/modules/luci-mod-status/root/usr/share/rpcd/acl.d/. /usr/share/rpcd/acl.d/
    cp -a luci/modules/luci-base/htdocs/. "$work/www/"
    cp -a luci/modules/luci-mod-status/htdocs/. "$work/www/"
    cp -a luci/themes/luci-theme-bootstrap/htdocs/. "$work/www/"
    cp luci/modules/luci-base/root/etc/config/luci /etc/config/luci
    printf "\nconfig internal themes\n\toption Bootstrap '/luci-static/bootstrap'\n" >> /etc/config/luci
    # Wrap /usr/bin/ucode so /www/cgi-bin/luci (#!/usr/bin/ucode) executes the MIPS binary under QEMU.
    cat > /usr/bin/ucode <<EOF
#!/bin/sh
exec qemu-mips-static "$PWD/rt-bin/ucode-mips" "\$@"
EOF
    sed -i '1s|^#!/usr/bin/env ucode$|#!/usr/bin/ucode|' "$work/www/cgi-bin/luci"
    chmod 755 /usr/bin/ucode "$work/www/cgi-bin/luci"
fi

printf "config test 'fixture'\n\toption mode 'EPON'\n" > /etc/config/xpon
printf "config system\n\toption hostname 'OpenWrt'\n" > /etc/config/system
printf '<h1>RTL9602C OpenWrt</h1>\n' > "$work/www/probe.html"

echo "=== 1. jshn under QEMU MIPS ==="
jshn_out=$(qemu-mips-static ./rt-bin/jshn-mips -r '{"mode":"EPON","host":"up"}')
printf '%s\n' "$jshn_out" | grep -F "json_add_string 'mode' 'EPON';"
printf '%s\n' "$jshn_out" | grep -F "json_add_string 'host' 'up';"

echo "=== 2. ucode core + static fs/math/log/uci/html/lucihttp/luci.core + render() under QEMU MIPS ==="
uc_out=$(qemu-mips-static ./rt-bin/ucode-mips -e '
  import { readfile } from "fs";
  import { sin } from "math";
  import { cursor } from "uci";
  import { entityencode } from "html";
  import { urlencode, ENCODE_FULL } from "lucihttp";
  import { uname } from "luci.core";
  const c = cursor("/etc/config");
  const mode = c.get("xpon", "fixture", "mode");
  const hl = trim(readfile("'"$work"'/sys/module/odi_switch/parameters/host_link"));
  const rendered = render(function(m) { printf("R:%s", m); }, mode);
  const enc = entityencode("<a>");
  const uenc = urlencode("a b", ENCODE_FULL);
  const sys = uname().sysname;
  printf("%s|%s|%d|%s|%s|%s|%s\n", mode, hl, sin(0), rendered, enc, uenc, sys);
')
echo "ucode output: $uc_out"
test "$uc_out" = "EPON|1|0|R:EPON|&#60;a&#62;|a%20b|Linux"

echo "=== 3. ubusd + rpcd (file, rpc-sys, ucode luci, exec xpon) under QEMU MIPS ==="
qemu-mips-static ./ubusd-mips -s "$socket" &
pids+=($!)
for _ in $(seq 1 50); do
    [[ -S "$socket" ]] && break
    sleep 0.1
done
test -S "$socket"

qemu-mips-static ./rt-bin/rpcd-mips -s "$socket" &
pids+=($!)

ubus_cli() {
    timeout 10 qemu-mips-static ./ubus-mips -s "$socket" -t 5 "$@"
}
for _ in $(seq 1 60); do
    if ubus_cli list 2>/dev/null | grep -qx 'xpon'; then break; fi
    sleep 0.1
done
ubus_list=$(ubus_cli list)
echo "$ubus_list"
for obj in session uci file rpc-sys luci xpon; do
    printf '%s\n' "$ubus_list" | grep -qx "$obj"
done

luci_ver=$(ubus_cli call luci getVersion)
echo "ubus call luci getVersion: $luci_ver"
printf '%s\n' "$luci_ver" | grep -F 'rtl9602c-lab'

xpon_json=$(ubus_cli call xpon status)
echo "ubus call xpon status: $xpon_json"
printf '%s\n' "$xpon_json" | grep -F '"mode": "EPON"'
printf '%s\n' "$xpon_json" | grep -F '"state": "valid LLID"'
printf '%s\n' "$xpon_json" | grep -F '"host": "up"'
! printf '%s\n' "$xpon_json" | grep -F 'PRIVATE'

echo "=== 4. ucode static ubus module calling rpcd xpon ==="
uc_ubus=$(qemu-mips-static ./rt-bin/ucode-mips -e '
  import { connect } from "ubus";
  const conn = connect("'"$socket"'");
  const res = conn.call("xpon", "status");
  printf("%s:%s\n", res.mode, res.state);
')
echo "ucode ubus result: $uc_ubus"
test "$uc_ubus" = "EPON:valid LLID"

echo "=== 5. procd non-PID-1 service/system ubus registration under QEMU MIPS ==="
qemu-mips-static ./rt-bin/procd-mips -s "$socket" -S &
pids+=($!)
for _ in $(seq 1 50); do
    if ubus_cli list 2>/dev/null | grep -qx 'system'; then break; fi
    sleep 0.1
done
ubus_cli list | grep -qx 'system'
ubus_cli list | grep -qx 'service'
sys_info=$(ubus_cli call system info)
echo "procd system info: $sys_info"
printf '%s\n' "$sys_info" | grep -F '"uptime":'
ubus_cli call service list | grep -F '{'

echo "=== 6. uhttpd static HTTP + /ubus JSON-RPC + ACL boundary + live /cgi-bin/luci ==="
port=18080
qemu-mips-static ./rt-bin/uhttpd-mips -f -p "127.0.0.1:$port" -h "$work/www" -c /cgi-bin -u /ubus -U "$socket" &
pids+=($!)

http_req() {
    local method=$1 path=$2 body=${3:-} cookie=${4:-}
    local extra=""
    [[ -n "$cookie" ]] && extra="Cookie: $cookie\r\n"
    exec 3<>"/dev/tcp/127.0.0.1/$port"
    if [[ -n "$body" ]]; then
        printf '%s %s HTTP/1.1\r\nHost: 127.0.0.1\r\n%bContent-Type: application/json\r\nContent-Length: %d\r\nConnection: close\r\n\r\n%s' \
            "$method" "$path" "$extra" "${#body}" "$body" >&3
    else
        printf '%s %s HTTP/1.1\r\nHost: 127.0.0.1\r\n%bConnection: close\r\n\r\n' \
            "$method" "$path" "$extra" >&3
    fi
    cat <&3
    exec 3>&-
}

for _ in $(seq 1 50); do
    if http_req GET /probe.html 2>/dev/null | grep -q 'RTL9602C OpenWrt'; then break; fi
    sleep 0.1
done
index_resp=$(http_req GET /probe.html)
printf '%s\n' "$index_resp" | grep -F '200 OK'
printf '%s\n' "$index_resp" | grep -F 'RTL9602C OpenWrt'

# Unauthenticated session MUST be denied access to xpon.status (-32002 Access denied).
denied_resp=$(http_req POST /ubus '{"jsonrpc":"2.0","id":1,"method":"call","params":["00000000000000000000000000000000","xpon","status",{}]}')
echo "Unauthenticated /ubus xpon.status: $denied_resp"
printf '%s\n' "$denied_resp" | grep -F '"code":-32002'
printf '%s\n' "$denied_resp" | grep -F 'Access denied'

# Create a real session via ubus, grant only luci-app-xpon read ACL, then call via HTTP /ubus.
sid=$(ubus_cli call session create '{"timeout":60}' | sed -n 's/.*"ubus_rpc_session": "\([0-9a-f]*\)".*/\1/p')
test -n "$sid"
ubus_cli call session grant "{\"ubus_rpc_session\":\"$sid\",\"scope\":\"ubus\",\"objects\":[[\"xpon\",\"status\"]]}"
ok_resp=$(http_req POST /ubus "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"call\",\"params\":[\"$sid\",\"xpon\",\"status\",{}]}")
echo "Authorized /ubus xpon.status: $ok_resp"
printf '%s\n' "$ok_resp" | grep -F '"mode":"EPON"'
printf '%s\n' "$ok_resp" | grep -F '"state":"valid LLID"'
! printf '%s\n' "$ok_resp" | grep -F 'PRIVATE'

# Verify read-only ACL boundary: session granted only xpon.status cannot call uci.set.
uci_denied=$(http_req POST /ubus "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"call\",\"params\":[\"$sid\",\"uci\",\"set\",{\"config\":\"xpon\"}]}")
echo "Least-privilege /ubus uci.set: $uci_denied"
printf '%s\n' "$uci_denied" | grep -F '"code":-32002'
printf '%s\n' "$uci_denied" | grep -F 'Access denied'

# Render live LuCI page via uhttpd -> /cgi-bin/luci -> MIPS ucode -> luci.dispatcher -> Bootstrap HTML.
luci_http=$(http_req GET /cgi-bin/luci/)
echo "Live /cgi-bin/luci/ status line: $(printf '%s\n' "$luci_http" | head -n 1)"
printf '%s\n' "$luci_http" | grep -Eq 'HTTP/1\.1 (200|403)'
printf '%s\n' "$luci_http" | grep -F 'luci_username'
printf '%s\n' "$luci_http" | grep -F '/luci-static/bootstrap'

# Render authenticated Overview (/) and XPON (/admin/status/xpon) pages to catch missing ucode templates.
ubus_cli call session grant "{\"ubus_rpc_session\":\"$sid\",\"scope\":\"access-group\",\"objects\":[[\"luci-mod-status-index\",\"read\"],[\"luci-app-xpon\",\"read\"]]}"
ubus_cli call session set "{\"ubus_rpc_session\":\"$sid\",\"values\":{\"username\":\"root\",\"token\":\"0123456789abcdef0123456789abcdef\"}}"
auth_overview=$(http_req GET /cgi-bin/luci/ "" "sysauth_http=$sid")
echo "Authenticated /cgi-bin/luci/ status line: $(printf '%s\n' "$auth_overview" | head -n 1)"
printf '%s\n' "$auth_overview" | grep -F 'HTTP/1.1 200 OK'
printf '%s\n' "$auth_overview" | grep -F "instantiateView('status/index')"
! printf '%s\n' "$auth_overview" | grep -F 'No Lua runtime installed'
auth_xpon=$(http_req GET /cgi-bin/luci/admin/status/xpon "" "sysauth_http=$sid")
echo "Authenticated /cgi-bin/luci/admin/status/xpon status line: $(printf '%s\n' "$auth_xpon" | head -n 1)"
printf '%s\n' "$auth_xpon" | grep -F 'HTTP/1.1 200 OK'
printf '%s\n' "$auth_xpon" | grep -F 'status/xpon'

echo "All OpenWrt + LuCI MIPS runtime tests passed under QEMU."
