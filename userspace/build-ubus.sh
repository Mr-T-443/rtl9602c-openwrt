#!/usr/bin/env bash
# Static compatibility probe. Keep native host libraries out of the target.
set -euo pipefail
export PATH=/opt/oss/bin:$PATH
cc=mips-linux-uclibc-gcc
flags='-Os -march=mips2 -mno-branch-likely -mdivide-breaks -fno-isolate-erroneous-paths-dereference -fno-isolate-erroneous-paths-attribute -mabi=32 -msoft-float -EB -ffunction-sections -fdata-sections'
cmake -S json-c -B json-build -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=mips \
    -DCMAKE_C_COMPILER="$cc" -DCMAKE_C_FLAGS="$flags" -DCMAKE_EXE_LINKER_FLAGS=-static \
    -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY \
    -DBUILD_SHARED_LIBS=OFF -DBUILD_STATIC_LIBS=ON -DDISABLE_EXTRA_LIBS=ON \
    -DDISABLE_THREAD_LOCAL_STORAGE=ON -DBUILD_TESTING=OFF -DBUILD_APPS=OFF -DDISABLE_WERROR=ON
cmake --build json-build --target json-c -j3
read -ra args <<< "$flags"
args+=(-Wall -Wextra -Werror -Wno-unused-parameter -std=gnu99 -I. -Ijson-c -Ijson-build
       '-DUBUS_UNIX_SOCKET="/var/run/ubus/ubus.sock"' -DUBUS_MAX_MSGLEN=1048576)
"$cc" "${args[@]}" -c libubox/{avl,avl-cmp,blob,blobmsg,blobmsg_json,uloop,usock,ustream,ustream-fd,vlist,utils,safe_list,kvlist,ulog,udebug}.c
mips-linux-uclibc-ar rcs libubox.a ./*.o
link() {
    local bin=$1
    shift
    "$cc" "${args[@]}" -static -Wl,--gc-sections "$@" libubox.a json-build/libjson-c.a -lm -o "$bin"
    mips-linux-uclibc-strip "$bin"
    isa-audit "$bin"
    isa-allowlist "$bin"
    stat -c '%n %s bytes' "$bin"
}
link ubusd-mips ubus/ubusd{,_proto,_id,_obj,_event,_acl,_monitor,_main}.c
link ubus-mips ubus/{cli,libubus,libubus-io,libubus-obj,libubus-sub,libubus-req,libubus-acl}.c
