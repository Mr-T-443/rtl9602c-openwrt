# RTL9602C OpenWrt bring-up and engineering report

## 1. Current qualification boundary

All build, instruction-audit, packaging, QEMU user-mode runtime, and initial bench hardware trial-boot milestones are implemented and verified on an RTL9602C (`RLX5281 V0.2`, 32 MiB DRAM, 8 MiB SPI NOR) stick (uncommitted Slot 0 trial over HiSGMII, with verified automatic 300 s watchdog rollback to committed stock Slot 1). **Live fiber optical registration (GPON O5 / EPON LLID), hardware forwarding, and PPPoE passthrough remain unverified.** Keep the unmodified `odi-oss v1.21.0` reference build (`reference.yml`) as an independent reproducibility baseline.

| Workflow | What it verifies | Boundary / limitation |
| --- | --- | --- |
| [Target](../.github/workflows/target.yml) | OpenWrt `rtl9602c` (`rlx5281`) target selection, OpenWrt 6.18 generic patches, ODI board drivers, `uImage` entry/header, `vmlinux` `eret=0`/`tne=0`/ISA audit, warning classification | Uses ODI kernel builder with staged config; not yet a full OpenWrt world build |
| [Userspace](../.github/workflows/userspace.yml) | Toolchain probe, static RLX5281 `uci`, `ubusd`, `ubus`, `jshn`, `ucode` (+ 9 static LuCI/core C modules), `rpcd` (+ `file`, `rpc-sys`, `rpcd-mod-ucode`), `uhttpd` (+ `ubus`), `procd` (+ `init`, `askfirst`, `udevtrigger`, `upgraded`); `isa-audit` + `isa-allowlist`; QEMU MIPS end-to-end tests including ACL enforcement and live `/cgi-bin/luci` | QEMU user mode runs on the runner's x86-64 Linux kernel and does not emulate RLX5281 CPU quirks or hardware peripherals |
| [Experimental firmware](../.github/workflows/firmware.yml) | Reconciled `v1.21.0` + EPON PR #578 kernel & daemons + OpenWrt/LuCI SquashFS-xz rootfs, 19-ELF `isa-audit` + `isa-allowlist`, deterministic tar packaging (`ROOT_PW=locked`), `verify-firmware.sh` gates | Experimental unqualified artifact (`manifest.json`/`report.md`/`SHA256SUMS` uploaded; no release publication) |
| [LuCI package](../.github/workflows/luci.yml) | OpenWrt 25.12.6 SDK packaging of `luci-app-xpon` APK, JS syntax and mock view tests | Packaging verified on x86-64 SDK; runtime verified via `userspace.yml` |
| [Build checks](../.github/workflows/checks.yml) | Pinned metadata, shell syntax, `luci-app-xpon` privacy/adversarial tests, synthetic positive + 9 negative firmware gate tests | Host-side checks only |

## 2. CPU, kernel, and toolchain strategy (Phases 1–2)

### Lexra RLX5281 constraints and toolchain decision

The RLX5281 uses an R3000-class exception model (`rfe`, no `eret`), lacks MIPS32 `SPECIAL2` (`mul`, `clz`), traps on `teq`/`tne` and branch-likely (`beql`/`bnel`), and misexecutes `bltzl`. Crucially, as measured on hardware by `odi-oss` (`docs/KERNEL.md`), user-mode `rdhwr $3,$29` (MIPS TLS thread pointer read) dies with `SIGSEGV` (`BadVA 00000000`) under the Linux 6.18 `CPU_R3000` kernel.

* **Why stock OpenWrt `musl` is not used yet:** Upstream OpenWrt external toolchain configs only support `glibc` and `musl`, and stock MIPS `musl` requires `rdhwr $3,$29` for TLS (`__pthread_self()`). Without first implementing and hardware-validating safe `rdhwr` trap emulation in the R3000 kernel, `musl` binaries would crash on boot.
* **Selected production baseline:** Pinned `odi-toolchain-uclibc:v4` (GCC 16.2.0, binutils 2.47 with Lexra opcodes, threadless uClibc-ng 1.0.59, Linux 6.18 UAPI headers).
* **Critical GCC 16 finding fixed:** Even with `-march=mips2 -mno-branch-likely -mdivide-breaks`, GCC 16's `-fisolate-erroneous-paths-dereference` / `-fisolate-erroneous-paths-attribute` optimization emitted `teq zero,zero` traps inside `ucode` (`uc_source_line_update`, `uc_dump_insn`). Adding `-fno-isolate-erroneous-paths-dereference -fno-isolate-erroneous-paths-attribute` eliminated both illegal instructions completely. Every ELF is gated by both `isa-audit` (deny-list) and `isa-allowlist` (hardware-confirmed mnemonic allow-list).
* **Static vs. shared uClibc-ng measurement:** `probe-toolchain.sh` confirmed `odi-toolchain-uclibc:v4` ships ISA-clean shared libraries (`ld-uClibc-1.0.59.so`: `70,428` B raw / `11,980` B `xz -9`; `libuClibc-1.0.59.so`: `747,212` B raw / `200,048` B `xz -9`). Because the complete static OpenWrt + LuCI + GPON/EPON rootfs already fits inside the `2,572,288`-byte NOR slot with **`200,704` bytes spare**, static linking is retained for fault isolation and zero dynamic-loader boot risk (switching to shared uClibc-ng remains a verified fallback if future features require additional flash headroom).

