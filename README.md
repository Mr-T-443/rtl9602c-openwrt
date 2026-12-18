# RTL9602C OpenWrt development

Independent, reproducible OpenWrt and LuCI firmware development for Realtek RTL9602C / Lexra RLX5281 XPON SFP ONU sticks (ODI DFP-34X-2C2 / HSGQ XPON family), built on top of pinned upstream [odi-oss](https://github.com/AndreZiviani/odi-oss) platform drivers, OpenWrt 6.18 generic kernel patches, and a native RLX5281-audited OpenWrt + LuCI userspace.

**Status** — End-to-end experimental OpenWrt + LuCI + GPON/EPON firmware assembly, CI verification, and bench hardware trial-boot qualification on an RTL9602C (`RLX5281 V0.2`, 32 MiB DRAM, 8 MiB SPI NOR) stick are operational (`uImage` `1,210,055` / `1,359,872` B, SquashFS `rootfs` `2,371,584` / `2,572,288` B, all 19 ELF binaries passing `isa-audit` + `isa-allowlist`, `~14 MiB` available RAM over >3 h uptime, HiSGMII 1 s sync, verified automatic 300 s watchdog trial rollback, and authenticated LuCI Overview/XPON/System views), alongside a lean **`PROFILE=headless-epon`** build (`rootfs` `1,044,480` / `2,572,288` B, `7/7` ELFs audited, `sfp-telem` at `464 KiB` RSS, `~16 MiB` free RAM, MQTT 3.1.1 JSONL telemetry + remote management ACKs + dual SNTPv4/MQTT clock sync, zero HTTP server or embedded HTML in firmware, and decoupled offline LAN WebSocket dashboard in `web/sfp-dashboard.html`). **Live fiber optical registration (GPON O5 / EPON LLID), hardware data-plane forwarding, and PPPoE passthrough are not yet qualified.** See [engineering bring-up report and hardware qualification checklist](docs/bring-up.md).

## Workflows

| Workflow | Status | Scope |
| --- | --- | --- |
| [Build checks](.github/workflows/checks.yml) | [![Build checks](https://github.com/Mr-T-443/rtl9602c-openwrt/actions/workflows/checks.yml/badge.svg)](https://github.com/Mr-T-443/rtl9602c-openwrt/actions/workflows/checks.yml) | Pin metadata, shell syntax, `luci-app-xpon` privacy/UI tests, synthetic positive + negative firmware verification gates |
| [GPON reference build](.github/workflows/reference.yml) | [![GPON reference build](https://github.com/Mr-T-443/rtl9602c-openwrt/actions/workflows/reference.yml/badge.svg)](https://github.com/Mr-T-443/rtl9602c-openwrt/actions/workflows/reference.yml) | Byte-for-byte reproduction of unmodified upstream `odi-oss v1.21.0` (`ROOT_PW=locked`) |
| [Experimental EPON and GPON](.github/workflows/experimental.yml) | [![Experimental EPON and GPON](https://github.com/Mr-T-443/rtl9602c-openwrt/actions/workflows/experimental.yml/badge.svg)](https://github.com/Mr-T-443/rtl9602c-openwrt/actions/workflows/experimental.yml) | Isolated upstream EPON PR #578 (`d37abe1`) host tests, QEMU `oamd` tests and slot fit |
| [RTL9602C target bring-up](.github/workflows/target.yml) | [![RTL9602C target bring-up](https://github.com/Mr-T-443/rtl9602c-openwrt/actions/workflows/target.yml/badge.svg)](https://github.com/Mr-T-443/rtl9602c-openwrt/actions/workflows/target.yml) | OpenWrt `rtl9602c` (`rlx5281`) target selection, OpenWrt 6.18 generic patches, `uImage` entry check, `vmlinux` `eret`/`tne`/ISA audit |
| [Lexra userspace](.github/workflows/userspace.yml) | [![Lexra userspace](https://github.com/Mr-T-443/rtl9602c-openwrt/actions/workflows/userspace.yml/badge.svg)](https://github.com/Mr-T-443/rtl9602c-openwrt/actions/workflows/userspace.yml) | Toolchain probe, static RLX5281 OpenWrt + LuCI runtime (`uci`, `ubusd`, `ubus`, `jshn`, `ucode` + 9 LuCI C modules, `rpcd` + `rpcd-mod-ucode`, `uhttpd` + `ubus`, `procd`), ISA audit + allowlist, QEMU MIPS end-to-end runtime & live `/cgi-bin/luci` test |
| [LuCI package](.github/workflows/luci.yml) | [![LuCI package](https://github.com/Mr-T-443/rtl9602c-openwrt/actions/workflows/luci.yml/badge.svg)](https://github.com/Mr-T-443/rtl9602c-openwrt/actions/workflows/luci.yml) | Architecture-independent `luci-app-xpon` APK built with pinned OpenWrt 25.12.6 SDK |
| [Experimental OpenWrt firmware](.github/workflows/firmware.yml) | [![Experimental OpenWrt firmware](https://github.com/Mr-T-443/rtl9602c-openwrt/actions/workflows/firmware.yml/badge.svg)](https://github.com/Mr-T-443/rtl9602c-openwrt/actions/workflows/firmware.yml) | Reconciled `v1.21.0` + EPON PR #578 + OpenWrt 6.18 kernel + full OpenWrt/LuCI SquashFS-xz rootfs assembly, 19-ELF ISA audit, deterministic packaging (`ROOT_PW=locked`), and automated verification gates |

## Hardware safety

Keep factory dumps, calibration data, PON identifiers, and credentials outside this public repository. Do not attach them to issues or CI logs. A matching model name or `hw_ver=skip` archive does not establish physical board compatibility. Never flash firmware without confirming the exact board/SoC/RAM/flash layout, taking a verified private full-flash backup, verifying recovery access, and flashing only the inactive slot via one-shot `sw_tryactive` trial boot.

## Development commands

Run `make help` for the full list of targets. Lightweight local checks need only Git, GNU Make, Bash, Python 3, Node.js, and `actionlint` (with optional `lizard`):

```sh
make test     # Metadata, shell syntax, luci-app-xpon tests, firmware gate tests
make audit    # make test + actionlint + lizard CCN <= 10 check
make luci     # LuCI XPON backend, overview widget and JS syntax checks
make pon      # Run reconciled EPON PR #578 host suites locally
make status   # Branch, git status, pinned reference and recent CI runs
```

Heavy compilation (kernel, BusyBox/Dropbear/iproute2, OpenWrt + LuCI userspace, and full firmware assembly) runs on GitHub Actions (`ubuntu-24.04`) or on an x86-64 Linux host with Docker (`make release`, `make kernel`, `make userspace`, `make image`).

## Source provenance

| Input | Pinned revision |
| --- | --- |
| `odi-oss` GPON reference (`v1.21.0`) | `020efe1f51833db0cb29ec4aae44a9b1d62c1036` |
| `odi-oss` EPON PR #578 (base `20f26a5`) | `d37abe14e9552c0c5cc342cc0b50edb5156bda0c` |
| `openwrt/openwrt` (Linux `6.18.68`) | `3bff3809f0dfe21d480188157b0b9213deff0799` |
| `openwrt/luci` | `75a306df84a020c57a631ef5b4c02ace56d93387` |
| `jow-/lucihttp` | `9b5b683fbb2bb0010aa031d620d0ab8105516757` |
| `ucode-lang/ucode` | `fda347dd78e9e5be0bc52ec64ee8b99103ee4cbe` |
| `openwrt/libubox` | `184418767364cacbab01525b533a8717d5e117e1` |
| `openwrt/uci` | `74f6277aabffc943d026f406df57c22595134c42` |
| `openwrt/ubus` | `faa929a7e720815e972768ce1bb04c4e572a1332` |
| `openwrt/udebug` | `6726e98ad69402e79b6d0b305012ace857ca0786` |
| `openwrt/rpcd` | `469d7852316ef692805396d8af744ec43604b842` |
| `openwrt/uhttpd` | `93b05e0b65d91c23c5aa8fdde378df1f174ec71d` |
| `openwrt/procd` | `e9c33ebee813ec41021537ec912969db541d8665` |
| `json-c` `0.19` | SHA-256 `704927172443309a8efeb162060bb215548e1286e5568514007dd2cc35a0a164` |

## XPON LuCI application

`package/luci-app-xpon` provides a strictly read-only, privacy-sanitized `rpcd` backend (`/usr/libexec/rpcd/xpon`), a dedicated **Status → XPON** view (`view/status/xpon.js`), and a **Status → Overview** include (`view/status/include/25_xpon.js`). It reports GPON `O1`–`O7` state/provisioning/counters, EPON LLID/OAM/FEC/LOS/CDR counters, host link & SerDes mode, optical DDM + SoC hwmon temperature, dual-slot boot/rollback state (`/var/run/odi-slot`), firmware version, and RAM availability without exposing serial numbers, MAC addresses, or subscriber credentials. It explicitly separates optical signal, registration, control-plane provisioning, host link, and end-to-end internet connectivity.

## Headless EPON profile (`PROFILE=headless-epon`) & native C telemetry (`sfp-telem`)

For lean production EPON deployments (keeping A/B dual-slot rollback, watchdog confirmation, `oamd`, `dropbear`, `busybox`, `ip`, `diag`, `nv`, `sdkinit.bin`, and `epon_init.bin`), `PROFILE=headless-epon` strips LuCI, `uhttpd`, `rpcd`, `ucode`, `procd`, `ubusd`, `ubus`, `uci`, `jshn`, GPON-only binaries/blobs (`omcid`, `igmpd`, `gpon_init.bin`, `modload.bin`), and idle `respawn-off.sh` `inittab` slots — replacing the entire web/RPC stack with a single static RLX5281-audited C11 daemon (`userspace/sfp-telem`, compiled with `-Os`, dead-code elimination, `-fomit-frame-pointer`, `-fno-unwind-tables`, `-Wl,-z,noexecstack`, plus toolchain-probed `-flto=auto` and `-fstack-protector-strong`):

* **JSONL telemetry HTTP API (port `80`, non-blocking `poll()`, zero `fork()`, CORS-enabled):**
  * `GET /telemetry.jsonl` — latest 2-second sample (SFF-8472 optical RX/TX dBm via integer Q30 `log2`, bias mA, voltage, module + SoC die temp, alarm/LOS/TX_FAULT flags, `/proc/odi_epon/status`, privacy-sanitized `/var/run/oamd.status`, Port 0 UNI & Port 2 PON MIB bytes/packets/rates/drops/CRC, CPU breakdown, RAM, load, uptime, cached A/B boot slot, SNTP sync status).
  * `GET /telemetry.jsonl?history=N` — up to 120 recent 2-second samples from an in-RAM ring buffer (zero flash writes).
  * `GET /` — serves `web/sfp-dashboard.html` directly from a deterministic gzip-9 C array (`~5.5 KiB` compressed), or host `web/sfp-dashboard.html` on your OpenWrt router (e.g. `/www/sfp.html`) to poll `telemetry.jsonl` every 2 seconds.
  * `GET /health` — liveness JSON (`{"ok":true,"samples":N}`).
* **Built-in RFC 4330 SNTPv4 clock sync:** Queries `NTP_SERVER` (default `192.168.0.2:123`, e.g. BPI-R3 `chrony-nts`) on startup and every 15 minutes, stepping via `settimeofday()` on large offsets and slewing via `adjtimex(ADJ_OFFSET_SINGLESHOT)` under 500 ms. Configurable via `/etc/scripts/flash set` (`NTP_SERVER`, `TELEM_PORT`, `TELEM_INTERVAL_MS`).
* **Local verification:** `make telem` runs ASan/UBSan + release builds against `tests/test-sfp-telem.py` (JSONL schema, fixed-point optics math, privacy MAC-leak guard, HTTP/CORS/gzip, and live mock UDP SNTPv4 server); `make audit` enforces `lizard -C 10`, `actionlint`, and shell syntax across all scripts.

### `headless-epon` MQTT Telemetry & Remote Management

`PROFILE=headless-epon` runs a zero-dependency static C11 daemon (`/usr/sbin/sfp-telem`) with **no HTTP listener and no embedded HTML**. Credentials and runtime parameters live on `/etc/config/sfp-telem.ini` (`chmod 600` on `mtd3`, template in `/etc/sfp-telem.ini.example`, accepting both `key: value` and `key = value`):

* **Config keys:** `broker:`, `user:`, `pass:`, `client_id:`, `prefix:` (default `sfp/onu`), `keepalive_s:`, `interval_ms:`, `on_demand:`, `time_mode:` (`both|sntp|mqtt|off`), `ntp_server:`, `time_topic:`.
* **MQTT Topics:**
  * `<prefix>/status` (QoS 1, retained + LWT `{"online":false}`): instant online/offline detection.
  * `<prefix>/meta` (QoS 1, retained): static firmware/profile, slot state, SoC limits, and SFF-8472 DDM vendor/part/alarm thresholds (published once on connect and on demand).
  * `<prefix>/telemetry` (QoS 0, compact JSONL): 2 s live stream covering CPU/RAM/RSS/load, `/proc/odi_wdt/*` watchdog, `/var/run/respawn/*` crash counters, SFF-8472 optics + SoC hwmon, full `/proc/odi_epon/status` + `oamd.status` (FEC, MPCP, OAM, CTC), UNI Port 0 & PON Port 2 switch MIBs, `/proc/odi_nic` + `br0` counters, clock sync status, and MQTT health (with MACs and passwords scrubbed).
  * `<prefix>/cmd` → `<prefix>/ack` (QoS 1): allowlisted remote commands with structured JSONL ACKs (`ping`, `status`/`meta`, `pause`/`resume`, `set_interval`, `sync_time`, `set_time`, `oamd_restart`, `oamd_trace`, `slot_refresh`, `commit_slot` with `confirm:true` + running-slot check, `diag_logs`, and `reboot` with `confirm:true`).
  * `<prefix>/time` (QoS 0): optional MQTT epoch time broadcast (`{"epoch":...,"ms":...,"stratum":...}`) alongside RFC 4330 SNTPv4.
* **Decoupled Offline LAN Console (`web/sfp-dashboard.html`):** Single self-contained HTML file with an embedded MQTT 3.1.1 WebSocket client (`ws://<broker>:9001`), zero CDN dependencies, browser-configured credentials, live sparklines, JSONL export, and remote command controls.

### OpenWrt Default SSH Authentication (`dropbear -B` + `/sbin/passwd`)

By default (`ROOT_PW=openwrt`), both `headless-epon` and `openwrt-luci` match standard OpenWrt login behavior:

* `/etc/passwd` uses shadow authentication (`root:x:0:0:root:/root:/bin/sh`) with `/etc/shadow -> /etc/config/shadow` on `mtd3`.
* `svc-dropbear.sh` seeds `/etc/config/shadow` with a blank root password (`root::0:0:99999:7:::`, `chmod 600`) once if absent (zero flash wear afterwards) and starts Dropbear with `-B`, allowing SSH keys and blank-password login until the user sets a password.
* `/sbin/passwd` (static RLX5281-audited C11 binary, symlinked from `/bin/passwd`) atomically writes SHA-512 (`$6$`) hashes to `/var/config/shadow` (`0600` + `fsync` + `rename`) without touching read-only SquashFS `/etc`, and supports `passwd -d` (clear back to blank), `passwd -l` (lock), and `passwd -u` (unlock). Once a password is set, Dropbear automatically enforces it and rejects blank logins.
* Strict keys-only builds remain available via `ROOT_PW=locked`.
