"""Exercise the installed RPC script with isolated, synthetic procfs data."""
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

FILES = Path("package/luci-app-xpon/files")
BACKEND = FILES / "usr/libexec/rpcd/xpon"


def epon(valid=1, signal=1):
    lines = ["mode epon", "active 1", f"signal {signal}"]
    lines += [f"llid {i} valid {valid if i == 2 else 0} llid 0x1234 mac PRIVATE flows 0"
              for i in range(8)]
    return "\n".join(lines) + "\n"


class Status(unittest.TestCase):
    def query(self, ep="", gp="", host=""):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            script = BACKEND.read_text()
            for path, data in [("/proc/odi_epon/status", ep), ("/proc/odi_gpon/status", gp),
                               ("/sys/module/odi_switch/parameters/host_link", host)]:
                f = root / path[1:]
                f.parent.mkdir(parents=True)
                if data:
                    f.write_text(data)
                script = script.replace(path, str(f))
            out = subprocess.check_output(["sh", "-c", script, "xpon", "call", "status"], text=True)
        self.assertNotIn("PRIVATE", out)
        return json.loads(out)

    def test_missing(self):
        self.assertEqual(set(self.query().values()), {"unknown"})

    def test_gpon(self):
        for n in range(1, 8):
            data = self.query("mode none\n", f"state {n} (O{n})\nsn PRIVATE\n", "1\n")
            self.assertEqual((data["mode"], data["state"], data["host"]), ("GPON", f"O{n}", "up"))

    def test_epon(self):
        self.assertEqual(self.query(epon(), "state 5 (O5)\n", "0\n"),
                         dict(mode="EPON", state="valid LLID", signal="present", host="down"))
        self.assertEqual(self.query(epon(0))["state"], "no valid LLID")
        self.assertEqual(self.query(epon(signal=0))["state"], "no signal")
        self.assertEqual(self.query(epon().replace("active 1", "active 0"))["state"], "inactive")

    def test_malformed(self):
        self.assertEqual(self.query("mode epon\nsignal 1\nllid 0 valid 1\n")["state"], "unknown")
        self.assertEqual(self.query(gp="state 5 (O1)\n")["mode"], "unknown")

    def test_api(self):
        self.assertEqual(json.loads(subprocess.check_output([BACKEND, "list"])), {"status": {}})
        self.assertNotEqual(subprocess.run([BACKEND, "call", "set"]).returncode, 0)
        acl = json.loads((FILES / "usr/share/rpcd/acl.d/luci-app-xpon.json").read_text())["luci-app-xpon"]
        self.assertNotIn("write", acl)
        self.assertEqual(acl["read"], {"ubus": {"xpon": ["status"]}})
        menu = json.loads((FILES / "usr/share/luci/menu.d/luci-app-xpon.json").read_text())
        self.assertEqual(menu["admin/status/xpon"]["action"]["path"], "status/xpon")


if __name__ == "__main__":
    unittest.main()
