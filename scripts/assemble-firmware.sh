#!/usr/bin/env bash
# Assemble a reproducible, ISA-audited RTL9602C firmware image (default ROOT_PW=openwrt)
# for the ODI DFP-34X-2C2 reference 8 MiB dual-slot NOR layout.
#
# Profiles:
#   PROFILE=openwrt-luci   (default) OpenWrt + LuCI + GPON/EPON
#   PROFILE=headless-epon  Lean core + EPON + sfp-telem (UDP+JSONL telemetry + remote cmds + boot/hourly UDP time sync (zero HTTP/HTML/MQTT));
#                          strips LuCI, uhttpd, rpcd, ucode, procd, ubus/uci/jshn, GPON-only
#                          daemons/blobs, and idle respawn-off.sh inittab slots.
#
# Never flashes hardware and never truncates oversized images.
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
ODI=${ODI:-$ROOT/build/odi-reconciled}
BUILD=${BUILD:-$ROOT/build}
LUCI_SRC=${LUCI_SRC:-$BUILD/luci}
PROFILE=${PROFILE:-openwrt-luci}
ROOT_PW=${ROOT_PW:-openwrt}
OUT_DIR=${OUT_DIR:-$ROOT/out/firmware}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --profile) PROFILE=$2; shift 2 ;;
        --out-dir) OUT_DIR=$2; shift 2 ;;
        --version) VERSION=$2; shift 2 ;;
        *) echo "assemble-firmware: unknown option: $1" >&2; exit 2 ;;
    esac
done

case "$PROFILE" in
    openwrt-luci|headless-epon) ;;
    *) echo "assemble-firmware: invalid PROFILE '$PROFILE' (expected openwrt-luci|headless-epon)" >&2; exit 2 ;;
esac

case "$ROOT_PW" in
    openwrt|locked) ;;
    *) echo "assemble-firmware: invalid ROOT_PW '$ROOT_PW' (expected openwrt|locked)" >&2; exit 2 ;;
esac

