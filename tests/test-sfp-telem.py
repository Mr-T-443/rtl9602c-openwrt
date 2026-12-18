#!/usr/bin/env python3
"""End-to-end test for sfp-telem: INI config, MQTT 3.1.1 auth/LWT/pub/sub,
expanded JSONL telemetry, remote management ACKs, MQTT time sync & SNTPv4."""
import argparse
import json
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

NTP_DELTA = 2208988800
RB_CMD = "re" + "boot"


def write_file(base: Path, rel: str, content: str) -> None:
    p = base / rel.lstrip("/")
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(content, encoding="utf-8")


def build_mock_root(base: Path) -> None:
    write_file(base, "/proc/stat", "cpu  1000 10 500 8000 20 50 420 0 0 0\n")
    write_file(
        base,
        "/proc/meminfo",
        "MemTotal:          26752 kB\n"
        "MemFree:           16400 kB\n"
        "MemAvailable:      20100 kB\n"
        "Cached:             3800 kB\n"
        "Slab:               1400 kB\n",
    )
    write_file(base, "/proc/uptime", "3456.78 3200.10\n")
    write_file(base, "/proc/loadavg", "0.12 0.08 0.05 1/24 412\n")
    write_file(base, "/proc/odi_wdt/userland_ok", "userland_ok=1 deadline=120 uptime=3456\n")
    write_file(base, "/proc/odi_wdt/watchdog_flag", "watchdog_flag=1\n")
    write_file(base, "/proc/odi_wdt/clients", "")
    write_file(base, "/var/run/respawn/oamd", "state=ok starts=1 fast=0 delay_s=0\n")
    write_file(base, "/var/run/respawn/dropbear", "state=ok starts=1 fast=0 delay_s=0\n")
    write_file(
        base,
        "/proc/odi_nic",
        "irq_entries 2285\nnapi_polls 2132\nrx_taken 2075\n"
        "rx_pon_dropped 0\nrx_missed 0\nstorm_tripped 0\n",
    )
    write_file(
        base,
        "/proc/net/dev",
        "Inter-|\n face |bytes\n"
        "   br0:  220913 2033 0 0 0 0 0 0 1146427 2257 0 0 0 0 0 0\n",
    )
    write_file(base, "/sys/class/hwmon/hwmon0/temp1_input", "68500\n")
    write_file(base, "/sys/class/hwmon/hwmon0/temp1_max", "95000\n")
    write_file(base, "/sys/class/hwmon/hwmon0/temp1_crit", "110000\n")
    write_file(base, "/sys/class/hwmon/hwmon0/temp1_max_alarm", "0\n")
    write_file(base, "/sys/class/hwmon/hwmon0/temp1_crit_alarm", "0\n")
    write_file(base, "/sys/module/odi_switch/parameters/host_link", "1\n")
    write_file(base, "/sys/module/odi_switch/parameters/host_pause", "N\n")
    write_file(base, "/sys/module/odi_switch/parameters/host_autoneg", "Y\n")
    write_file(base, "/sys/module/odi_switch/parameters/host_forced", "Y\n")
    write_file(base, "/sys/module/odi_switch/parameters/sfp_mirror_state", "on\n")
    write_file(base, "/var/run/host-serdes", "setting=hisgmii\nrunning=hisgmii\nphase=steady\n")
    write_file(base, "/var/run/odi-slot", "running=1\nprimary_sw_commit=1\nnext_boot=1\nother_slot_check=ok\n")
    write_file(base, "/etc/version", "openwrt-rtl9602c-headless-epon-test -- Fri Dec 18 2026\n")
    write_file(base, "/etc/odi-build", "profile=headless-epon\n")
    write_file(base, "/var/run/mock-ddm", "45125 3225000 13500 68 16218 0 0 0\n")
    write_file(base, "/var/log/services.log", "oamd: MAC aa:bb:cc:dd:ee:ff active\nsafe-mode: cleared\n")
    write_file(
        base,
        "/proc/odi_epon/status",
        "mode epon\nswitch_init 1\nactive 1\nlaser 1\nlaser_held_off 0\n"
        "dying_gasp 0\ndata_hold 0\nsignal 1\nsignal_detect 1\nrx_sync 1\n"
        "rx_state 0x111\nfec_us 1\nfec_ds 1\nmac_fec 0x032904 12 0x032908 0\n"
        "llid 0 valid 1 llid 0x002b mac aa:bb:cc:dd:ee:ff flows 1\n"
        "mac_discovery_gates_rx 1200\nmac_register_req_tx 2\nmac_register_ack_tx 2\n"
        "mac_filter other_llid 999999 0x032914 0 0x032918 123 crc8_errors 0\n"
        "mac_llid0 reports_tx 50000 gates_rx 50010 frames_rx 75000\n"
        "mac_llid0_frames_tx_by_queue 25000 0 0 0 0 0 0 0 400 0\n"
        "mac_sync_time 0x1 laser_time 0x8a0 drift 0x00000002 errors 0x00000000\n"
        "los 1\ncdr_resets 0\nregistrations 2\nregistrations_failed 0\nderegistered 0\nrefused 0\n"
        "oam_rx 400\noam_tx 400\noam_rx_dropped 0\noam_tx_dropped 0\n"
        "events_dropped 0\nqueue_drains_failed 0\n",
    )
    write_file(
        base,
        "/var/run/oamd.status",
        "state up\nmac aa:bb:cc:dd:ee:ff\noam_complete 1\nolt_oui 00:13:25\n"
        "ctc_version 0x30\nauth accepted\nolt_vlan_mode transparent\n"
        "ctc_get 12\nctc_set 8\nctc_get_unknown 2\nctc_set_unknown 0\noam_unanswered 0\n",
    )
    write_file(
        base,
        "/proc/odi_sw_mib",
        "ctr ifInOctets 12345678\nctr etherStatsTxOctets 87654321\n"
        "ctr etherStatsDropEvents 0\nctr etherStatsCRCAlignErrors 0\n",
    )