### Kernel audit and warning classification

* `scripts/kernel-smoke.sh` verifies OpenWrt 6.18 generic backports, pending patches, and hacks applied ahead of ODI's RTL8686 board overlay (`port/rtl9602c/patches-6.18/0100-mtd-cmdline-no-of.patch` guards OpenWrt's OF-only MTD cmdline lookup).
* Required kernel facilities verified in final `.config`: `MACH_RTL8686`, `CPU_R3000`, `CPU_BIG_ENDIAN`, `EPOLL`, `TIMERFD`, `INOTIFY_USER`, `EVENTFD`, `SIGNALFD`, `SQUASHFS`, `SQUASHFS_XZ`, `JFFS2_FS`, `TMPFS`, `SHMEM`, `DEVTMPFS`, `UNIX`, `PACKET`, `ODI_NIC`, `ODI_SWITCH`.
* All **22 compiler warnings** in `build.log` were inspected and classified: `22/22` are GCC 16 `'retain' attribute ignored` warnings in mainline networking files (`net/core/filter.c`, `net/core/xdp.c`, `net/ipv4/tcp_cong.c`, `net/ipv4/tcp_cubic.c`); **0 warnings** originate from OpenWrt patches, `port/rtl9602c`, or ODI drivers.
* `vmlinux` verified with `eret = 0`, `tne = 0`, `0` trapping instructions, `0` FP instructions, and `uImage` entry point matching `System.map` `kernel_entry` (`0x802e66a0` on reconciled GPON+EPON kernel).

## 3. OpenWrt + LuCI + PON integration (Phases 3–5)

* **Minimal static OpenWrt + LuCI userspace (`userspace/`):**
  * Cross-compiled and ISA-audited (`isa-audit` + `isa-allowlist`) `uci`, `ubusd`, `ubus`, `jshn`, `ucode` (with threadless TLS guard, `tmpfile()` fallback for `open_memstream`/`fmemopen`, and 9 static built-in modules: `fs`, `math`, `log`, `uci`, `ubus`, `uloop`, `html`, `lucihttp`, `luci.core`), `rpcd` (with static `file`, `rpc-sys`, and `rpcd-mod-ucode` plugins + `/usr/libexec/rpcd/*` exec), `uhttpd` (with static `uhttpd_ubus` JSON-RPC proxy), and `procd` (`procd`, `init`, `askfirst`, `udevtrigger`, `upgraded` linked against pinned `libudebug`).
  * **Runtime architecture choice:** BusyBox `init` + ODI's hardware-validated `rcS`, `rcS.pon`, `slot-state.sh`, `trial-guard.sh`, `safe-mode.sh`, and `respawn.sh` supervision are preserved verbatim so PON register ordering, watchdog deadlines, and automatic trial-boot rollback are untouched. `confd` and `metricsd` are replaced by `svc-ubusd.sh`, `svc-rpcd.sh`, `svc-procd.sh` (non-PID-1 `system`/`service` ubus provider), `svc-uhttpd.sh` (port 80 `/cgi-bin/luci` + `/ubus`), and `svc-xpon-telemetry.sh` (RAM-only `/var/run` DDM/OAM refresher).
  * **Flash-wear protection:** `/etc/config` stays a symlink to `/var/config` (`mtd3` jffs2). Default OpenWrt UCI files live in read-only `/etc/openwrt-defaults/` and are seeded once if absent by `seed-openwrt-config.sh`.
