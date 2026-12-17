"""Exercise the installed RPC script with isolated, synthetic and adversarial procfs/sysfs data."""
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

FILES = Path("package/luci-app-xpon/files")
BACKEND = FILES / "usr/libexec/rpcd/xpon"


def epon(valid=1, signal=1, active=1):
    lines = [
        "mode epon",
        f"active {active}",
        "laser 1",
        f"signal {signal}",
        f"signal_detect {signal}",
        f"rx_sync {signal}",
        "fec_us 1",
        "fec_ds 0",
        "los 3",
        "cdr_resets 4",
        "registrations 2",
        "deregistered 1",
        "oam_rx 42",
        "oam_tx 41",
    ]
    lines += [
        f"llid {i} valid {valid if i == 2 else 0} llid 0x1234 mac PRIVATE flows 0"
        for i in range(8)
    ]
    return "\n".join(lines) + "\n"


class Status(unittest.TestCase):
    def query(self, ep="", gp="", host="", serdes="", oam="", ddm="",
              soctemp="", slot="", build="", release="", mem=""):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            script = BACKEND.read_text()
            mapping = [
                ("/proc/odi_epon/status", ep),
                ("/proc/odi_gpon/status", gp),
                ("/sys/module/odi_switch/parameters/host_link", host),
                ("/var/run/host-serdes", serdes),
                ("/var/run/xpon-oam", oam),
                ("/var/run/xpon-ddm", ddm),
                ("/var/run/odi-slot", slot),
                ("/etc/odi-build", build),
                ("/etc/openwrt_release", release),
                ("/proc/meminfo", mem),
            ]
            for path, data in mapping:
                f = root / path[1:]
                f.parent.mkdir(parents=True, exist_ok=True)
                if data:
                    f.write_text(data)
                script = script.replace(path, str(f))

            hwmon_dir = root / "sys/class/hwmon/hwmon0"
            hwmon_dir.mkdir(parents=True, exist_ok=True)
            if soctemp:
                (hwmon_dir / "name").write_text("rtl9602c_soc\n")
                (hwmon_dir / "temp1_input").write_text(soctemp)
            script = script.replace("/sys/class/hwmon/hwmon*", str(root / "sys/class/hwmon/hwmon*"))

            out = subprocess.check_output(["sh", "-c", script, "xpon", "call", "status"], text=True)
        for secret in ("PRIVATE", "SECRET_SN", "SECRET_MAC", "SECRET_PW"):
            self.assertNotIn(secret, out)
        return json.loads(out)

    def test_missing(self):
        data = self.query()
        self.assertEqual(data["mode"], "unknown")
        self.assertEqual(data["state"], "unknown")
        self.assertEqual(data["signal"], "unknown")
        self.assertEqual(data["host"], "unknown")
        self.assertEqual(data["optics"]["rx_power"], "unknown")
        self.assertEqual(data["system"]["slot_running"], "unknown")

    def test_gpon_all_states_and_counters(self):
        for n in range(1, 8):
            gp = (
                f"state {n} (O{n})\n"
                f"in_state_s 3661\n"
                f"o7_hold keep 1 held {1 if n == 7 else 0}\n"
                f"sn SECRET_SN\n"
                f"alloc_ids 2 256 257\n"
                f"rei_count 5\n"
                f"to1_expiries 1\n"
                f"to2_expiries 2\n"
                f"laser on 1 ldd_id 1 unverified 0\n"
                f"last_los_ms 1200 state 2\n"
            )
            data = self.query("mode none\n", gp, "1\n", serdes="2500basex\n")
            self.assertEqual((data["mode"], data["state"], data["host"]), ("GPON", f"O{n}", "up"))
            self.assertEqual(data["host_speed"], "2500BASE-X")
            self.assertEqual(data["uptime_s"], 3661)
            self.assertEqual(data["errors"], 8)
            self.assertEqual(data["laser"], "on")
            if n == 5:
                self.assertEqual(data["provisioning"], "omci/alloc active")

    def test_epon_states_oam_and_counters(self):
        data = self.query(
            epon(),
            "state 5 (O5)\n",
            "0\n",
            oam="state operational\nmac SECRET_MAC\noam_complete 1\nauth ok\n",
        )
        self.assertEqual(data["mode"], "EPON")
        self.assertEqual(data["state"], "valid LLID")
        self.assertEqual(data["signal"], "present")
        self.assertEqual(data["host"], "down")
        self.assertEqual(data["llid_valid"], 1)
        self.assertEqual(data["oam_state"], "complete (auth ok)")
        self.assertEqual(data["provisioning"], "oam complete")
        self.assertEqual(data["los_events"], 3)
        self.assertEqual(data["errors"], 5)
        self.assertEqual((data["fec_us"], data["fec_ds"]), ("on", "off"))
        self.assertEqual((data["oam_rx"], data["oam_tx"]), (42, 41))

        self.assertEqual(self.query(epon(valid=0))["state"], "no valid LLID")
        self.assertEqual(self.query(epon(signal=0))["state"], "no signal")
        self.assertEqual(self.query(epon(active=0))["state"], "inactive")

    def test_optics_slot_firmware_and_memory(self):
        ddm = (
            "Temperature: 44.2 C\n"
            "Voltage: 3.31 V\n"
            "Bias Current: 12.4 mA\n"
            "Tx Power: 2.15 dBm\n"
            "Rx Power: -18.40 dBm\n"
        )
        slot = (
            "running=1\n"
            "primary_sw_commit=0\n"
            "next_boot=0\n"
            "uncommitted=1\n"
            "other_slot_check=ok\n"
        )
        mem = "MemTotal:       30720 kB\nMemFree:        18432 kB\nMemAvailable:   24576 kB\n"
        data = self.query(
            epon(),
            ddm=ddm,
            soctemp="51250\n",
            slot=slot,
            build="version openwrt-rtl9602c-exp\n",
            mem=mem,
        )
        self.assertEqual(data["optics"]["rx_power"], "-18.40 dBm")
        self.assertEqual(data["optics"]["tx_power"], "2.15 dBm")
        self.assertEqual(data["optics"]["voltage"], "3.31 V")
        self.assertEqual(data["optics"]["temperature"], "44.2 C")
        self.assertEqual(data["optics"]["bias_current"], "12.4 mA")
        self.assertEqual(data["optics"]["soc_temp"], "51.2 C")
        self.assertEqual(data["system"]["firmware"], "openwrt-rtl9602c-exp")
        self.assertEqual(data["system"]["slot_running"], "1")
        self.assertEqual(data["system"]["slot_committed"], "0")
        self.assertEqual(data["system"]["rollback_status"], "trial (uncommitted)")
        self.assertEqual(data["system"]["slot_next_boot"], "0")
        self.assertEqual(data["system"]["other_slot_check"], "ok")
        self.assertEqual(data["system"]["mem_total_kb"], 30720)
        self.assertEqual(data["system"]["mem_avail_kb"], 24576)

    def test_malformed_and_hostile_inputs(self):
        self.assertEqual(self.query("mode epon\nsignal 1\nllid 0 valid 1\n")["state"], "unknown")
        self.assertEqual(self.query(gp="state 5 (O1)\n")["mode"], "unknown")
        # Attempt JSON injection and out-of-range temperature via hostile text
        hostile = self.query(
            ddm='Rx Power: ";rm -rf /\nTx Power: NaN\n',
            soctemp="999999999\n",
            build='version v1"bad\\n\n',
            slot="running=9\nuncommitted=maybe\n",
        )
        self.assertEqual(hostile["optics"]["rx_power"], "unknown")
        self.assertEqual(hostile["optics"]["tx_power"], "unknown")
        self.assertEqual(hostile["optics"]["soc_temp"], "unknown")
        self.assertEqual(hostile["system"]["slot_running"], "unknown")
        self.assertEqual(hostile["system"]["rollback_status"], "unknown")
        self.assertNotIn('"', hostile["system"]["firmware"])

    def test_api_and_files(self):
        self.assertEqual(json.loads(subprocess.check_output([BACKEND, "list"])), {"status": {}})
        self.assertNotEqual(subprocess.run([BACKEND, "call", "set"]).returncode, 0)
        acl = json.loads((FILES / "usr/share/rpcd/acl.d/luci-app-xpon.json").read_text())["luci-app-xpon"]
        self.assertNotIn("write", acl)
        self.assertEqual(acl["read"], {"ubus": {"xpon": ["status"]}})
        menu = json.loads((FILES / "usr/share/luci/menu.d/luci-app-xpon.json").read_text())
        self.assertEqual(menu["admin/status/xpon"]["action"]["path"], "status/xpon")
        self.assertTrue((FILES / "www/luci-static/resources/view/status/include/25_xpon.js").is_file())


if __name__ == "__main__":
    unittest.main()
