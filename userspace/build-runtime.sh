#!/usr/bin/env bash
# Cross-compile the minimal OpenWrt userspace runtime (jshn, ucode+LuCI modules,
# rpcd+ucode/file/rpc-sys, uhttpd+ubus, procd) with the pinned Lexra RLX5281
# uClibc-ng toolchain and audit every ELF.
set -euo pipefail
export PATH=/opt/oss/bin:$PATH
cc=mips-linux-uclibc-gcc
ar=mips-linux-uclibc-ar
strip=mips-linux-uclibc-strip
sysroot=$("$cc" -print-sysroot)

cflags=(-Os -march=mips2 -mno-branch-likely -mdivide-breaks
        -fno-isolate-erroneous-paths-dereference -fno-isolate-erroneous-paths-attribute
        -mabi=32 -msoft-float -EB
        -ffunction-sections -fdata-sections -std=gnu99 -Wall -Wextra -Wno-unused-parameter)

# Detect optional sysroot capabilities once (no silent assumptions).
extra_defs=()
crypt_lib=()
if [[ -f "$sysroot/usr/include/shadow.h" ]]; then
    extra_defs+=(-DHAVE_SHADOW)
fi
if find "$sysroot" -name 'libcrypt.a' | grep -q .; then
    crypt_lib=(-lcrypt)
fi

rm -rf rt-obj rt-bin rt-inc
mkdir -p rt-obj rt-bin rt-inc/json-c
cp json-c/*.h json-build/*.h rt-inc/json-c/

# Build full static support archives: libubox, libuci, libubus, libudebug.
ubox_inc=(-Irt-inc -I. -Ijson-c -Ijson-build)
ubox_srcs=(avl avl-cmp base64 blob blobmsg blobmsg_json json_script kvlist md5
           runqueue safe_list udebug udebug-remote ulog uloop usock ustream
           ustream-fd utils vlist)
for s in "${ubox_srcs[@]}"; do
    "$cc" "${cflags[@]}" "${ubox_inc[@]}" -c "libubox/$s.c" -o "rt-obj/ubox_$s.o"
done
"$ar" rcs rt-obj/libubox-full.a rt-obj/ubox_*.o

printf '/* Release defaults */\n' > uci/uci_config.h
for s in libuci file util delta parse blob; do
    "$cc" "${cflags[@]}" -I. -Iuci '-DUCI_PREFIX="/usr"' -c "uci/$s.c" -o "rt-obj/uci_$s.o"
done
"$ar" rcs rt-obj/libuci.a rt-obj/uci_*.o

ubus_defs=('-DUBUS_UNIX_SOCKET="/var/run/ubus/ubus.sock"' -DUBUS_MAX_MSGLEN=1048576)
for s in libubus libubus-io libubus-obj libubus-sub libubus-req libubus-acl; do
    "$cc" "${cflags[@]}" "${ubox_inc[@]}" -Iubus "${ubus_defs[@]}" -c "ubus/$s.c" -o "rt-obj/ubus_$s.o"
done
"$ar" rcs rt-obj/libubus.a rt-obj/ubus_*.o

for s in lib lib-pcap; do
    "$cc" "${cflags[@]}" "${ubox_inc[@]}" -Iubus -Iudebug -c "udebug/$s.c" -o "rt-obj/udebug_$s.o"
done
"$ar" rcs rt-obj/libudebug.a rt-obj/udebug_*.o

audit_fail=0
audit_bin() {
    local bin=$1
    if mips-linux-uclibc-readelf -l "$bin" | grep -q INTERP; then
        echo "REFUSING: $bin is not statically linked" >&2
        exit 1
    fi
    if ! isa-audit "$bin"; then
        echo "DIAGNOSTIC: offending symbols in unstripped $bin:" >&2
        mips-linux-uclibc-objdump -d -M mips32 "$bin" | awk '
            /^[0-9a-f]+ <.*>:/ { fn=$0 }
            /\t(teq|tne|tge|tlt|teqi|tnei|tgei|tlti|mul|clz|clo|beql|bnel|bltzl|bgezl|blezl|bgtzl)\t/ {
                print "  " fn
                print "    " $0
            }
        ' | head -n 40 >&2
        audit_fail=1
        return 0
    fi
    "$strip" "$bin"
    if ! isa-allowlist "$bin"; then
        audit_fail=1
        return 0
    fi
    local raw xz
    raw=$(stat -c %s "$bin")
    xz=$(xz -9 -c "$bin" | wc -c)
    printf '%-22s raw=%7d bytes  xz-9=%7d bytes\n' "$(basename "$bin")" "$raw" "$xz"
}

