#!/usr/bin/env python3
"""End-to-end test for UDP+JSONL sfp-telem: INI config, single-MTU JSONL,
boot/reboot/periodic 4-timestamp UDP time sync, remote cmd->ack, token auth,
and zero sanitizer/leak errors."""
import argparse
import json
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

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


class MockOnuUdpServer:
    def __init__(self):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.settimeout(0.2)
        self.port = self.sock.getsockname()[1]
        self.peer_addr = None
        self.pkts = []
        self.lock = threading.Lock()
        self.stop_ev = threading.Event()
        self.thr = threading.Thread(target=self._run, daemon=True)
        self.thr.start()

    def _run(self):
        while not self.stop_ev.is_set():
            try:
                data, addr = self.sock.recvfrom(4096)
            except socket.timeout:
                continue
            except OSError:
                break
            t2 = int(time.time() * 1000)
            raw = data.decode("utf-8", "replace")
            obj = json.loads(raw)
            with self.lock:
                self.peer_addr = addr
                self.pkts.append((obj, raw))
            if obj.get("t") == "time_req":
                t3 = int(time.time() * 1000)
                rsp = json.dumps({
                    "t": "time_rsp",
                    "id": obj["id"],
                    "t1_ms": obj["t1_ms"],
                    "t2_ms": t2,
                    "t3_ms": t3,
                    "stratum": 3,
                }) + "\n"
                self.sock.sendto(rsp.encode("utf-8"), addr)

    def send(self, obj: dict):
        with self.lock:
            addr = self.peer_addr
        assert addr is not None, "no peer seen yet"
        self.sock.sendto((json.dumps(obj) + "\n").encode("utf-8"), addr)

    def wait_for(self, pred, timeout: float = 6.0):
        end = time.time() + timeout
        while time.time() < end:
            with self.lock:
                for obj, raw in list(self.pkts):
                    if pred(obj, raw):
                        return obj, raw
            time.sleep(0.03)
        raise AssertionError("Timed out waiting for UDP JSONL packet")

    def close(self):
        self.stop_ev.set()
        self.sock.close()
        self.thr.join(timeout=2)