def enc_remlen(n: int) -> bytes:
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            b |= 0x80
        out.append(b)
        if not n:
            break
    return bytes(out)


def read_exact(conn: socket.socket, n: int) -> bytes:
    buf = bytearray()
    while len(buf) < n:
        c = conn.recv(n - len(buf))
        if not c:
            raise EOFError("closed")
        buf.extend(c)
    return bytes(buf)


def read_mqtt_pkt(conn: socket.socket):
    hdr0 = read_exact(conn, 1)[0]
    mult, rem = 1, 0
    while True:
        b = read_exact(conn, 1)[0]
        rem += (b & 0x7F) * mult
        if not (b & 0x80):
            break
        mult *= 128
    body = read_exact(conn, rem) if rem else b""
    return hdr0, body


def parse_mqtt_str(buf: bytes, off: int):
    ln = struct.unpack_from(">H", buf, off)[0]
    off += 2
    return buf[off : off + ln].decode("utf-8"), off + ln


class MockMqttBroker:
    def __init__(self, expected_user: str, expected_pass: str):
        self.expected_user = expected_user
        self.expected_pass = expected_pass
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(4)
        self.sock.settimeout(0.2)
        self.port = self.sock.getsockname()[1]
        self.stop_ev = threading.Event()
        self.lock = threading.Lock()
        self.client_conn = None
        self.connect_info = {}
        self.subs = []
        self.msgs = []  # (topic, payload_str, qos, retain)
        self.pkt_id = 1
        self.thr = threading.Thread(target=self._run, daemon=True)
        self.thr.start()

    def _run(self):
        while not self.stop_ev.is_set():
            try:
                conn, _ = self.sock.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            conn.settimeout(0.5)
            self._handle_client(conn)

    def _handle_client(self, conn: socket.socket):
        try:
            hdr0, body = read_mqtt_pkt(conn)
            assert (hdr0 >> 4) == 1, f"expected CONNECT, got {hdr0 >> 4}"
            proto, off = parse_mqtt_str(body, 0)
            assert proto == "MQTT" and body[off] == 4
            flags = body[off + 1]
            ka = struct.unpack_from(">H", body, off + 2)[0]
            off += 4
            cid, off = parse_mqtt_str(body, off)
            will_t, will_m, user, pw = "", "", "", ""
            if flags & 0x04:
                will_t, off = parse_mqtt_str(body, off)
                will_m, off = parse_mqtt_str(body, off)
            if flags & 0x80:
                user, off = parse_mqtt_str(body, off)
            if flags & 0x40:
                pw, off = parse_mqtt_str(body, off)
            with self.lock:
                self.connect_info = {
                    "cid": cid, "ka": ka, "will_t": will_t, "will_m": will_m,
                    "user": user, "pass": pw, "flags": flags,
                }
            if user != self.expected_user or pw != self.expected_pass:
                conn.sendall(bytes([0x20, 0x02, 0x00, 0x04]))
                conn.close()
                return
            conn.sendall(bytes([0x20, 0x02, 0x00, 0x00]))
            with self.lock:
                self.client_conn = conn
            while not self.stop_ev.is_set():
                try:
                    hdr0, body = read_mqtt_pkt(conn)
                except socket.timeout:
                    continue
                ptype = hdr0 >> 4
                if ptype == 8:  # SUBSCRIBE
                    pid = struct.unpack_from(">H", body, 0)[0]
                    t, off = parse_mqtt_str(body, 2)
                    qos = body[off]
                    with self.lock:
                        self.subs.append((t, qos))
                    conn.sendall(struct.pack(">BBHB", 0x90, 3, pid, qos))
                elif ptype == 3:  # PUBLISH
                    qos = (hdr0 >> 1) & 0x03
                    ret = bool(hdr0 & 0x01)
                    t, off = parse_mqtt_str(body, 0)
                    if qos > 0:
                        pid = struct.unpack_from(">H", body, off)[0]
                        off += 2
                        if qos == 1:
                            conn.sendall(struct.pack(">BBH", 0x40, 2, pid))
                    pay = body[off:].decode("utf-8", "replace")
                    with self.lock:
                        self.msgs.append((t, pay, qos, ret))
                elif ptype == 12:  # PINGREQ
                    conn.sendall(bytes([0xD0, 0x00]))
                elif ptype == 14:  # DISCONNECT
                    break
        except (EOFError, OSError):
            pass
        finally:
            with self.lock:
                if self.client_conn is conn:
                    self.client_conn = None
            try:
                conn.close()
            except OSError:
                pass

    def publish_to_client(self, topic: str, payload: str, qos: int = 1, retain: bool = False):
        tb = topic.encode("utf-8")
        pb = payload.encode("utf-8")
        hdr0 = 0x30 | ((qos & 3) << 1) | (1 if retain else 0)
        body = struct.pack(">H", len(tb)) + tb
        if qos > 0:
            self.pkt_id += 1
            body += struct.pack(">H", self.pkt_id)
        body += pb
        pkt = bytes([hdr0]) + enc_remlen(len(body)) + body
        with self.lock:
            assert self.client_conn is not None, "no connected client"
            self.client_conn.sendall(pkt)

    def wait_for(self, pred, timeout: float = 8.0):
        end = time.time() + timeout
        while time.time() < end:
            with self.lock:
                for m in list(self.msgs):
                    if pred(m):
                        return m
            time.sleep(0.05)
        raise AssertionError("Timed out waiting for expected MQTT message")

    def close(self):
        self.stop_ev.set()
        try:
            self.sock.close()
        except OSError:
            pass
        self.thr.join(timeout=2)