echo "=== 1. jshn ==="
"$cc" "${cflags[@]}" "${ubox_inc[@]}" -static -Wl,--gc-sections \
    libubox/jshn.c rt-obj/libubox-full.a json-build/libjson-c.a -lm -o rt-bin/jshn-mips
audit_bin rt-bin/jshn-mips

echo "=== 2. ucode + LuCI C modules (fs, math, log, uci, ubus, uloop, html, lucihttp, luci.core) ==="
patch -d ucode -p1 --batch --forward < ../userspace/patches/ucode-static-uclibc.patch

have_luci=0
if [[ -d luci/modules/luci-base/src && -d lucihttp/lib ]]; then
    have_luci=1
fi

uc_flags=("${cflags[@]}" -fwrapv -fno-asynchronous-unwind-tables -D_GNU_SOURCE -DNDEBUG
          -DUCODE_NO_DLOPEN -DUCODE_STATIC_MODULES -DUCODE_NO_MEMSTREAM
          -DHAVE_PARSE_END -DHAVE_ARRAY_EXT -DHAVE_JSON_UINT64
          '-DLIB_SEARCH_PATH="/usr/share/ucode/*.uc", "./*.uc"'
          -Iucode/include -Irt-inc -I. -Iubus -Iuci)
if [[ "$have_luci" -eq 1 ]]; then
    uc_flags+=(-DUCODE_LUCI_MODULES -Ilucihttp/include)
fi

uc_lib_core=(lexer lib vm chunk vallist compiler source types program platform)
for s in "${uc_lib_core[@]}"; do
    "$cc" "${uc_flags[@]}" -c "ucode/$s.c" -o "rt-obj/uc_lib_$s.o"
done
"$cc" "${uc_flags[@]}" -Duc_module_init=uc_module_init_fs -Duc_module_entry=uc_module_entry_fs \
    -c ucode/lib/fs.c -o rt-obj/uc_lib_mod_fs.o
"$cc" "${uc_flags[@]}" -Duc_module_init=uc_module_init_math -Duc_module_entry=uc_module_entry_math \
    -c ucode/lib/math.c -o rt-obj/uc_lib_mod_math.o
"$cc" "${uc_flags[@]}" -DHAVE_ULOG \
    -Duc_module_init=uc_module_init_log -Duc_module_entry=uc_module_entry_log \
    -c ucode/lib/log.c -o rt-obj/uc_lib_mod_log.o
"$cc" "${uc_flags[@]}" -DHAVE_UCI_CONF2DIR \
    -Duc_module_init=uc_module_init_uci -Duc_module_entry=uc_module_entry_uci \
    -c ucode/lib/uci.c -o rt-obj/uc_lib_mod_uci.o
"$cc" "${uc_flags[@]}" -DHAVE_ULOOP_TIMEOUT_REMAINING64 -DHAVE_UBUS_CHANNEL_SUPPORT \
    -DHAVE_NEW_UBUS_STATUS_CODES -DHAVE_UBUS_FLUSH_REQUESTS -DHAVE_UBUS_NEW_OBJ_CB \
    -Duc_module_init=uc_module_init_ubus -Duc_module_entry=uc_module_entry_ubus \
    -c ucode/lib/ubus.c -o rt-obj/uc_lib_mod_ubus.o