* **EPON PR #578 reconciliation (`scripts/reconcile-epon.sh`):**
  * Deterministically 3-way merges `d37abe1` (base `20f26a5`) onto `odi-oss v1.21.0` (`020efe1`): all 21 shared kernel driver files merge cleanly; the 3 script hunks (`diag-bundle.sh`, `flash`, `rcs-lib.sh`) preserve both `v1.21.0` MAC scrubbing/keys/`crumb_warn` and opt-in EPON (`PON_MODE=2` + `EPON_MAC_ADDR`). All EPON host suites pass (`epon_boot_test`: 86/86 + 11 OAM/protocol suites) and `oamd` QEMU tests pass.
* **LuCI XPON status (`package/luci-app-xpon`):**
  * Read-only ACL (`xpon.status` only), bounded parsing, privacy-sanitized output, dedicated **Status → XPON** dashboard and **Status → Overview** (`25_xpon.js`) widget covering GPON/EPON state, optical signal, provisioning/OAM state, host link & SerDes mode, DDM optics + SoC hwmon temp, dual-slot boot/rollback state, firmware version, and RAM.

## 4. Measured flash budget and ELF audit (Phases 6–7)

Reference 8 MiB SPI NOR dual-slot layout (`k0`/`r0` = `mtd4`/`mtd5`, `k1`/`r1` = `mtd6`/`mtd7`):

| Build | `uImage` (limit `1,359,872` B) | Kernel spare | `rootfs` (limit `2,572,288` B) | Rootfs spare |
| --- | ---: | ---: | ---: | ---: |
| Stock HSGQ HGU `250620` | `1,284,886` | `74,986` | `2,539,520` | `32,768` |
| `odi-oss v1.21.0` GPON ref | `1,185,404` | `174,468` | `1,413,120` | `1,159,168` |
| Isolated EPON PR #578 | `1,188,694` | `171,178` | `1,404,928` | `1,167,360` |
| **Experimental OpenWrt + LuCI + GPON/EPON** | **`1,210,055`** | **`149,817`** | **`2,371,584`** | **`200,704`** |
| **Headless EPON + `sfp-telem` (`PROFILE=headless-epon`)** | **`1,210,055`** | **`149,817`** | **`1,044,480`** | **`1,527,808`** |

Combined experimental rootfs uncompressed breakdown (`67e61d1`, 19 audited ELF binaries, `19/19` passing `isa-audit` + `isa-allowlist`, SquashFS 4.0 `xz`, `256 KiB` blocks, `ROOT_PW=locked`):

| Directory | Uncompressed bytes | Key contents |
| --- | ---: | --- |
| `/sbin` | `2,813,276` | `dropbearmulti`, `ip`, `uci`, `ubusd`, `rpcd`, `procd` |
| `/bin` | `1,670,864` | `busybox`, `diag`, `nv`, `omcid`, `omcli`, `omciprobe`, `omcicap`, `igmpd`, `oamd`, `ubus` |
| `/www` | `908,108` | Minified LuCI base, status, system, bootstrap theme, `luci-app-xpon` |
| `/usr/bin` | `875,708` | `ucode` (with 9 static C modules), `jshn` |
| `/etc` | `524,508` | ODI skeleton, `kernel-config`, OpenWrt UCI defaults, service scripts |
| `/usr/sbin` | `359,776` | `uhttpd` (with static `uhttpd_ubus`) |
| `/lib` | `191,688` | ODI register replay tables (`sdkinit`, `modload`, `gpon_init`, `epon_init`) |
| `/usr/share` | `115,468` | LuCI ucode dispatcher/templates, `rpcd` ucode & ACLs, menus |

Note on RAM budget: target hardware has 32 MiB DRAM (`~25 MiB` usable after kernel + PBO DMA reservations). Because `uhttpd` + `rpcd` + `procd` + `ubusd` + `omcid`/`oamd` run concurrently and `ucode` runs on-demand per `/cgi-bin/luci` request, actual free RAM and OOM behavior under load **must be measured on hardware during Phase 9** before considering any build stable.

## 5. Hardware qualification results and remaining checklist (Phases 8–9)

### Bench hardware measurements (RTL9602C / RLX5281 V0.2, Slot 0 uncommitted trial)