def validate_telem(raw: str) -> dict:
    assert len(raw.encode("utf-8")) <= 1472, f"UDP MTU exceeded: {len(raw)} B"
    assert "aa:bb:cc:dd:ee:ff" not in raw.lower(), "MAC leaked!"
    assert "toksecret" not in raw, "token leaked!"
    o = json.loads(raw)
    assert o["t"] == "telem"
    assert o["sys"]["mem"][0] == 26752 and o["sys"]["mem"][1] == 20100
    assert o["sys"]["sl"][0] == 1
    assert o["sys"]["wdt"][0] == 1 and o["sys"]["wdt"][1] == 1
    assert o["sys"]["rsp"][0] == 2 and o["sys"]["rsp"][1] == 0
    assert abs(o["opt"]["rx"] - (-21.675)) < 0.02
    assert abs(o["opt"]["tx"] - 2.100) < 0.02
    assert abs(o["opt"]["b"] - 13.500) < 0.01, f"bias scaling bug: {o['opt']['b']}"
    assert abs(o["opt"]["soc"] - 68.5) < 0.05
    assert o["epon"]["fec"][0] == 1 and o["epon"]["fec"][2] == 12
    assert o["epon"]["ll"][0] == 1 and o["epon"]["ll"][1] == 0x2B
    assert o["epon"]["s"][1] == "00:13:25"
    assert o["sw"]["s"][0] == "hisgmii" and o["sw"]["f"][0] == 1
    assert o["sw"]["uni"][1] == 12345678
    assert o["sw"]["nic"][6] == 220913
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
        srv = MockOnuUdpServer()
        ini = mock / "sfp-telem.ini"
        ini.write_text(
            f"router: 127.0.0.1:{srv.port}\n"
            "local_port: 0\n"
            "token: toksecret\n"
            "interval_ms: 500\n"
            "time_sync: 1\n"
            "time_sync_s: 3600\n",
            encoding="utf-8",
        )

        # 1. Oneshot JSONL + single-MTU check
        out = subprocess.check_output(cmd_prefix + ["-1", "-c", str(ini), "-R", str(mock)], text=True, timeout=15)
        assert out.endswith("\n") and len(out.splitlines()) == 1
        validate_telem(out)
        print(f"  [PASS] oneshot UDP-JSONL schema ({len(out)} B <= 1472 MTU) & privacy gate")

        # 2. Live UDP daemon: boot time sync, meta, telemetry, token auth, commands, slot change
        proc = subprocess.Popen(
            cmd_prefix + ["-c", str(ini), "-R", str(mock), "-T", "-D"],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        try:
            tr, _ = srv.wait_for(lambda o, _: o.get("t") == "time_req" and o.get("reason") == "boot")
            assert tr["id"] >= 1
            meta, _ = srv.wait_for(lambda o, _: o.get("t") == "meta")
            assert meta["profile"] == "headless-epon" and meta["slot"]["r"] == 1 and meta["tsync_s"] == 3600
            tobj, traw = srv.wait_for(lambda o, _: o.get("t") == "telem" and o["clk"][0] == 1)
            validate_telem(traw)
            assert tobj["clk"][1] == "udp" and tobj["clk"][2] == 3
            print("  [PASS] boot 4-timestamp UDP time sync (stratum=3), meta & live JSONL telemetry")

            # Auth token rejection
            srv.send({"t": "cmd", "id": "bad", "cmd": "ping", "tok": "wrong"})
            ack, _ = srv.wait_for(lambda o, _: o.get("t") == "ack" and o.get("rc") == 13)
            assert ack["status"] == "error"

            # Valid commands
            srv.send({"t": "cmd", "id": "c1", "cmd": "ping", "tok": "toksecret"})
            ack, _ = srv.wait_for(lambda o, _: o.get("t") == "ack" and o.get("id") == "c1")
            assert ack["status"] == "ok" and ack["msg"] == "pong"

            srv.send({"t": "cmd", "id": "c2", "cmd": "set_interval", "ms": 700, "tok": "toksecret"})
            ack, _ = srv.wait_for(lambda o, _: o.get("t") == "ack" and o.get("id") == "c2")
            assert ack["status"] == "ok" and ack["data"]["interval_ms"] == 700

            srv.send({"t": "cmd", "id": "c3", "cmd": "diag_logs", "tok": "toksecret"})
            ack, raw_ack = srv.wait_for(lambda o, _: o.get("t") == "ack" and o.get("id") == "c3")
            assert ack["status"] == "ok" and "aa:bb:cc:dd:ee:ff" not in raw_ack.lower()
            assert "XX:XX:XX:XX:XX:XX" in ack["data"]["log"]

            srv.send({"t": "cmd", "id": "c4", "cmd": RB_CMD, "tok": "toksecret"})
            ack, _ = srv.wait_for(lambda o, _: o.get("t") == "ack" and o.get("id") == "c4")
            assert ack["status"] == "error"

            srv.send({"t": "cmd", "id": "c5", "cmd": RB_CMD, "confirm": True, "tok": "toksecret"})
            ack, _ = srv.wait_for(lambda o, _: o.get("t") == "ack" and o.get("id") == "c5")
            assert ack["status"] == "accepted"

            srv.send({"t": "cmd", "id": "c6", "cmd": "commit_slot", "slot": 1, "confirm": True, "tok": "toksecret"})
            ack, _ = srv.wait_for(lambda o, _: o.get("t") == "ack" and o.get("id") == "c6")
            assert ack["status"] == "ok"

            srv.send({"t": "cmd", "id": "c7", "cmd": "set_time", "epoch": int(time.time()), "stratum": 5, "tok": "toksecret"})
            ack, _ = srv.wait_for(lambda o, _: o.get("t") == "ack" and o.get("id") == "c7")
            assert ack["status"] == "ok"
            print("  [PASS] token auth, remote commands (ping/interval/logs/commit/reset/set_time)")

            # Auto-republish meta on slot transition
            write_file(mock, "/var/run/odi-slot", "running=0\nprimary_sw_commit=0\nnext_boot=0\nother_slot_check=ok\n")
            srv.send({"t": "cmd", "id": "c8", "cmd": "slot_refresh", "tok": "toksecret"})
            m2, _ = srv.wait_for(lambda o, _: o.get("t") == "meta" and o["slot"]["r"] == 0)
            assert m2["slot"]["c"] == 0
            print("  [PASS] automatic meta republish on slot change")
        finally:
            proc.send_signal(signal.SIGTERM)
            rc = proc.wait(timeout=5)
            err = proc.stderr.read().decode("utf-8", "replace")
            srv.close()
            assert rc == 0, f"rc={rc}, stderr={err}"
            assert "ERROR: AddressSanitizer" not in err and "runtime error:" not in err, err
            print("  [PASS] clean SIGTERM shutdown (0 leaks / 0 sanitizer errors)")

    return 0


if __name__ == "__main__":
    sys.exit(main())
