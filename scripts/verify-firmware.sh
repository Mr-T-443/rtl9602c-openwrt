#!/usr/bin/env bash
# Automated firmware verification gate for RTL9602C OpenWrt tarballs.
# Refuses oversized partitions, bad headers/checksums, missing binaries/recovery scripts,
# unexpected bloat in headless-epon builds, unlocked/credential-bearing builds, or leaked secrets.
set -euo pipefail

KERNEL_LIMIT=1359872
ROOTFS_LIMIT=2572288

tarball=""
sysmap=""
require_locked=0
require_openwrt_auth=0
require_openwrt=0
require_headless_epon=0

while [[ $# -gt 0 ]]; do
    case "$1" in
        --system-map) sysmap=$2; shift 2 ;;
        --require-locked) require_locked=1; shift ;;
        --require-openwrt-auth) require_openwrt_auth=1; shift ;;
        --require-openwrt) require_openwrt=1; shift ;;
        --require-headless-epon) require_headless_epon=1; shift ;;
        -*) echo "unknown option: $1" >&2; exit 2 ;;
        *) tarball=$1; shift ;;
    esac
done

[[ -n "$tarball" && -f "$tarball" ]] || { echo "verify-firmware: missing tarball" >&2; exit 1; }
tar_dir=$(dirname "$tarball")

if compgen -G "$tar_dir/root-password*" >/dev/null; then
    echo "FAIL: credential file found alongside archive in $tar_dir" >&2
    exit 1
fi

work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT

members=$(tar -tf "$tarball" | LC_ALL=C sort)
expected=$(printf '%s\n' fwu.sh fwu_ver md5.txt rootfs uImage)
if [[ "$members" != "$expected" ]]; then
    echo "FAIL: archive members mismatch" >&2
    echo "Expected: $expected" >&2
    echo "Actual:   $members" >&2
    exit 1
fi

tar -xf "$tarball" -C "$work"

echo "== Checking md5.txt =="
(cd "$work" && md5sum -c md5.txt)

echo "== Checking uImage header, CRCs and partition limit =="
python3 - "$work/uImage" "$KERNEL_LIMIT" "$sysmap" <<'PY_UIMG'
import struct, sys, zlib

path, limit = sys.argv[1], int(sys.argv[2])
sysmap = sys.argv[3] if len(sys.argv) > 3 else ""
blob = open(path, "rb").read()
assert 64 < len(blob) <= limit, f"uImage size {len(blob)} exceeds limit {limit}"

hdr = bytearray(blob[:64])
magic, hcrc, ts, dsize, load, ep, dcrc, os_t, arch, img_t, comp = struct.unpack(">IIIIIIIBBBB", hdr[:32])
assert magic == 0x27051956, f"bad uImage magic 0x{magic:08x}"
assert arch == 5, f"expected MIPS arch (5), got {arch}"
assert comp == 3, f"expected LZMA comp (3), got {comp}"
assert load == 0x80000000, f"expected load 0x80000000, got 0x{load:08x}"
assert dsize == len(blob) - 64, f"uImage data size mismatch: header={dsize}, actual={len(blob)-64}"

hdr[4:8] = b"\x00\x00\x00\x00"
calc_hcrc = zlib.crc32(hdr) & 0xFFFFFFFF
assert calc_hcrc == hcrc, f"uImage header CRC mismatch: 0x{calc_hcrc:08x} != 0x{hcrc:08x}"

calc_dcrc = zlib.crc32(blob[64:]) & 0xFFFFFFFF
assert calc_dcrc == dcrc, f"uImage data CRC mismatch: 0x{calc_dcrc:08x} != 0x{dcrc:08x}"

if sysmap:
    expected_ep = None
    for line in open(sysmap):
        parts = line.split()
        if len(parts) == 3 and parts[1] == "T" and parts[2] == "kernel_entry":
            expected_ep = int(parts[0], 16)
            break
    assert expected_ep is not None, "kernel_entry not found in System.map"
    assert ep == expected_ep, f"uImage entry 0x{ep:08x} != System.map kernel_entry 0x{expected_ep:08x}"

print(f"uImage OK: {len(blob)} / {limit} bytes, load=0x{load:08x}, ep=0x{ep:08x}")
PY_UIMG

echo "== Checking rootfs SquashFS superblock and partition limit =="
python3 - "$work/rootfs" "$ROOTFS_LIMIT" <<'PY_SQ'
import struct, sys

