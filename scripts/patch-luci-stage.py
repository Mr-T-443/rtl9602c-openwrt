#!/usr/bin/env python3
"""Apply fail-fast RTL9602C runtime compatibility patches to staged LuCI files."""
import pathlib
import sys


def replace_exact(path: pathlib.Path, old: str, new: str, label: str) -> None:
    text = path.read_text(encoding="utf-8")
    if old not in text:
        raise SystemExit(f"FAIL: {label} anchor not found in {path}")
    path.write_text(text.replace(old, new, 1), encoding="utf-8")


def patch_sys_uc(stage: pathlib.Path) -> None:
    """Support ODI BusyBox top -bn1 format (RSS %RSS CPU %CPU) alongside standard OpenWrt top."""
    old = """export function process_list() {
\tconst top = popen('/bin/busybox top -bn1');
\tlet line, list = [];

\tfor (let line = top.read('line'); length(line); line = top.read('line')) {
\t\tlet m = match(trim(line), /^([0-9]+) +([0-9]+) +(.+) +([RSDZTWI][<NW ][<N ]) +([0-9]+m?) +([0-9]+%) +([0-9]+%) +(.+)$/);

\t\tif (m && m[8] != '/bin/busybox top -bn1') {
\t\t\tpush(list, {
\t\t\t\tPID: m[1],
\t\t\t\tPPID: m[2],
\t\t\t\tUSER: trim(m[3]),
\t\t\t\tSTAT: m[4],
\t\t\t\tVSZ: m[5],
\t\t\t\t'%MEM': m[6],
\t\t\t\t'%CPU': m[7],
\t\t\t\tCOMMAND: m[8]
\t\t\t});
\t\t}
\t}

\ttop.close();

\treturn list;
};"""
    new = """export function process_list() {
\tconst top = popen('/bin/busybox top -bn1');
\tlet list = [];

\tif (!top)
\t\treturn list;

\tfor (let line = top.read('line'); length(line); line = top.read('line')) {
\t\tlet m = match(trim(line), /^([0-9]+) +([0-9]+) +([^ ]+) +([RSDZTWI][<NW]*) +([0-9]+m?) +([0-9.]+%?) +([0-9]+ +)?([0-9.]+%?) +(.+)$/);

\t\tif (m && m[9] != '/bin/busybox top -bn1') {
\t\t\tlet mem = (index(m[6], '%') >= 0) ? m[6] : `${m[6]}%`;
\t\t\tlet cpu = (index(m[8], '%') >= 0) ? m[8] : `${m[8]}%`;
\t\t\tpush(list, {
\t\t\t\tPID: m[1],
\t\t\t\tPPID: m[2],
\t\t\t\tUSER: m[3],
\t\t\t\tSTAT: m[4],
\t\t\t\tVSZ: m[5],
\t\t\t\t'%MEM': mem,
\t\t\t\t'%CPU': cpu,
\t\t\t\tCOMMAND: m[9]
\t\t\t});
\t\t}
\t}

\ttop.close();

\treturn list;
};"""
    replace_exact(stage / "usr/share/ucode/luci/sys.uc", old, new, "process_list")