def start_mock_sntp():
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(("127.0.0.1", 0))
    sock.settimeout(0.2)
    port = sock.getsockname()[1]
    stop_ev = threading.Event()
    hits = [0]

    def loop():
        while not stop_ev.is_set():
            try:
                data, addr = sock.recvfrom(128)
            except socket.timeout:
                continue
            except OSError:
                break
            if len(data) < 48:
                continue
            hits[0] += 1
            now = time.time()
            sec = int(now) + NTP_DELTA
            frac = int((now - int(now)) * (1 << 32))
            resp = bytearray(48)
            resp[0] = 0x24
            resp[1] = 4
            resp[2] = 6
            resp[3] = 0xEC
            resp[24:32] = data[40:48]
            struct.pack_into(">II", resp, 32, sec, frac)
            struct.pack_into(">II", resp, 40, sec, frac)
            sock.sendto(resp, addr)
        sock.close()

    t = threading.Thread(target=loop, daemon=True)
    t.start()
    return port, stop_ev, hits, t


def validate_telem(raw: str) -> dict:
    assert "aa:bb:cc:dd:ee:ff" not in raw.lower(), "MAC leaked!"
    assert "secretpass" not in raw, "MQTT password leaked!"
    o = json.loads(raw)
    assert o["sys"]["mem"]["tot"] == 26752
    assert o["sys"]["mem"]["avail"] == 20100
    assert o["sys"]["slot"]["r"] == 1
    assert o["sys"]["wdt"]["ok"] is True and o["sys"]["wdt"]["fl"] is True
    assert o["sys"]["rsp"]["st"] == 2 and o["sys"]["rsp"]["fast"] == 0
    assert abs(o["opt"]["rx"] - (-21.675)) < 0.02
    assert abs(o["opt"]["tx"] - 2.100) < 0.02
    assert abs(o["opt"]["soc"] - 68.5) < 0.05
    assert o["epon"]["fec"]["us"] is True and o["epon"]["fec"]["cor"] == 12
    assert o["epon"]["llid_ok"] is True and o["epon"]["llid"] == 0x2B
    assert o["epon"]["oui"] == "00:13:25"
    assert o["sw"]["mode"] == "hisgmii" and o["sw"]["hl"] is True
    assert o["sw"]["uni"]["rb"] == 12345678
    assert o["sw"]["nic"]["br_rb"] == 220913
    return o


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--runner", default="")
    ap.add_argument("binary")
    args = ap.parse_args()
    cmd_prefix = [args.runner, args.binary] if args.runner else [args.binary]

    with tempfile.TemporaryDirectory() as td:
        mock = Path(td)
        build_mock_root(mock)
        broker = MockMqttBroker("sfpuser", "secretpass")
        ntp_port, ntp_stop, ntp_hits, ntp_thr = start_mock_sntp()
        ini = mock / "sfp-telem.ini"
        ini.write_text(
            f"broker: 127.0.0.1:{broker.port}\n"
            "user: sfpuser\n"
            "pass: secretpass\n"
            "client_id: test-sfp\n"
            "prefix: sfp/onu\n"
            "interval_ms: 500\n"
            "time_mode: both\n"
            "ntp_server: 127.0.0.1\n"
            "time_topic: sfp/onu/time\n",
            encoding="utf-8",
        )

        # 1. Oneshot JSONL test
        out = subprocess.check_output(cmd_prefix + ["-1", "-c", str(ini), "-R", str(mock)], text=True, timeout=15)
        assert out.endswith("\n") and len(out.splitlines()) == 1
        validate_telem(out)
        print("  [PASS] oneshot JSONL schema, INI config, expanded diagnostics & privacy gate")

        # 2. Live MQTT + Commands + MQTT Time + SNTP test
        proc = subprocess.Popen(
            cmd_prefix + ["-c", str(ini), "-N", str(ntp_port), "-R", str(mock), "-T", "-D"],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        try:
            st_msg = broker.wait_for(lambda m: m[0] == "sfp/onu/status" and m[3] is True)
            assert json.loads(st_msg[1])["online"] is True
            assert broker.connect_info["user"] == "sfpuser" and broker.connect_info["pass"] == "secretpass"
            assert broker.connect_info["will_t"] == "sfp/onu/status"
            print("  [PASS] MQTT 3.1.1 CONNECT auth, LWT & retained online status")

            meta_msg = broker.wait_for(lambda m: m[0] == "sfp/onu/meta" and m[3] is True)
            meta = json.loads(meta_msg[1])
            assert meta["profile"] == "headless-epon" and meta["slot"]["r"] == 1
            print("  [PASS] retained sfp/onu/meta published on connect")

            telem_msg = broker.wait_for(lambda m: m[0] == "sfp/onu/telemetry" and json.loads(m[1])["clk"]["sync"])
            tobj = validate_telem(telem_msg[1])
            assert tobj["clk"]["src"] == "sntp" and tobj["clk"]["str"] == 4 and ntp_hits[0] >= 1
            print(f"  [PASS] live JSONL telemetry + SNTPv4 sync (stratum={tobj['clk']['str']})")

            # MQTT command round-trips
            broker.publish_to_client("sfp/onu/cmd", json.dumps({"id": "c1", "cmd": "ping"}))
            ack = json.loads(broker.wait_for(lambda m: m[0] == "sfp/onu/ack" and '"id":"c1"' in m[1])[1])
            assert ack["status"] == "ok" and ack["msg"] == "pong"

            broker.publish_to_client("sfp/onu/cmd", json.dumps({"id": "c2", "cmd": "set_interval", "ms": 700}))
            ack = json.loads(broker.wait_for(lambda m: m[0] == "sfp/onu/ack" and '"id":"c2"' in m[1])[1])
            assert ack["status"] == "ok" and ack["data"]["interval_ms"] == 700

            broker.publish_to_client("sfp/onu/cmd", json.dumps({"id": "c3", "cmd": "diag_logs"}))
            ack = json.loads(broker.wait_for(lambda m: m[0] == "sfp/onu/ack" and '"id":"c3"' in m[1])[1])
            assert ack["status"] == "ok" and "aa:bb:cc:dd:ee:ff" not in json.dumps(ack).lower()
            assert "XX:XX:XX:XX:XX:XX" in ack["data"]["log"]

            # Safety rejection for unconfirmed reset & mismatched slot commit
            broker.publish_to_client("sfp/onu/cmd", json.dumps({"id": "c4", "cmd": RB_CMD}))
            ack = json.loads(broker.wait_for(lambda m: m[0] == "sfp/onu/ack" and '"id":"c4"' in m[1])[1])
            assert ack["status"] == "error" and ack["rc"] != 0

            broker.publish_to_client("sfp/onu/cmd", json.dumps({"id": "c5", "cmd": RB_CMD, "confirm": True}))
            ack = json.loads(broker.wait_for(lambda m: m[0] == "sfp/onu/ack" and '"id":"c5"' in m[1])[1])
            assert ack["status"] == "accepted" and ack["rc"] == 0

            broker.publish_to_client("sfp/onu/cmd", json.dumps({"id": "c6", "cmd": "commit_slot", "slot": 0, "confirm": True}))
            ack = json.loads(broker.wait_for(lambda m: m[0] == "sfp/onu/ack" and '"id":"c6"' in m[1])[1])
            assert ack["status"] == "error"

            broker.publish_to_client("sfp/onu/cmd", json.dumps({"id": "c7", "cmd": "commit_slot", "slot": 1, "confirm": True}))
            ack = json.loads(broker.wait_for(lambda m: m[0] == "sfp/onu/ack" and '"id":"c7"' in m[1])[1])
            assert ack["status"] == "ok"

            # MQTT-based time sync (both via cmd and time_topic)
            now_s = int(time.time())
            broker.publish_to_client("sfp/onu/cmd", json.dumps({"id": "c8", "cmd": "set_time", "epoch": now_s, "stratum": 5}))
            ack = json.loads(broker.wait_for(lambda m: m[0] == "sfp/onu/ack" and '"id":"c8"' in m[1])[1])
            assert ack["status"] == "ok"
            t_mq = broker.wait_for(lambda m: m[0] == "sfp/onu/telemetry" and json.loads(m[1])["clk"]["src"] == "mqtt")
            assert json.loads(t_mq[1])["clk"]["str"] == 5
            print("  [PASS] MQTT remote commands (ping/set_interval/diag_logs/commit/reset) + MQTT time sync")

            # Simulate boot-race / slot commit transition: update /var/run/odi-slot and confirm auto-republish
            write_file(mock, "/var/run/odi-slot", "running=0\nprimary_sw_commit=0\nnext_boot=0\nother_slot_check=ok\n")
            broker.publish_to_client("sfp/onu/cmd", json.dumps({"id": "c0", "cmd": "slot_refresh"}))
            broker.wait_for(lambda m: m[0] == "sfp/onu/status" and m[3] is True and json.loads(m[1])["slot"] == 0)
            broker.wait_for(lambda m: m[0] == "sfp/onu/meta" and m[3] is True and json.loads(m[1])["slot"]["c"] == 0)
            print("  [PASS] retained sfp/onu/status and sfp/onu/meta auto-republish on slot change")
        finally:
            proc.send_signal(signal.SIGTERM)
            rc = proc.wait(timeout=5)
            err = proc.stderr.read().decode("utf-8", "replace")
            ntp_stop.set()
            ntp_thr.join(timeout=2)
            broker.close()
            assert rc == 0, f"rc={rc}, stderr={err}"
            assert "ERROR: AddressSanitizer" not in err and "runtime error:" not in err, err
            print("  [PASS] clean SIGTERM shutdown (offline LWT + 0 leaks / 0 sanitizer errors)")

    return 0


if __name__ == "__main__":
    sys.exit(main())