path, limit = sys.argv[1], int(sys.argv[2])
blob = open(path, "rb").read()
assert 96 <= len(blob) <= limit, f"rootfs size {len(blob)} exceeds limit {limit}"

magic, inodes, mkfs_t, blk_sz, frags, comp_id, blk_log, flags, no_ids, maj, min_v = \
    struct.unpack("<IIIIIHHHHHH", blob[:32])
assert magic == 0x73717368, f"bad squashfs magic 0x{magic:08x}"
assert (maj, min_v) == (4, 0), f"expected squashfs 4.0, got {maj}.{min_v}"
assert comp_id == 4, f"expected xz compression (4), got {comp_id}"
assert blk_sz == 262144, f"expected 262144 block size, got {blk_sz}"
print(f"rootfs OK: {len(blob)} / {limit} bytes, squashfs {maj}.{min_v}, xz, block={blk_sz}")
PY_SQ

if command -v unsquashfs >/dev/null 2>&1 && [[ "$require_openwrt" -eq 1 || "$require_headless_epon" -eq 1 ]]; then
    echo "== Inspecting unpacked rootfs contents =="
    unsquashfs -ll "$work/rootfs" > "$work/sq.list"
    for devnode in dev/console dev/null dev/kmsg; do
        grep -q "squashfs-root/$devnode$" "$work/sq.list" || {
            echo "FAIL: missing SquashFS device node: /$devnode" >&2
            exit 1
        }
    done

    fs="$work/fs"
    extract_dirs=(bin sbin usr etc lib)
    [[ "$require_openwrt" -eq 1 ]] && extract_dirs+=(www)
    unsquashfs -q -d "$fs" "$work/rootfs" "${extract_dirs[@]}"

    [[ -L "$fs/etc/config" ]] || { echo "FAIL: /etc/config symlink to /var/config missing" >&2; exit 1; }

    common_req=(
        bin/busybox usr/bin/env sbin/init sbin/dropbearmulti sbin/ip sbin/passwd bin/passwd
        bin/nv bin/diag bin/oamd usr/lib/os-release
        etc/init.d/rcS etc/init.d/rcS.pon etc/inittab
        etc/scripts/slot-state.sh etc/scripts/trial-guard.sh etc/scripts/safe-mode.sh
        etc/scripts/pon-mode.sh etc/scripts/host-serdes.sh etc/scripts/sfp-host-ddm.sh
        etc/scripts/flash etc/scripts/network.sh
        lib/firmware/odi/sdkinit.bin lib/firmware/odi/epon_init.bin
    )
    for rel in "${common_req[@]}"; do
        [[ -e "$fs/$rel" ]] || { echo "FAIL: missing required rootfs path: /$rel" >&2; exit 1; }
    done

    if [[ "$require_openwrt" -eq 1 ]]; then
        luci_req=(
            bin/omcid sbin/uci sbin/ubusd bin/ubus usr/bin/jshn
            sbin/rpcd sbin/procd usr/sbin/uhttpd usr/bin/ucode
            usr/libexec/syslog-wrapper usr/libexec/rpcd/xpon www/cgi-bin/luci
            usr/share/ucode/luci/template/admin_status/index.ut
            www/luci-static/resources/view/status/xpon.js
            www/luci-static/resources/view/status/include/25_xpon.js
            etc/openwrt-defaults/luci etc/openwrt-defaults/rpcd
            etc/openwrt-defaults/system etc/openwrt-defaults/uhttpd etc/openwrt-defaults/xpon
            etc/scripts/seed-openwrt-config.sh etc/scripts/svc-ubusd.sh
            etc/scripts/svc-rpcd.sh etc/scripts/svc-procd.sh etc/scripts/svc-uhttpd.sh
            lib/firmware/odi/modload.bin lib/firmware/odi/gpon_init.bin
        )
        for rel in "${luci_req[@]}"; do
            [[ -e "$fs/$rel" ]] || { echo "FAIL: missing required openwrt-luci path: /$rel" >&2; exit 1; }
        done
        head -n 1 "$fs/www/cgi-bin/luci" | grep -Fxq '#!/usr/bin/ucode' || {
            echo "FAIL: /www/cgi-bin/luci must use #!/usr/bin/ucode" >&2
            exit 1
        }
    fi

    if [[ "$require_headless_epon" -eq 1 ]]; then
        epon_req=(usr/sbin/sfp-telem etc/scripts/svc-sfp-telem.sh etc/sfp-telem.ini.example)
        for rel in "${epon_req[@]}"; do
            [[ -e "$fs/$rel" ]] || { echo "FAIL: missing required headless-epon path: /$rel" >&2; exit 1; }
        done
        forbidden=(
            usr/sbin/uhttpd sbin/rpcd usr/bin/ucode sbin/procd sbin/ubusd bin/ubus
            sbin/uci usr/bin/jshn bin/omcid bin/igmpd www/cgi-bin/luci
            lib/firmware/odi/gpon_init.bin lib/firmware/odi/modload.bin
        )
        for rel in "${forbidden[@]}"; do
            if [[ -e "$fs/$rel" ]]; then
                echo "FAIL: stripped bloat still present in headless-epon rootfs: /$rel" >&2
                exit 1
            fi
        done
        if grep -qaE 'Content-Encoding: gzip|<!doctype html>|MQTT' "$fs/usr/sbin/sfp-telem"; then
            echo "FAIL: embedded HTML/HTTP found inside headless-epon /usr/sbin/sfp-telem" >&2
            exit 1
        fi
        grep -q 'svc-sfp-telem.sh' "$fs/etc/inittab" || {
            echo "FAIL: /etc/inittab missing svc-sfp-telem.sh" >&2
            exit 1
        }
        if grep -qE 'svc-(omcid|igmpd|ntpd|confd|metricsd|uhttpd|rpcd|ubusd|procd)\.sh' "$fs/etc/inittab"; then
            echo "FAIL: idle/stripped service respawn still present in headless-epon /etc/inittab" >&2
            exit 1
        fi
    fi

    scan_dirs=("$fs/etc/scripts" "$fs/etc/init.d")
    [[ -d "$fs/www/cgi-bin" ]] && scan_dirs+=("$fs/www/cgi-bin")
    [[ -d "$fs/usr/libexec" ]] && scan_dirs+=("$fs/usr/libexec")
    while IFS= read -r sc; do
        first=$(head -n 1 "$sc" 2>/dev/null || true)
        if [[ "$first" == '#!'/* ]]; then
            interp=${first#\#!}
            interp=${interp%% *}
            [[ -e "$fs$interp" ]] || {
                echo "FAIL: missing script interpreter $interp referenced by ${sc#"$fs"}" >&2
                exit 1
            }
        fi
    done < <(find "${scan_dirs[@]}" -type f | LC_ALL=C sort)

    [[ "$(readlink "$fs/bin/passwd" 2>/dev/null || true)" == "../sbin/passwd" ]] || {
        echo "FAIL: /bin/passwd must symlink to ../sbin/passwd" >&2
        exit 1
    }
    [[ "$(readlink "$fs/etc/shadow" 2>/dev/null || true)" == "/etc/config/shadow" ]] || {
        echo "FAIL: /etc/shadow must symlink to /etc/config/shadow" >&2
        exit 1
    }

    if [[ "$require_locked" -eq 1 ]]; then
        [[ -f "$fs/etc/odi-keys-only" ]] || { echo "FAIL: /etc/odi-keys-only missing on locked build" >&2; exit 1; }
        grep -q '^root:!:' "$fs/etc/passwd" || { echo "FAIL: root account is not locked in /etc/passwd" >&2; exit 1; }
    fi
    if [[ "$require_openwrt_auth" -eq 1 ]]; then
        [[ ! -e "$fs/etc/odi-keys-only" ]] || { echo "FAIL: /etc/odi-keys-only must not exist on OpenWrt default-auth build" >&2; exit 1; }
        grep -Fxq 'root:x:0:0:root:/root:/bin/sh' "$fs/etc/passwd" || {
            echo "FAIL: /etc/passwd must use shadow auth (root:x:0:0:root:/root:/bin/sh)" >&2
            exit 1
        }
        grep -q 'dropbear -B ' "$fs/etc/scripts/svc-dropbear.sh" || {
            echo "FAIL: svc-dropbear.sh missing -B for OpenWrt blank-password-until-set behavior" >&2
            exit 1
        }
    fi

    sec_dirs=("$fs/etc")
    [[ -d "$fs/www" ]] && sec_dirs+=("$fs/www")
    if grep -rnI -E 'BEGIN (RSA|OPENSSH|EC|DSA) PRIVATE KEY|ghp_[A-Za-z0-9]{20,}|gho_[A-Za-z0-9]{20,}' "${sec_dirs[@]}" 2>/dev/null; then
        echo "FAIL: private key or token leaked inside rootfs" >&2
        exit 1
    fi
    echo "Rootfs content, device nodes, recovery scripts, locked account and secret gates passed."
fi

echo "All firmware verification gates passed."