def patch_rpcd_luci(stage: pathlib.Path) -> None:
    """Update /var/config/shadow atomically with SHA-512 crypt since /etc is read-only SquashFS."""
    target = stage / "usr/share/rpcd/ucode/luci"
    replace_exact(
        target,
        "import { stdin, access, dirname, basename, open, popen, glob, lsdir, readfile, readlink, realpath, error } from 'fs';",
        "import { stdin, access, dirname, basename, open, popen, glob, lsdir, readfile, readlink, realpath, chmod, rename, error } from 'fs';",
        "rpcd/ucode/luci fs import",
    )
    replace_exact(
        target,
        "import { statvfs, uname } from 'luci.core';",
        "import { statvfs, uname, crypt } from 'luci.core';",
        "rpcd/ucode/luci core import",
    )
    old_setpw = """\tsetPassword: {
\t\targs: { username: 'root', password: 'password' },
\t\tcall: function(request) {
\t\t\tconst u = shellquote(request.args.username);
\t\t\tconst p = shellquote(request.args.password);

\t\t\treturn {
\t\t\t\tresult: system(`(echo ${p}; sleep 1; echo ${p}) | /bin/busybox passwd ${u} >/dev/null 2>&1`) == 0
\t\t\t};
\t\t}
\t},"""
    new_setpw = """\tsetPassword: {
\t\targs: { username: 'root', password: 'password' },
\t\tcall: function(request) {
\t\t\tconst user = request.args.username;
\t\t\tconst pass = request.args.password;
\t\t\tif (!match(user, /^[A-Za-z0-9_.-]+$/) || type(pass) != 'string' || !length(pass))
\t\t\t\treturn { result: false };

\t\t\tconst alpha = './0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz';
\t\t\tconst ur = open('/dev/urandom', 'r');
\t\t\tif (!ur)
\t\t\t\treturn { result: false };
\t\t\tconst raw = ur.read(16);
\t\t\tur.close();
\t\t\tif (!raw || length(raw) < 16)
\t\t\t\treturn { result: false };

\t\t\tlet salt = '';
\t\t\tfor (let i = 0; i < 16; i++)
\t\t\t\tsalt += substr(alpha, ord(raw, i) & 63, 1);

\t\t\tconst hashed = crypt(pass, `$6$${salt}`);
\t\t\tif (!hashed || substr(hashed, 0, 3) != '$6$')
\t\t\t\treturn { result: false };

\t\t\tconst shadow = '/var/config/shadow';
\t\t\tconst tmp = `${shadow}.tmp`;
\t\t\tlet lines = [];
\t\t\tlet found = false;
\t\t\tconst cur = readfile(shadow);
\t\t\tif (cur) {
\t\t\t\tfor (let ln in split(cur, '\\n')) {
\t\t\t\t\tif (!length(ln))
\t\t\t\t\t\tcontinue;
\t\t\t\t\tif (substr(ln, 0, length(user) + 1) == `${user}:`) {
\t\t\t\t\t\tpush(lines, `${user}:${hashed}:0:0:99999:7:::`);
\t\t\t\t\t\tfound = true;
\t\t\t\t\t}
\t\t\t\t\telse {
\t\t\t\t\t\tpush(lines, ln);
\t\t\t\t\t}
\t\t\t\t}
\t\t\t}
\t\t\tif (!found)
\t\t\t\tpush(lines, `${user}:${hashed}:0:0:99999:7:::`);

\t\t\tconst out = open(tmp, 'w', 0600);
\t\t\tif (!out)
\t\t\t\treturn { result: false };
\t\t\tout.write(join('\\n', lines) + '\\n');
\t\t\tout.close();
\t\t\tchmod(tmp, 0600);
\t\t\treturn { result: rename(tmp, shadow) == true };
\t\t}
\t},"""
    replace_exact(target, old_setpw, new_setpw, "rpcd/ucode/luci setPassword")


def patch_routes_js(stage: pathlib.Path) -> None:
    """Allow Status -> Routing to render /sbin/ip tables without netifd."""
    replace_exact(
        stage / "www/luci-static/resources/view/status/routes.js",
        "\t\t\tcallNetworkInterfaceDump(),",
        "\t\t\tL.resolveDefault(callNetworkInterfaceDump(), []),",
        "routes.js callNetworkInterfaceDump",
    )


def main() -> None:
    if len(sys.argv) != 2:
        raise SystemExit(f"usage: {sys.argv[0]} <staged-rootfs-dir>")
    stage = pathlib.Path(sys.argv[1])
    patch_sys_uc(stage)
    patch_rpcd_luci(stage)
    patch_routes_js(stage)
    print("Applied RTL9602C LuCI runtime patches (sys.uc, rpcd/ucode/luci, routes.js).")


if __name__ == "__main__":
    main()