* **Pre-flash safety & backup:** Verified stock layout (`256K boot`, `8K env`, `8K env2`, `240K config` jffs2, dual `1328K k0/k1` + `2512K r0/r1`), both U-Boot env copies CRC-valid and agreeing on `sw_commit=1`, full private 8 MiB (`mtd0`–`mtd7`) MD5/SHA-256-verified backup stored outside Git, and `ed25519` keys staged on `/var/config/dropbear.d/authorized_keys`.
* **Automatic rollback verified (Trial #1):** Booting Slot 0 without `HOST_SERDES=hisgmii` (stick stock SerDes `0x214=0x00260112`, `0x21808=0x71e0`, `0x2d8b8=0x000bffff`) booted cleanly into userspace and automatically reverted via `odi_wdt: client trial missed its 300 s deadline -- resetting` to committed stock Slot 1 (`V1.0-220923`).
* **HiSGMII boot & runtime stability (Trial #2):** Setting `HOST_SERDES=hisgmii` in `/var/config/odi.conf` synced the host SerDes in **1 s** (`host_forced=Y`, `host_autoneg=Y`, `host_link=1`), confirmed `userland_ok=1` at `21 s`, released the `trial` watchdog client on two-way SSH traffic, and ran >65 minutes (`3,906 s`) with zero kernel warnings/traps/OOMs.
* **Measured RAM & flash on 32 MiB DRAM:** `MemTotal: 26,752 kB`, `MemAvailable: 14,428 kB` (`MemFree: 7,104 kB`, `Cached: 11,844 kB`) with `ubusd`, `rpcd`, `procd`, `uhttpd`, `dropbear`, `omcid`, `syslogd`, `klogd`, and `svc-xpon-telemetry.sh` running concurrently; `/var/config` `136 / 240 KiB` (`57%`).
* **Optics, thermals, and RPC:** Laser driver `0x6a (GN25L95)` initialized cleanly, `odi_sfp_mirror` enabled host EEPROM diagnostics, SoC hwmon `70.0–75.0 °C`, module DDM `46.1 °C` / `3.225 V` / `0.00 mA` (no fiber attached), `ubus` exposed `file`, `hotplug.button`, `luci`, `rc`, `rpc-sys`, `service`, `session`, `system`, `uci`, `xpon`.
* **Hardware-only issues found and fixed:**
  1. `/www/cgi-bin/luci` used `#!/usr/bin/env ucode` while BusyBox only installed `/bin/env` (causing HTTP `500`); fixed by rewriting the CGI shebang to `#!/usr/bin/ucode`, adding `/usr/bin/env -> ../../bin/busybox`, and enforcing an interpreter-existence gate in `scripts/verify-firmware.sh`.
  2. BusyBox `awk` interpreted the escaped hyphen in `clean_token()` (`rpcd/xpon`), stripping `-` from firmware version strings; fixed by placing `-` at the end of the bracket expression (`[^A-Za-z0-9._+/ -]`).
  3. Authenticated `GET /cgi-bin/luci/` and `/admin/status/overview` threw HTTP `500` (`No Lua runtime installed`) because `luci-mod-status/ucode/template/admin_status/index.ut` was omitted from `/usr/share/ucode/luci/`; fixed in `scripts/assemble-firmware.sh`, gated in `scripts/verify-firmware.sh`, and covered by authenticated QEMU CGI assertions in `userspace/test-runtime.sh`.
  4. Fixed five additional authenticated LuCI runtime gaps via `scripts/patch-luci-stage.py` and `rootfs/openwrt/`: BusyBox-compatible `/usr/libexec/syslog-wrapper` (System Log), `luci/sys.uc` `process_list()` parsing for ODI BusyBox `top -bn1` (Processes), atomic SHA-512 `/var/config/shadow` updates in `rpcd/ucode/luci` `setPassword` (Router Password on read-only SquashFS `/etc`), `/usr/lib/os-release` + `/tmp/sysinfo/model` for `procd` `system.board` metadata, and `L.resolveDefault` on `network.interface.dump` in `routes.js` (Routing without `netifd`).


### Headless EPON bench verification (`PROFILE=headless-epon`, commit `9f408df`, Slot 1 trial)

* **Footprint & ELF audit:** `uImage` `1,210,055` / `1,359,872` B (`149,817` B spare), SquashFS-xz `rootfs` `1,044,480` / `2,572,288` B (`1,527,808` B spare — 56% smaller than `openwrt-luci`), `7/7` static ELFs (`busybox`, `diag`, `nv`, `oamd`, `dropbearmulti`, `ip`, `sfp-telem`) passing `isa-audit` (`0` RLX5281 traps, `0` FP) + `isa-allowlist`.
* **Live hardware runtime (32 MiB DRAM):** Booted cleanly via one-shot `sw_tryactive=1` with HiSGMII sync in **1 s**, `trial-guard` watchdog released on two-way TCP management at **18 s**, `safe-mode` boot counter cleared at **60 s**, and **zero** idle `respawn-off.sh` shells.
* **Measured RAM & CPU:** `MemTotal: 26,752 kB`, `MemFree: 16,072 kB`, `MemAvailable: 15,796 kB`, `Cached: 4,200 kB`, CPU `95%` idle; `sfp-telem` (`92,144 B` static binary) runs at **`464 KiB` RSS** (vs. `~6.4 MiB` RSS for `rpcd` + `uhttpd` + `svc-xpon-telemetry` + idle shells).
* **Live telemetry & SNTPv4 clock sync:** Confirmed live `/dev/odi_sw` SFF-8472 DDM (`44.39 °C`, `3.232 V`), SoC hwmon (`68.0 °C`), Port 0 UNI & Port 2 PON switch MIB counters, EPON/OAM status, embedded gzipped HTML dashboard (`GET /`), `/telemetry.jsonl` (120-sample in-RAM ring buffer), and automatic Stratum 4 SNTPv4 clock sync from `192.168.0.2:123` on the first UDP packet.
* **UDP + JSONL refactor & performance engineering (zero-broker):** Replaced `mqtt.c`, `sntp.c`, and `web/sfp-dashboard.html` with a single bound UDP socket (`udp.c`, default router `192.168.0.2:4177` ↔ ONU `4178`), 4-timestamp RTT-compensated UDP clock sync on boot/reboot and hourly (`time_sync_s: 3600`), persistent `/proc`/`/sys` FD caching (`pread(..., 0)`), cadence-tiered slow polls, exact `poll()` deadline scheduling (eliminating 200 ms spin wakeups), and a zero-`vsnprintf` compact JSONL formatter for companion OpenWrt package [`luci-app-onu`](https://github.com/Mr-T-443/luci-app-onu).
* **Measured `BEFORE` (MQTT `dc372c8`) vs. `AFTER` (UDP+JSONL) on ARM64 Cortex-A53 (`2,000` mock samples, `perf stat` + `strace -c`):**
  * Time per sample: `911.5 µs` → `91.5 µs` (**10.0× faster**).
  * User instructions / 2,000 samples: `1,344,186,337` → `64,696,284` (**20.8× reduction**).
  * Syscalls / sample: `86.3` (`56,203` `openat`) → `21.4` (`8,763` `openat`, **4.0× fewer syscalls**).
  * JSONL frame size: `1,641 B` → `775 B` (**52.8% smaller**, guaranteed `<= 1472 B` single Ethernet UDP MTU).
* **OpenWrt default root/Dropbear auth & boot-race fix:** Switched default image assembly (`ROOT_PW=openwrt`) to standard OpenWrt shadow auth (`root:x:...`, `/etc/shadow -> /etc/config/shadow`, `dropbear -B` with one-time blank `/etc/config/shadow` seeding), added a static RLX5281-audited `/sbin/passwd` (`userspace/odi-passwd/`) that atomically updates `/var/config/shadow` on read-only SquashFS (fixing BusyBox `passwd`'s `/etc/passwd+` ROFS failure), and updated `sfp-telem` to automatically republish `meta` as soon as `/var/run/odi-slot` settles after boot.
* **Hardware-discovered polish fixes:** Updated `collect_sys.c` to refresh `/var/run/odi-slot` (RAM tmpfs) once `slot-state.sh` finishes so boot-race slot fields never stick at `-1`, added fast 5 s post-step SNTP verification polling in `sntp.c`, and added HTTP `HEAD` support in `http.c`.

### Remaining live-line qualification before committing or declaring stable

1. Re-flash inactive Slot 0 with the patched image and verify live HTTP `GET /cgi-bin/luci/` (`403` login page + `200` translations/assets), authenticated LuCI **Status → Overview** & **Status → XPON** views, and hyphen-preserved `xpon.status` firmware version.
2. Validate cold power-cycle recovery, GPON (`O5`) and/or EPON (`PON_MODE=2` + `EPON_MAC_ADDR`) optical registration on a live OLT line, hardware switch forwarding, PPPoE passthrough, and sustained throughput under load.
3. Only commit the tested slot (`nv commit 0`) after all checks above pass.

* **SFF-8472 bias & clock drift polish:** Fixed SFF-8472 TX bias 1000x scaling (`raw * 2` µA instead of `* 2000`) in `collect_pon.c` and lowered default `time_sync_s` to `300` s (5 min) to keep RTL9602C wall clock within `<1 s`.
