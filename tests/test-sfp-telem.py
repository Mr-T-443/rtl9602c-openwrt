#!/usr/bin/env python3
"""End-to-end host & QEMU-MIPS test for sfp-telem (JSONL, optics math, privacy, HTTP, SNTP)."""
import argparse
import gzip
import json
import os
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
        "MemFree:           15200 kB\n"
        "MemAvailable:      19840 kB\n"
        "Cached:             4100 kB\n"
        "Slab:               1450 kB\n",
    )
    write_file(base, "/proc/uptime", "3456.78 3200.10\n")
    write_file(base, "/proc/loadavg", "0.12 0.08 0.05 1/24 412\n")
    write_file(base, "/sys/class/hwmon/hwmon0/temp1_input", "68500\n")
    write_file(base, "/sys/module/odi_switch/parameters/host_link", "1\n")
    write_file(base, "/sys/module/odi_switch/parameters/host_pause", "N\n")
    write_file(base, "/sys/module/odi_switch/parameters/host_autoneg", "Y\n")
    write_file(base, "/sys/module/odi_switch/parameters/host_forced", "Y\n")
    write_file(base, "/sys/module/odi_switch/parameters/sfp_mirror_state", "on\n")
    write_file(base, "/var/run/host-serdes", "setting=hisgmii\nrunning=hisgmii\nphase=steady\n")
    write_file(
        base,
        "/var/run/odi-slot",
        "running=0\nprimary_sw_commit=0\nnext_boot=0\nother_slot_check=ok\n",
    )
    write_file(base, "/etc/version", "openwrt-rtl9602c-headless-epon-test -- Fri Dec 18 2026\n")
    # temp=45125mC, volt=3225000uV, bias=13500uA, rx_uw10=68 (~-21.675 dBm), tx_uw10=16218 (~+2.100 dBm)
    write_file(base, "/var/run/mock-ddm", "45125 3225000 13500 68 16218 0 0 0\n")
    write_file(
        base,
        "/proc/odi_epon/status",
        "mode epon\nactive 1\nlaser 1\nsignal 1\nsignal_detect 1\nrx_sync 1\n"
        "rx_state 0x111\nfec_us 0\nfec_ds 0\n"
        "llid 0 valid 1 llid 0x002b mac aa:bb:cc:dd:ee:ff flows 1\n"
        "mac_discovery_gates_rx 1200\nmac_register_req_tx 2\nmac_register_ack_tx 2\n"
        "mac_filter other_llid 999999 0x032914 0 0x032918 123 crc8_errors 0\n"
        "mac_llid0 reports_tx 50000 gates_rx 50010 frames_rx 75000\n"
        "mac_llid0_frames_tx_by_queue 25000 0 0 0 0 0 0 0 400 0\n"
        "los 1\ncdr_resets 0\nregistrations 2\nderegistered 0\nrefused 0\n"
        "oam_rx 400\noam_tx 400\noam_rx_dropped 0\noam_tx_dropped 0\n",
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
        "ctr etherStatsDropEvents 0\nctr etherStatsCRCAlignErrors 0\n"
        "ctr ifInBroadcastPkts 12\nctr etherStatsTxBroadcastPkts 34\n"
        "ctr etherStatsRxOversizePkts 5\nctr etherStatsTxOversizePkts 6\n",
    )


def pick_free_tcp_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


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
            resp[0] = 0x24  # LI=0, VN=4, Mode=4 (Server)
            resp[1] = 4     # Stratum 4
            resp[2] = 6
            resp[3] = 0xEC
            resp[24:32] = data[40:48]  # Originate timestamp
            struct.pack_into(">II", resp, 32, sec, frac)  # Receive
            struct.pack_into(">II", resp, 40, sec, frac)  # Transmit
            sock.sendto(resp, addr)
        sock.close()

    t = threading.Thread(target=loop, daemon=True)
    t.start()
    return port, stop_ev, hits, t


def http_get(port: int, path: str, method: str = "GET"):
    with socket.create_connection(("127.0.0.1", port), timeout=5) as s:
        s.sendall(f"{method} {path} HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n".encode())
        chunks = []
        while True:
            c = s.recv(65536)
            if not c:
                break
            chunks.append(c)
    raw = b"".join(chunks)
    hdr_b, _, body = raw.partition(b"\r\n\r\n")
    hdr_lines = hdr_b.decode("iso-8859-1").split("\r\n")
    status = int(hdr_lines[0].split()[1])
    hdrs = {}
    for ln in hdr_lines[1:]:
        if ":" in ln:
            k, v = ln.split(":", 1)
            hdrs[k.strip().lower()] = v.strip()
    return status, hdrs, body


