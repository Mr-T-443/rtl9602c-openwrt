# RTL9602C bring-up notes

## Scope

The lab has separate target, userspace, package and EPON experiments. No combined OpenWrt firmware is built. Keep the unmodified GPON reference available as an independent reproducibility check.

| Job | What it checks | Boundary |
| --- | --- | --- |
| [Target](../.github/workflows/target.yml) | OpenWrt target selection, generic Linux patches, board drivers, kernel size | Uses the ODI kernel builder and a staged kernel configuration |
| [Userspace](../.github/workflows/userspace.yml) | Static UCI, ubus and ubusd for big-endian MIPS, instruction audit, QEMU configuration and event exchange | QEMU user mode uses the runner's kernel |
| [LuCI](../.github/workflows/luci.yml) | OpenWrt 25.12.6 SDK package, read-only RPC and UI | SDK runs on x86-64. The package consists of scripts and metadata |
| [Experimental EPON](../.github/workflows/experimental.yml) | Pinned PR 578 host tests, kernel, image, QEMU daemon tests and reference slot fit | Separate upstream tree. No experimental firmware upload |
| [Build checks](../.github/workflows/checks.yml) | Synthetic archive fixtures, sanitized status, mode changes and offline recovery | No optical hardware |

## CPU and board

The upstream [OpenWrt tree](https://github.com/openwrt/openwrt/tree/3bff3809f0dfe21d480188157b0b9213deff0799/target/linux/realtek/rtl960x) uses a 24Kc profile for its rtl960x subtarget. Its MIPS32r2 defaults can emit instructions that a Lexra RLX5281 cannot execute. Our separate target uses the ODI RTL8686 board file and CPU_R3000 exception model. Its userspace settings follow the [ODI compiler notes](https://github.com/AndreZiviani/odi-oss/blob/v1.21.0/docs/CROSS-COMPILING.md). Compiler flags alone cannot qualify the C library or compiler runtime.

The kernel smoke test starts with signed Linux 6.18.68, then applies OpenWrt generic backports, pending changes, hacks and the platform patches. Generic MTD patch 421 assumes a device tree. The board has none, so the platform guard keeps the existing no-match return. Preserve command-line partition parsing. The target enables epoll, timerfd, eventfd, signalfd and inotify for userspace event handling.

The UCI test performs a real commit and revert on a synthetic file. The ubus test runs a daemon, sends an event through a Unix socket and checks receipt in a second emulated client. The payload is synthetic. Neither test establishes a live optical link.

## Reference flash budget

The [published HSGQ archive](https://github.com/onetwo111/gpon-ont-dumps/tree/main/HSGQ/DFP-34X-2C2) and [ODI flashing guide](https://github.com/AndreZiviani/odi-oss/blob/v1.21.0/docs/FLASHING.md) describe two independent slots in 8 MiB NOR. The first 512 KiB contain boot, environment and configuration. Each slot has separate kernel and root filesystem limits.

| Component | Limit in bytes | Stock HGU 250620 | GPON v1.21.0 | EPON experiment d37abe1 |
| --- | ---: | ---: | ---: | ---: |
| Kernel | 1,359,872 | 1,284,886 | 1,185,404 | 1,188,694 |
| Root filesystem | 2,572,288 | 2,539,520 | 1,413,120 | 1,404,928 |

The [experimental build](https://github.com/Mr-T-443/rtl9602c-openwrt/actions/runs/50010606620) has 171,178 kernel bytes and 1,167,360 rootfs bytes to spare on that layout. Those figures exclude the separate OpenWrt components. Compressed space is not transferable between partitions.

The public M114_sfp_ODI_HGU_250620.tar has SHA-256 `8f6a6cd970c3649fda0dba2daf0a4a94a6239379a107a4c46934aeaf4295bc29` and its hw_ver member reads `skip`. It cannot identify a particular board. The [Anime4000 archive](https://github.com/Anime4000/RTL960x/tree/main/Firmware/DFP-34X-2C2) lists older builds for RTL9601D. Preserve the distinction between marketed part numbers and measured hardware. A sanitized public dump cannot restore an individual device's calibration or identity.

## Integration work

- Qualify the whole OpenWrt runtime, including procd, rpcd, uhttpd, ucode and the LuCI base dependencies. Measure the final compressed filesystem and free RAM under load.
- Integrate PON startup, watchdog handling, persistent configuration and management access. Reconcile the GPON release and experimental EPON revisions before combining them.
- On owned test hardware, confirm the exact board, CPU, RAM, NOR layout, running slot, boot environment and negotiated host link. Preserve and privately verify the original partitions. Establish serial or programmer recovery before writing flash.
- Validate both slots, management reachability after a cold boot, rollback, and optical registration on an authorized test line. Keep production links out of development tests.