"$cc" "${uc_flags[@]}" -DHAVE_ULOOP_TIMEOUT_REMAINING64 -DHAVE_ULOOP_INTERVAL -DHAVE_ULOOP_SIGNAL \
    -Duc_module_init=uc_module_init_uloop -Duc_module_entry=uc_module_entry_uloop \
    -c ucode/lib/uloop.c -o rt-obj/uc_lib_mod_uloop.o

if [[ "$have_luci" -eq 1 ]]; then
    # Generate plural_formula.c/.h using host lemon from luci-base (lempar.c sits beside lemon.c).
    gcc -std=gnu17 -O2 -o luci/modules/luci-base/src/contrib/lemon luci/modules/luci-base/src/contrib/lemon.c
    (cd luci/modules/luci-base/src/lib && ../contrib/lemon -q plural_formula.y)

    "$cc" "${uc_flags[@]}" -Duc_module_init=uc_module_init_html -Duc_module_entry=uc_module_entry_html \
        -c luci/contrib/package/ucode-mod-html/src/html.c -o rt-obj/uc_lib_mod_html.o

    for s in utils multipart-parser urlencoded-parser; do
        "$cc" "${uc_flags[@]}" -Wno-format-truncation -c "lucihttp/lib/$s.c" -o "rt-obj/uc_lib_lh_$s.o"
    done
    "$cc" "${uc_flags[@]}" -Wno-format-truncation \
        -Duc_module_init=uc_module_init_lucihttp -Duc_module_entry=uc_module_entry_lucihttp \
        -c lucihttp/lib/ucode.c -o rt-obj/uc_lib_mod_lucihttp.o

    luci_core_flags=("${uc_flags[@]}" -Iluci/modules/luci-base/src/lib -Wno-unused-function -Wno-sign-compare)
    "$cc" "${luci_core_flags[@]}" -c luci/modules/luci-base/src/lib/lmo.c -o rt-obj/uc_lib_lmo.o
    "$cc" "${luci_core_flags[@]}" -c luci/modules/luci-base/src/lib/plural_formula.c -o rt-obj/uc_lib_plural.o
    "$cc" "${luci_core_flags[@]}" \
        -Duc_module_init=uc_module_init_luci_core -Duc_module_entry=uc_module_entry_luci_core \
        -c luci/modules/luci-base/src/lib/luci.c -o rt-obj/uc_lib_mod_luci_core.o
fi

"$ar" rcs rt-obj/libucode-full.a rt-obj/uc_lib_*.o

"$cc" "${uc_flags[@]}" -c ucode/main.c -o rt-obj/uc_main.o
"$cc" "${uc_flags[@]}" -static -Wl,--gc-sections \
    rt-obj/uc_main.o rt-obj/libucode-full.a \
    rt-obj/libubus.a rt-obj/libuci.a rt-obj/libubox-full.a json-build/libjson-c.a \
    "${crypt_lib[@]}" -lm -o rt-bin/ucode-mips
audit_bin rt-bin/ucode-mips

echo "=== 3. rpcd (with static file + rpc-sys + ucode plugins and /usr/libexec/rpcd exec) ==="
patch -d rpcd -p1 --batch --forward < ../userspace/patches/rpcd-static-plugins.patch
rpcd_flags=("${cflags[@]}" "${extra_defs[@]}" -DSTATIC_PLUGINS -DSTATIC_UCODE_PLUGIN
            '-DINSTALL_PREFIX="/usr"' -Irt-inc -I. -Irpcd/include -Iucode/include -Iubus -Iuci)
"$cc" "${rpcd_flags[@]}" -Drpc_plugin=rpc_file_plugin -c rpcd/file.c -o rt-obj/rpcd_file.o
"$cc" "${rpcd_flags[@]}" -Drpc_plugin=rpc_sys_plugin -c rpcd/sys.c -o rt-obj/rpcd_sys.o
"$cc" "${rpcd_flags[@]}" -D_GNU_SOURCE -Drpc_plugin=rpc_ucode_plugin -c rpcd/ucode.c -o rt-obj/rpcd_ucode.o
"$cc" "${rpcd_flags[@]}" -static -Wl,--gc-sections \
    rpcd/{main,exec,session,uci,rc,plugin}.c \
    rt-obj/rpcd_file.o rt-obj/rpcd_sys.o rt-obj/rpcd_ucode.o \
    rt-obj/libucode-full.a rt-obj/libubus.a rt-obj/libuci.a rt-obj/libubox-full.a json-build/libjson-c.a \
    "${crypt_lib[@]}" -lm -o rt-bin/rpcd-mips
