#!/usr/bin/env bash
# Reconcile pinned experimental EPON PR #578 (d37abe1, base 20f26a5) onto
# stable odi-oss v1.21.0 (020efe1) into a clean target directory.
#
# Usage: scripts/reconcile-epon.sh <v121_dir> <base_dir> <epon_dir> <out_dir>
set -euo pipefail

if [[ $# -ne 4 ]]; then
    echo "usage: $0 <v121_dir> <pr578_base_dir> <pr578_head_dir> <out_dir>" >&2
    exit 1
fi

v121=$1
base=$2
epon=$3
out=$4

test "$(git -C "$v121" rev-parse HEAD)" = 020efe1f51833db0cb29ec4aae44a9b1d62c1036
test "$(git -C "$base" rev-parse HEAD)" = 20f26a5cc55e26c222c5eb403c2a3b3fac02fa53
test "$(git -C "$epon" rev-parse HEAD)" = d37abe14e9552c0c5cc342cc0b50edb5156bda0c

rm -rf "$out"
cp -a "$v121" "$out"

python3 - "$v121" "$base" "$epon" "$out" <<'PY'
import shutil
import subprocess
import sys
from pathlib import Path

v121, base, epon, out = [Path(p) for p in sys.argv[1:5]]

scopes = [
    "kernel/extra/drivers/net/ethernet/odi",
    "src/epon",
    "src/build.sh",
    "tools/regtrace",
    "rootfs/skeleton/etc/init.d",
    "rootfs/skeleton/etc/inittab",
    "rootfs/skeleton/etc/scripts",
    "image/build.sh",
    "test",
    "Makefile",
    "docs/EPON.md",
]

manual_resolutions = {
    "rootfs/skeleton/etc/scripts/diag-bundle.sh",
    "rootfs/skeleton/etc/scripts/flash",
    "rootfs/skeleton/etc/scripts/rcs-lib.sh",
    "Makefile",
}

merged_count = 0
added_count = 0

for scope in scopes:
    ep = epon / scope
    if ep.is_file():
        files = [Path(scope)]
    elif ep.is_dir():
        files = [p.relative_to(epon) for p in ep.rglob("*") if p.is_file()]
    else:
        raise RuntimeError(f"Missing expected EPON scope: {ep}")

    for rel in sorted(files):
        rel_str = str(rel)
        b_file = base / rel
        e_file = epon / rel
        v_file = v121 / rel
        o_file = out / rel

        if not b_file.exists():
            o_file.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(e_file, o_file)
            added_count += 1
            continue

        if b_file.read_bytes() == e_file.read_bytes():
            continue

        if rel_str in manual_resolutions:
            continue

        if not v_file.exists():
            raise RuntimeError(f"File modified by PR 578 was deleted in v1.21.0: {rel_str}")

        if b_file.read_bytes() == v_file.read_bytes():
            shutil.copy2(e_file, o_file)
            merged_count += 1
            continue

        r = subprocess.run(["git", "merge-file", "-q", str(o_file), str(b_file), str(e_file)])
        if r.returncode != 0:
            raise RuntimeError(f"Unexpected 3-way merge conflict in {rel_str} (rc={r.returncode})")
        merged_count += 1

# Apply the 3 audited shell script resolutions preserving both v1.21.0 and EPON PR 578 behavior.

# 1. diag-bundle.sh: preserve v1.21.0 MAC_KEYS/MAC_DERIVED scrubbing and add EPON_MAC_ADDR to IDENT_KEYS.
db = out / "rootfs/skeleton/etc/scripts/diag-bundle.sh"
r = subprocess.run(["git", "merge-file", "-q", str(db),
                    str(base / "rootfs/skeleton/etc/scripts/diag-bundle.sh"),
                    str(epon / "rootfs/skeleton/etc/scripts/diag-bundle.sh")])
db_txt = db.read_text()
if "<<<<<<<" in db_txt:
    start = db_txt.index("<<<<<<<")
    end = db_txt.index(">>>>>>>", start)
    end = db_txt.index("\n", end) + 1
    replacement = (
        'IDENT_KEYS="GPON_SN ELAN_MAC_ADDR EPON_MAC_ADDR LOID LOID_OLD"\n'
        '# More keys that hold a MAC of the stick, which the config store writes\n'
        '# without a fixed spelling: MacAddr (the WAN entry, the base MAC plus one,\n'
        '# twelve hex digits run together), macAddr (each EPON_LLID_TBL entry, the\n'
        '# base MAC and the next ones, in groups of four digits) and the WLAN MAC.\n'
        '# A value in one of them is masked when it is MAC-shaped (twelve hex digits\n'
        '# with or without : - . separators) and is neither all zeros nor all ones;\n'
        '# any other value is left alone. MAC_DERIVED MACs after the ELAN one are\n'
        '# masked too: the stock store derives the LLID and WAN MACs from it by\n'
        '# counting up, and writes eight LLID entries.\n'
        'MAC_KEYS="WLAN_MAC_ADDR MacAddr macAddr"\n'
        'MAC_DERIVED=7\n'
    )
    db_txt = db_txt[:start] + replacement + db_txt[end:]
    assert "<<<<<<<" not in db_txt
    db.write_text(db_txt)

# 2. flash: union of v1.21.0 ODI_KEYS and EPON PR 578 EPON_* keys.
fl = out / "rootfs/skeleton/etc/scripts/flash"
subprocess.run(["git", "merge-file", "-q", str(fl),
                str(base / "rootfs/skeleton/etc/scripts/flash"),
                str(epon / "rootfs/skeleton/etc/scripts/flash")])
fl_txt = fl.read_text()
if "<<<<<<<" in fl_txt:
    start = fl_txt.index("<<<<<<<")
    end = fl_txt.index(">>>>>>>", start)
    end = fl_txt.index("\n", end) + 1
    v_keys = (
        'ODI_KEYS="SYSLOG_SERVER NTP_SERVER ONU_HW_VERSION ONU_VENDOR_ID OMCI_UNKNOWN_ME_OK '
        'OMCI_FIXED_ME OMCI_PRIVATE_ME OMCI_VEIP OMCI_POTS_PORTS OMCI_POTS_SLOT_ID '
        'OMCI_VOIP_LINE_REPORT OLT_SW_DOWNLOAD OMCI_ACCEPT_REBOOT OMCI_UNI_LOCK '
        'VLAN_EAPOL_UNTAGGED OMCI_MCAST_VID OMCI_TCONT_ALLOC_UNSET OMCI_GEM_US_RATE '
        'ODI_LASER_UNVERIFIED HOST_AUTONEG HOST_SERDES IGMP_SNOOPING IGMP_PON_DROP '
        'GPON_DYING_GASP GPON_KEEP_DISABLE GPON_MCAST_DROP MLD_SNOOPING SFP_HOST_DDM '
        'HOST_PAUSE SVLAN_TPID_8100 LAN_ROUTES MGMT_VLAN MGMT_VLAN_ADDR ODI_DEVICE_NAME '
        'DNS_SERVERS EPON_MAC_ADDR EPON_ACCEPT_REBOOT EPON_DYING_GASP EPON_DATA_HOLD '
        'EPON_OAM_OUI EPON_OAM_VENDOR_INFO EPON_OAM_CONFIG EPON_TK_FW_VER EPON_TK_NAME"\n'
    )
    fl_txt = fl_txt[:start] + v_keys + fl_txt[end:]
    assert "<<<<<<<" not in fl_txt
    fl.write_text(fl_txt)

# 3. rcs-lib.sh: keep v1.21.0 crumb_warn with EPON's $SWITCH_INIT_ERR variable.
rc = out / "rootfs/skeleton/etc/scripts/rcs-lib.sh"
subprocess.run(["git", "merge-file", "-q", str(rc),
                str(base / "rootfs/skeleton/etc/scripts/rcs-lib.sh"),
                str(epon / "rootfs/skeleton/etc/scripts/rcs-lib.sh")])
rc_txt = rc.read_text()
if "<<<<<<<" in rc_txt:
    start = rc_txt.index("<<<<<<<")
    end = rc_txt.index(">>>>>>>", start)
    end = rc_txt.index("\n", end) + 1
    rc_txt = rc_txt[:start] + '\t\tcrumb_warn "odi_switch init: /proc/odi_omci write failed, see $SWITCH_INIT_ERR"\n' + rc_txt[end:]
    assert "<<<<<<<" not in rc_txt
    rc.write_text(rc_txt)

print(f"Reconciled EPON PR #578 onto odi-oss v1.21.0: {added_count} files added, {merged_count + 3} files merged cleanly.")
PY

# Verify zero conflict markers and valid shell syntax on reconciled scripts.
! grep -rn '^<<<<<<< \|^=======$\|^>>>>>>> ' "$out/kernel/extra" "$out/rootfs/skeleton" "$out/src" "$out/image"
sh -n "$out/rootfs/skeleton/etc/scripts/diag-bundle.sh"
sh -n "$out/rootfs/skeleton/etc/scripts/flash"
sh -n "$out/rootfs/skeleton/etc/scripts/rcs-lib.sh"
sh -n "$out/rootfs/skeleton/etc/scripts/pon-mode.sh"
sh -n "$out/rootfs/skeleton/etc/scripts/svc-oamd.sh"
grep -q 'EPON_MAC_ADDR' "$out/rootfs/skeleton/etc/scripts/diag-bundle.sh"
grep -q 'SVLAN_TPID_8100' "$out/rootfs/skeleton/etc/scripts/flash"
grep -q 'EPON_MAC_ADDR' "$out/rootfs/skeleton/etc/scripts/flash"
grep -q 'odi_epon.o' "$out/kernel/extra/drivers/net/ethernet/odi/Makefile"
grep -q 'odi_switch_mgmt.o' "$out/kernel/extra/drivers/net/ethernet/odi/Makefile"
echo "EPON reconciliation checks passed."