def validate_sample(raw_line: str) -> dict:
    assert "aa:bb:cc:dd:ee:ff" not in raw_line.lower(), "MAC leaked into JSONL!"
    obj = json.loads(raw_line)
    assert obj["sys"]["mem"]["total_kb"] == 26752
    assert obj["sys"]["mem"]["avail_kb"] == 19840
    assert obj["sys"]["slot"]["running"] == 0
    assert obj["sys"]["slot"]["other_check"] == "ok"
    assert abs(obj["opt"]["rx_dbm"] - (-21.675)) < 0.02, f"rx_dbm={obj['opt']['rx_dbm']}"
    assert abs(obj["opt"]["tx_dbm"] - 2.100) < 0.02, f"tx_dbm={obj['opt']['tx_dbm']}"
    assert abs(obj["opt"]["soc_c"] - 68.5) < 0.05
    assert abs(obj["opt"]["temp_c"] - 45.125) < 0.01
    assert obj["epon"]["llid_valid"] is True and obj["epon"]["llid"] == 0x2B
    assert obj["epon"]["oam_ok"] is True and obj["epon"]["olt_oui"] == "00:13:25"
    assert obj["sw"]["mode"] == "hisgmii" and obj["sw"]["host_link"] is True
    assert obj["sw"]["uni"]["rx_b"] == 12345678
    return obj


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--runner", default="", help="Optional emulator e.g. qemu-mips-static")
    ap.add_argument("binary")
    args = ap.parse_args()

    cmd_prefix = [args.runner, args.binary] if args.runner else [args.binary]
    repo_root = Path(__file__).resolve().parent.parent
    html_expected = (repo_root / "web/sfp-dashboard.html").read_bytes()

    with tempfile.TemporaryDirectory() as td:
        mock = Path(td)
        build_mock_root(mock)

        # 1. Oneshot JSONL test
        out = subprocess.check_output(cmd_prefix + ["-1", "-R", str(mock)], text=True, timeout=15)
        assert out.endswith("\n") and len(out.splitlines()) == 1
        validate_sample(out)
        print("  [PASS] oneshot JSONL schema, fixed-point optics dBm & privacy gate")

        # 2. Live HTTP + ring buffer + SNTP test
        http_port = pick_free_tcp_port()
        ntp_port, ntp_stop, ntp_hits, ntp_thr = start_mock_sntp()
        proc = subprocess.Popen(
            cmd_prefix + ["-p", str(http_port), "-i", "500", "-n", "127.0.0.1",
                          "-N", str(ntp_port), "-R", str(mock), "-T"],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        try:
            # Wait for HTTP + at least 2 samples + SNTP reply (~1.8s)
            deadline = time.time() + 12.0
            synced_obj = None
            while time.time() < deadline:
                if proc.poll() is not None:
                    raise RuntimeError(f"daemon exited early: {proc.stderr.read().decode()}")
                try:
                    st, hdrs, body = http_get(http_port, "/telemetry.jsonl")
                    if st == 200 and body.startswith(b"{"):
                        obj = validate_sample(body.decode("utf-8"))
                        if obj["ntp"]["synced"] and obj["seq"] >= 3:
                            synced_obj = obj
                            break
                except OSError:
                    pass
                time.sleep(0.25)
            assert synced_obj is not None, "Timed out waiting for SNTP sync + samples"
            assert synced_obj["ntp"]["stratum"] == 4
            assert synced_obj["ntp"]["syncs"] >= 1
            assert ntp_hits[0] >= 1
            print(f"  [PASS] live SNTPv4 sync (stratum={synced_obj['ntp']['stratum']}, rtt={synced_obj['ntp']['rtt_ms']}ms)")

            # History ring buffer
            st, hdrs, body = http_get(http_port, "/telemetry.jsonl?history=10")
            assert st == 200 and hdrs.get("access-control-allow-origin") == "*"
            lines = [ln for ln in body.decode("utf-8").splitlines() if ln.strip()]
            assert len(lines) >= 3
            seqs = [validate_sample(ln)["seq"] for ln in lines]
            assert seqs == sorted(seqs) and len(set(seqs)) == len(seqs)
            print(f"  [PASS] JSONL ring buffer history ({len(lines)} samples, seqs={seqs})")

            # Gzipped embedded HTML dashboard
            st, hdrs, body = http_get(http_port, "/")
            assert st == 200 and hdrs.get("content-encoding") == "gzip"
            decompressed = gzip.decompress(body)
            assert decompressed == html_expected
            print(f"  [PASS] embedded gzip HTML dashboard ({len(body)} B gz -> {len(decompressed)} B raw)")

            # Health, CORS OPTIONS, 404
            st, _, body = http_get(http_port, "/health")
            assert st == 200 and json.loads(body.decode())["ok"] is True
            st, hdrs, _ = http_get(http_port, "/telemetry.jsonl", method="OPTIONS")
            assert st == 204 and hdrs.get("access-control-allow-origin") == "*"
            st, hdrs, body = http_get(http_port, "/", method="HEAD")
            assert st == 200 and hdrs.get("content-encoding") == "gzip" and body == b""
            st, _, _ = http_get(http_port, "/nonexistent")
            assert st == 404
            print("  [PASS] /health, CORS OPTIONS, 404 negative check")
        finally:
            ntp_stop.set()
            proc.send_signal(signal.SIGTERM)
            rc = proc.wait(timeout=5)
            err = proc.stderr.read().decode("utf-8", "replace")
            ntp_thr.join(timeout=2)
            assert rc == 0, f"non-zero exit rc={rc}, stderr={err}"
            assert "ERROR: AddressSanitizer" not in err and "runtime error:" not in err, err
            print("  [PASS] clean SIGTERM shutdown (0 leaks / 0 sanitizer errors)")

    return 0


if __name__ == "__main__":
    sys.exit(main())