audit_bin rt-bin/rpcd-mips

echo "=== 4. uhttpd (with static uhttpd_ubus handler) ==="
uhttpd_flags=("${cflags[@]}" "${extra_defs[@]}" -D_FILE_OFFSET_BITS=64 -DHAVE_UBUS
              -Irt-inc -I. -Iuhttpd -Iubus)
"$cc" "${uhttpd_flags[@]}" -Duhttpd_plugin=uhttpd_ubus_plugin -c uhttpd/ubus.c -o rt-obj/uhttpd_ubus.o
"$cc" "${uhttpd_flags[@]}" -static -Wl,--gc-sections \
    uhttpd/{main,listen,client,utils,file,auth,cgi,relay,proc,handler}.c \
    ../userspace/uhttpd_static_plugin.c rt-obj/uhttpd_ubus.o \
    rt-obj/libubus.a rt-obj/libubox-full.a json-build/libjson-c.a \
    "${crypt_lib[@]}" -lm -o rt-bin/uhttpd-mips
audit_bin rt-bin/uhttpd-mips

echo "=== 5. procd (+ init, askfirst, udevtrigger, upgraded) ==="
procd_flags=("${cflags[@]}" -DHAS_UDEBUG
             '-DEARLY_PATH="/usr/sbin:/sbin:/usr/bin:/bin"'
             -Iprocd -Iudebug -Irt-inc -I. -Iubus -Iuci)
procd_srcs=(procd signal state hotplug-dispatch inittab rcS ubus system sysupgrade
            watchdog plug/coldplug plug/hotplug initd/mkdev
            service/service service/instance service/validate service/trigger service/watch service/vrf
            utils/utils utils/cgroup)
for s in "${procd_srcs[@]}"; do
    out="rt-obj/procd_${s//\//_}.o"
    "$cc" "${procd_flags[@]}" -c "procd/$s.c" -o "$out"
done
"$cc" "${procd_flags[@]}" -static -Wl,--gc-sections \
    rt-obj/procd_*.o rt-obj/libudebug.a rt-obj/libubus.a rt-obj/libuci.a \
    rt-obj/libubox-full.a json-build/libjson-c.a -lm -o rt-bin/procd-mips
audit_bin rt-bin/procd-mips

"$cc" "${procd_flags[@]}" -static -Wl,--gc-sections \
    procd/initd/{init,early,preinit,mkdev}.c procd/{sysupgrade,watchdog}.c procd/utils/utils.c \
    rt-obj/libudebug.a rt-obj/libubus.a rt-obj/libubox-full.a json-build/libjson-c.a -lm -o rt-bin/init-mips
audit_bin rt-bin/init-mips

"$cc" "${procd_flags[@]}" -static -Wl,--gc-sections \
    procd/utils/askfirst.c -o rt-bin/askfirst-mips
audit_bin rt-bin/askfirst-mips

"$cc" "${procd_flags[@]}" -static -Wl,--gc-sections \
    procd/plug/udevtrigger.c -o rt-bin/udevtrigger-mips
audit_bin rt-bin/udevtrigger-mips

"$cc" "${procd_flags[@]}" -static -Wl,--gc-sections \
    procd/upgraded/upgraded.c procd/watchdog.c \
    rt-obj/libubox-full.a -lm -o rt-bin/upgraded-mips
audit_bin rt-bin/upgraded-mips

if [[ "$audit_fail" -ne 0 ]]; then
    echo "REFUSING: one or more runtime binaries failed Lexra ISA audit." >&2
    exit 1
fi

echo "=== Runtime build complete ==="
ls -lh rt-bin/