case "$OUT_DIR" in
    /*) ;;
    *) OUT_DIR="$PWD/$OUT_DIR" ;;
esac

SHORT_SHA=$(git -C "$ROOT" rev-parse --short HEAD)
if [[ -z "${VERSION:-}" ]]; then
    if [[ "$PROFILE" == "headless-epon" ]]; then
        VERSION="openwrt-rtl9602c-headless-epon-${SHORT_SHA}"
    else
        VERSION="openwrt-rtl9602c-exp-${SHORT_SHA}"
    fi
fi
SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-$(git -C "$ROOT" log -1 --format=%ct)}
export SOURCE_DATE_EPOCH
umask 022

KERNEL_LIMIT=1359872
ROOTFS_LIMIT=2572288

KERNEL=${KERNEL:-$ODI/build/kernel-618/uImage}
KCONFIG=${KCONFIG:-$ODI/build/kernel-618/config}
SYSMAP=${SYSMAP:-$ODI/build/kernel-618/System.map}
BUSYBOX=${BUSYBOX:-$ODI/out/busybox}
DROPBEAR=${DROPBEAR:-$ODI/out/dropbearmulti}
IPBIN=${IPBIN:-$ODI/out/ip}
BIN_DIR=${BIN_DIR:-$ODI/out/bin}
RT_BIN=${RT_BIN:-$BUILD/rt-bin}
TELEM_BIN=${TELEM_BIN:-$BUILD/sfp-telem-mips}
PASSWD_BIN=${PASSWD_BIN:-$BUILD/passwd-mips}

die() { echo "assemble-firmware: $*" >&2; exit 1; }

req_common=("$KERNEL" "$KCONFIG" "$SYSMAP" "$BUSYBOX" "$DROPBEAR" "$IPBIN" "$PASSWD_BIN" "$BIN_DIR/diag" "$BIN_DIR/nv" "$BIN_DIR/oamd")
for req in "${req_common[@]}"; do
    [[ -f "$req" ]] || die "missing required input: $req"
done

if [[ "$PROFILE" == "openwrt-luci" ]]; then
    for req in "$BUILD/uci-mips" "$BUILD/ubusd-mips" "$BUILD/ubus-mips" \
               "$RT_BIN/jshn-mips" "$RT_BIN/rpcd-mips" "$RT_BIN/uhttpd-mips" \
               "$RT_BIN/ucode-mips" "$RT_BIN/procd-mips" "$BIN_DIR/omcid" \
               "$LUCI_SRC/modules/luci-base/htdocs/cgi-bin/luci"; do
        [[ -f "$req" ]] || die "missing required openwrt-luci input: $req"
    done
else
    [[ -f "$TELEM_BIN" ]] || die "missing required headless-epon input: $TELEM_BIN"
fi

STAGE="$BUILD/rootfs-$PROFILE"
PACK="$BUILD/pack-$PROFILE"
rm -rf "$STAGE" "$PACK" "$OUT_DIR"
mkdir -p "$STAGE"/{bin,sbin,lib,etc,dev,proc,sys,var,mnt,root,usr/bin,usr/sbin,usr/lib} "$PACK" "$OUT_DIR"

echo "== Staging BusyBox + ODI base skeleton (profile: $PROFILE) =="
install -m 755 "$BUSYBOX" "$STAGE/bin/busybox"
DIAG_IMG=$("$ODI/toolchain/image.sh" diag)
applets=$(docker run --rm -v "$STAGE/bin/busybox:/busybox:ro" "$DIAG_IMG" qemu-mips-static /busybox --list)
[[ -n "$applets" ]] || die "busybox --list returned empty"
for a in $applets; do
    [[ "$a" = busybox ]] && continue
    case "$a" in
        init|telnetd|mdev|ifconfig|route|reboot|halt|poweroff|klogd|syslogd|\
        insmod|rmmod|lsmod|modprobe|switch_root|sysctl|logread|watchdog|\
        start-stop-daemon|udhcpc|arp|nameif|vconfig|brctl|devmem|setconsole)
            ln -sf ../bin/busybox "$STAGE/sbin/$a" ;;
        *)
            ln -sf busybox "$STAGE/bin/$a" ;;
    esac
done
ln -sf ../../bin/busybox "$STAGE/usr/bin/env"
cp -a "$ODI/rootfs/skeleton/." "$STAGE/"
chmod 755 "$STAGE"/etc/init.d/* "$STAGE"/etc/scripts/*
rm -rf "$STAGE/tmp"
ln -s /var/tmp "$STAGE/tmp"
[[ -L "$STAGE/etc/config" ]] || die "expected /etc/config symlink to /var/config from ODI skeleton"

echo "== Building and installing ODI register replay tables =="
mkdir -p "$STAGE/lib/firmware/odi"
if [[ "$PROFILE" == "headless-epon" ]]; then
    tables=(sdkinit epon_init)
else
    tables=(sdkinit modload gpon_init epon_init)
fi
for t in "${tables[@]}"; do
    python3 "$ODI/tools/regtrace/replayblob.py" build \
        "$ODI/tools/regtrace/tables/$t.txt" "$STAGE/lib/firmware/odi/$t.bin"
    chmod 644 "$STAGE/lib/firmware/odi/$t.bin"
done

echo "== Installing core PON/hardware tools and SSH/network packages =="
if [[ "$PROFILE" == "headless-epon" ]]; then
    for b in diag nv oamd; do
        install -m 755 "$BIN_DIR/$b" "$STAGE/bin/$b"
    done
else
    for b in diag omcid omcli omciprobe omcicap nv igmpd oamd; do
        [[ -f "$BIN_DIR/$b" ]] && install -m 755 "$BIN_DIR/$b" "$STAGE/bin/$b"
    done
    ln -sf omcli "$STAGE/bin/omcicli"
fi
install -m 755 "$DROPBEAR" "$STAGE/sbin/dropbearmulti"
ln -sf dropbearmulti "$STAGE/sbin/dropbear"
ln -sf dropbearmulti "$STAGE/sbin/dropbearkey"
ln -sf ../sbin/dropbearmulti "$STAGE/bin/scp"
install -m 755 "$IPBIN" "$STAGE/sbin/ip"
install -m 755 "$PASSWD_BIN" "$STAGE/sbin/passwd"
ln -sf ../sbin/passwd "$STAGE/bin/passwd"
cp -a "$ROOT/rootfs/common/." "$STAGE/"
chmod 755 "$STAGE/etc/scripts/svc-dropbear.sh"

if [[ "$PROFILE" == "openwrt-luci" ]]; then
    mkdir -p "$STAGE"/{usr/libexec/rpcd,usr/share/rpcd/acl.d,usr/share/rpcd/ucode,usr/share/luci/menu.d,usr/share/ucode/luci,www}
    echo "== Installing OpenWrt native Lexra userspace runtime =="
    install -m 755 "$BUILD/uci-mips" "$STAGE/sbin/uci"
    install -m 755 "$BUILD/ubusd-mips" "$STAGE/sbin/ubusd"
    install -m 755 "$BUILD/ubus-mips" "$STAGE/bin/ubus"
    install -m 755 "$RT_BIN/jshn-mips" "$STAGE/usr/bin/jshn"
    install -m 755 "$RT_BIN/rpcd-mips" "$STAGE/sbin/rpcd"
    install -m 755 "$RT_BIN/procd-mips" "$STAGE/sbin/procd"
    install -m 755 "$RT_BIN/uhttpd-mips" "$STAGE/usr/sbin/uhttpd"
    install -m 755 "$RT_BIN/ucode-mips" "$STAGE/usr/bin/ucode"

    echo "== Installing minimal LuCI (base + status + system + bootstrap + luci-app-xpon) =="
    cp -a "$LUCI_SRC/modules/luci-base/ucode/." "$STAGE/usr/share/ucode/luci/"
    cp -a "$LUCI_SRC/modules/luci-mod-status/ucode/." "$STAGE/usr/share/ucode/luci/"
    cp -a "$LUCI_SRC/themes/luci-theme-bootstrap/ucode/." "$STAGE/usr/share/ucode/luci/"
    printf "export const revision = '%s', branch = 'OpenWrt SNAPSHOT';\n" "$VERSION" \
        > "$STAGE/usr/share/ucode/luci/version.uc"

    cp -a "$LUCI_SRC/modules/luci-base/root/usr/share/rpcd/ucode/." "$STAGE/usr/share/rpcd/ucode/"
    cp -a "$LUCI_SRC/modules/luci-base/root/usr/share/rpcd/acl.d/." "$STAGE/usr/share/rpcd/acl.d/"
    cp -a "$LUCI_SRC/modules/luci-base/root/usr/share/luci/menu.d/." "$STAGE/usr/share/luci/menu.d/"
    cp -a "$LUCI_SRC/modules/luci-base/root/www/." "$STAGE/www/"
    cp -a "$LUCI_SRC/modules/luci-base/htdocs/." "$STAGE/www/"
    cp -a "$LUCI_SRC/themes/luci-theme-bootstrap/htdocs/." "$STAGE/www/"
    cp -a "$LUCI_SRC/modules/luci-mod-status/htdocs/." "$STAGE/www/"
    cp -a "$LUCI_SRC/modules/luci-mod-status/root/usr/share/luci/menu.d/." "$STAGE/usr/share/luci/menu.d/"
    cp -a "$LUCI_SRC/modules/luci-mod-status/root/usr/share/rpcd/acl.d/." "$STAGE/usr/share/rpcd/acl.d/"
    cp -a "$LUCI_SRC/modules/luci-mod-system/htdocs/." "$STAGE/www/"
    cp -a "$LUCI_SRC/modules/luci-mod-system/root/usr/share/luci/menu.d/." "$STAGE/usr/share/luci/menu.d/"
    cp -a "$LUCI_SRC/modules/luci-mod-system/root/usr/share/rpcd/acl.d/." "$STAGE/usr/share/rpcd/acl.d/"

    cp "$BUILD/rpcd/unauthenticated.json" "$STAGE/usr/share/rpcd/acl.d/unauthenticated.json"
    cp -a "$ROOT/package/luci-app-xpon/files/." "$STAGE/"
    sed -i '1s|^#!/usr/bin/env ucode$|#!/usr/bin/ucode|' "$STAGE/www/cgi-bin/luci"
    chmod 755 "$STAGE/www/cgi-bin/luci" "$STAGE/usr/libexec/rpcd/xpon"
    python3 "$ROOT/scripts/patch-luci-stage.py" "$STAGE"

    if [[ -f "$LUCI_SRC/modules/luci-base/src/jsmin.c" ]]; then
        gcc -O2 -o "$BUILD/jsmin" "$LUCI_SRC/modules/luci-base/src/jsmin.c"
        while IFS= read -r js; do
            if "$BUILD/jsmin" < "$js" > "$js.min" && [[ -s "$js.min" ]]; then
                mv "$js.min" "$js"
            else
                rm -f "$js.min"
            fi
        done < <(find "$STAGE/www/luci-static" -type f -name '*.js' | LC_ALL=C sort)
    fi

    echo "== Applying OpenWrt service overlay and inittab integration =="
    cp -a "$ROOT/rootfs/openwrt/." "$STAGE/"
    chmod 755 "$STAGE"/etc/scripts/svc-*.sh "$STAGE/etc/scripts/seed-openwrt-config.sh" "$STAGE/usr/libexec/syslog-wrapper"
    cp "$LUCI_SRC/modules/luci-base/root/etc/config/luci" "$STAGE/etc/openwrt-defaults/luci"
    printf "\nconfig internal themes\n\toption Bootstrap '/luci-static/bootstrap'\n" >> "$STAGE/etc/openwrt-defaults/luci"
    [[ -L "$STAGE/etc/config" ]] || die "/etc/config symlink was unexpectedly replaced"

    sed -i -e '/svc-confd\.sh/d' -e '/svc-metricsd\.sh/d' "$STAGE/etc/inittab"
    rm -f "$STAGE/etc/scripts/svc-confd.sh" "$STAGE/etc/scripts/svc-metricsd.sh"
    cat >> "$STAGE/etc/inittab" <<'INITTAB_LUCI'

# Seed missing OpenWrt UCI defaults into /etc/config (/var/config) before starting daemons
::wait:/etc/scripts/seed-openwrt-config.sh

# OpenWrt management runtime (replaces ODI confd/metricsd while preserving ODI PON + recovery)
::respawn:/etc/scripts/svc-ubusd.sh
::respawn:/etc/scripts/svc-rpcd.sh
::respawn:/etc/scripts/svc-procd.sh
::respawn:/etc/scripts/svc-uhttpd.sh
::respawn:/etc/scripts/svc-xpon-telemetry.sh
INITTAB_LUCI
else
    echo "== Installing headless-epon sfp-telem daemon and stripping GPON/LuCI bloat =="
    install -m 755 "$TELEM_BIN" "$STAGE/usr/sbin/sfp-telem"
    cp -a "$ROOT/rootfs/headless-epon/." "$STAGE/"
    chmod 755 "$STAGE/etc/scripts/svc-sfp-telem.sh"

    sed -i \
        -e '/svc-confd\.sh/d' \
        -e '/svc-metricsd\.sh/d' \
        -e '/svc-omcid\.sh/d' \
        -e '/svc-igmpd\.sh/d' \
        -e '/svc-ntpd\.sh/d' \
        "$STAGE/etc/inittab"
    rm -f \
        "$STAGE/etc/scripts/svc-confd.sh" \
        "$STAGE/etc/scripts/svc-metricsd.sh" \
        "$STAGE/etc/scripts/svc-omcid.sh" \
        "$STAGE/etc/scripts/svc-igmpd.sh" \
        "$STAGE/etc/scripts/svc-ntpd.sh" \
        "$STAGE/etc/scripts/ntp-event.sh" \
        "$STAGE/etc/scripts/omci-respawn-reprovision.sh" \
        "$STAGE/etc/scripts/gpon-hold.sh" \
        "$STAGE/etc/scripts/mcast-drop.sh" \
        "$STAGE/etc/scripts/diag-bundle.sh" \
        "$STAGE/etc/scripts/diag-summary.sh"

    cat >> "$STAGE/etc/inittab" <<'INITTAB_EPON'

# Native C11 UDP+JSONL telemetry + remote cmds + boot/hourly time sync daemon
::respawn:/etc/scripts/svc-sfp-telem.sh
INITTAB_EPON

    if grep -q 'oamd) echo oamd ;;' "$STAGE/etc/init.d/services"; then
        sed -i 's#oamd) echo oamd ;;#oamd) echo oamd ;;\n\tsfp-telem) echo sfp-telem ;;#' "$STAGE/etc/init.d/services"
        sed -i 's#{syslogd|klogd|ntpd|metricsd|confd|dropbear|omcid|oamd}#{syslogd|klogd|dropbear|oamd|sfp-telem}#' "$STAGE/etc/init.d/services"
    fi
fi

cat > "$STAGE/usr/lib/os-release" <<OSREL_EOF
NAME="OpenWrt"
VERSION="SNAPSHOT"
ID="openwrt"
ID_LIKE="lede openwrt"
PRETTY_NAME="OpenWrt SNAPSHOT ($VERSION)"
VERSION_ID="snapshot"
BUILD_ID="$VERSION"
OPENWRT_BOARD="rtl9602c/rlx5281"
OPENWRT_ARCH="mips_rlx5281"
OPENWRT_RELEASE="OpenWrt SNAPSHOT ($VERSION)"
OPENWRT_DEVICE_MANUFACTURER="Realtek / ODI"
OPENWRT_DEVICE_PRODUCT="DFP-34X-2C2 (RTL9602C)"
OSREL_EOF
ln -sf ../usr/lib/os-release "$STAGE/etc/os-release"

echo "== Writing build metadata and root account (ROOT_PW=$ROOT_PW) =="
cp "$KCONFIG" "$STAGE/etc/kernel-config"
printf '%s -- %s\n' "$VERSION" "$(date -u -d "@$SOURCE_DATE_EPOCH" '+%a %d %b %Y %H:%M:%S UTC')" \
    > "$STAGE/etc/version"
{
    echo "image=$VERSION"
    echo "profile=$PROFILE"
    echo "built=$(date -u -d "@$SOURCE_DATE_EPOCH" '+%Y-%m-%dT%H:%MZ')"
    echo "version $VERSION"
    echo "qualification=experimental-unqualified"
} > "$STAGE/etc/odi-build"

if [[ "$ROOT_PW" == "locked" ]]; then
    "$ODI/image/gen-root-account.sh" "$STAGE" "$OUT_DIR" "$VERSION" locked
else
    rm -f "$STAGE/etc/odi-keys-only" "$OUT_DIR"/root-password*.txt
    printf 'root:x:0:0:root:/root:/bin/sh\n' > "$STAGE/etc/passwd"
    chmod 644 "$STAGE/etc/passwd"
fi
ln -sf /etc/config/shadow "$STAGE/etc/shadow"

echo "== Running RLX5281 ISA audit + allowlist over EVERY ELF in staged rootfs =="
elves=()
while IFS= read -r f; do
    magic=$(od -An -N4 -tx1 < "$f" | tr -d ' \n')
    if [[ "$magic" == "7f454c46" ]]; then
        elves+=("$f")
    fi
done < <(find "$STAGE" -type f | LC_ALL=C sort)
[[ ${#elves[@]} -gt 0 ]] || die "no ELF binaries found in rootfs"
echo "Auditing ${#elves[@]} ELF binaries..."
"$ODI/packages/isa-audit.sh" "${elves[@]}"
"$ODI/packages/isa-allowlist.sh" "${elves[@]}"

echo "== Building deterministic SquashFS 4.0 (xz, 256 KiB blocks) =="
"$ODI/image/normalize-modes.sh" "$STAGE"
env -u SOURCE_DATE_EPOCH mksquashfs "$STAGE" "$PACK/rootfs" \
    -comp xz -b 262144 \
    -mkfs-time "$SOURCE_DATE_EPOCH" -all-time "$SOURCE_DATE_EPOCH" \
    -pf "$ODI/rootfs/devices.pseudo" \
    -always-use-fragments -no-xattrs -noappend -no-sparse -all-root \
    -processors 1 >/dev/null

cp "$KERNEL" "$PACK/uImage"
install -m 755 "$ODI/image/fwu.sh" "$PACK/fwu.sh"
printf '%s\n' "$VERSION" > "$PACK/fwu_ver"

ksize=$(stat -c %s "$PACK/uImage")
rsize=$(stat -c %s "$PACK/rootfs")
printf '  uImage: %10d / %10d bytes (%d spare)\n' "$ksize" "$KERNEL_LIMIT" "$((KERNEL_LIMIT - ksize))"
printf '  rootfs: %10d / %10d bytes (%d spare)\n' "$rsize" "$ROOTFS_LIMIT" "$((ROOTFS_LIMIT - rsize))"

if (( ksize <= 0 || ksize > KERNEL_LIMIT )); then
    die "REFUSING: uImage ($ksize bytes) exceeds slot limit ($KERNEL_LIMIT bytes)"
fi
if (( rsize <= 0 || rsize > ROOTFS_LIMIT )); then
    die "REFUSING: rootfs ($rsize bytes) exceeds slot limit ($ROOTFS_LIMIT bytes)"
fi

(
    cd "$PACK"
    : > md5.txt
    for f in fwu.sh fwu_ver rootfs uImage; do
        md5sum "$f" >> md5.txt
    done
)

TAR="$OUT_DIR/$VERSION.tar"
(
    cd "$PACK"
    tar -cf "$TAR" \
        --sort=name --mtime="@$SOURCE_DATE_EPOCH" --owner=0 --group=0 --numeric-owner \
        --mode=go-w fwu.sh fwu_ver md5.txt rootfs uImage
)
tar_sha=$(sha256sum "$TAR" | cut -d' ' -f1)
printf '%s  %s\n' "$tar_sha" "$(basename "$TAR")" > "$OUT_DIR/SHA256SUMS"

python3 - "$ROOT" "$STAGE" "$OUT_DIR" "$VERSION" "$PROFILE" "$TAR" "$tar_sha" "$ksize" "$rsize" "${#elves[@]}" "$ROOT_PW" <<'PY_REPORT'
import json, subprocess, sys
from pathlib import Path

root, stage, out_dir, version, profile, tar_path, tar_sha, ksize, rsize, elf_count, root_pw = sys.argv[1:]
ksize, rsize, elf_count = int(ksize), int(rsize), int(elf_count)
stage_p = Path(stage)

def dir_bytes(rel):
    p = stage_p / rel
    if not p.exists():
        return 0
    return sum(f.stat().st_size for f in p.rglob("*") if f.is_file() and not f.is_symlink())

elf_rows = []
for f in sorted(stage_p.rglob("*")):
    if f.is_file() and not f.is_symlink():
        if f.read_bytes()[:4] == b"\x7fELF":
            elf_rows.append({"path": "/" + str(f.relative_to(stage_p)), "raw_bytes": f.stat().st_size})

manifest = {
    "version": version,
    "profile": profile,
    "commit": subprocess.check_output(["git", "-C", root, "rev-parse", "HEAD"], text=True).strip(),
    "artifact": Path(tar_path).name,
    "sha256": tar_sha,
    "kernel_bytes": ksize,
    "kernel_limit_bytes": 1359872,
    "kernel_spare_bytes": 1359872 - ksize,
    "rootfs_bytes": rsize,
    "rootfs_limit_bytes": 2572288,
    "rootfs_spare_bytes": 2572288 - rsize,
    "elf_count_audited": elf_count,
    "isa_audit": "pass (isa-audit + isa-allowlist)",
    "root_account": "locked" if root_pw == "locked" else "openwrt-blank-default",
    "qualification": "experimental-unqualified",
    "raw_directory_bytes": {
        "bin": dir_bytes("bin"),
        "sbin": dir_bytes("sbin"),
        "usr/bin": dir_bytes("usr/bin"),
        "usr/sbin": dir_bytes("usr/sbin"),
        "usr/share": dir_bytes("usr/share"),
        "www": dir_bytes("www"),
        "lib": dir_bytes("lib"),
        "etc": dir_bytes("etc"),
    },
    "elves": elf_rows,
}
Path(out_dir, "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")

lines = [
    f"### RTL9602C OpenWrt firmware — `{profile}` (`{version}`)",
    "",
    "| Partition | Used (bytes) | Limit (bytes) | Spare (bytes) |",
    "| --- | ---: | ---: | ---: |",
    f"| `uImage` (kernel) | {ksize:,} | 1,359,872 | {1359872 - ksize:,} |",
    f"| `rootfs` (SquashFS xz, 256 KiB) | {rsize:,} | 2,572,288 | {2572288 - rsize:,} |",
    "",
    f"* Archive SHA-256: `{tar_sha}`",
    f"* Audited ELFs (`isa-audit` + `isa-allowlist`): `{elf_count}` (all passed)",
    f"* Root account: `{'locked (keys-only)' if root_pw == 'locked' else 'openwrt (blank password until passwd set + SSH keys)'}`",
    "",
    "| Directory | Uncompressed bytes |",
    "| --- | ---: |",
]
for k, v in manifest["raw_directory_bytes"].items():
    lines.append(f"| `/{k}` | {v:,} |")
Path(out_dir, "report.md").write_text("\n".join(lines) + "\n")
print("\n".join(lines))
PY_REPORT

echo "== Assembly complete: $TAR =="
