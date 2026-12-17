# RTL9602C OpenWrt development

Work toward an OpenWrt and LuCI port for RTL9602C ONU sticks in the ODI DFP-34X-2C2 family.

**Status** — Kernel and userspace bring-up. See [build status and limits](docs/bring-up.md). No hardware-qualified image is available here.

## Milestones

1. Rebuild the [odi-oss](https://github.com/AndreZiviani/odi-oss) GPON reference firmware on GitHub Actions and compare it with the upstream release.
2. Document CPU constraints, flash partitions, host link modes and recovery requirements by board revision.
3. Bring up an OpenWrt target and package the PON services. Evaluate [experimental EPON work](https://github.com/AndreZiviani/odi-oss/pull/578) separately.
4. Expose link and registration status in LuCI and validate on hardware.

## Hardware safety

Keep factory dumps, calibration data, PON identifiers and credentials outside this public repository. Do not attach them to issues or CI logs. A matching model name alone does not establish board compatibility. Preserve a verified stock backup and recovery path before testing firmware.

## Reference build

[![GPON reference build](https://github.com/Mr-T-443/rtl9602c-openwrt/actions/workflows/reference.yml/badge.svg)](https://github.com/Mr-T-443/rtl9602c-openwrt/actions/workflows/reference.yml)

The [workflow](https://github.com/Mr-T-443/rtl9602c-openwrt/actions/workflows/reference.yml) runs on GitHub-hosted x86-64 Linux. Start it with **Run workflow** or push a change to the workflow, Makefile or pinned checksum on main. No device, login secrets or self-hosted runner are needed.

It checks out [odi-oss v1.21.0](https://github.com/AndreZiviani/odi-oss/releases/tag/v1.21.0), checks the commit ID, builds with the root password locked and compares the resulting tarball with the published SHA-256. A successful run retains the image and checksum for seven days. The image is the upstream GPON firmware. It contains neither the planned OpenWrt port nor the experimental EPON code.

### Development commands

Use a clean checkout. Git, GNU Make, Bash and coreutils suffice for the input checks. Install actionlint for workflow linting.

```sh
make audit
make debug
```

To start the hosted build with GitHub CLI and follow it, run the following from a checkout with workflow permissions.

```sh
gh workflow run reference.yml --ref main
gh run list --workflow reference.yml --limit 3
```

For a local reproduction only, use a clean x86-64 Linux checkout with Docker and the [upstream build prerequisites](https://github.com/AndreZiviani/odi-oss/blob/v1.21.0/docs/BUILDING.md). Run the steps in order.

```sh
make download
make release
make verify
```

The archive is under `build/odi-oss/out/image/`. To check a downloaded archive independently, run `make verify IMAGE_DIR=/path/to/directory` with the tarball in that directory. A matching hash establishes byte equality with the pinned release. Board qualification and ISP registration require separate tests.

### Source provenance

| Input | Revision |
| --- | --- |
| GPON reference | [020efe1](https://github.com/AndreZiviani/odi-oss/commit/020efe1f51833db0cb29ec4aae44a9b1d62c1036) |
| Experimental EPON, isolated CI | [d37abe1](https://github.com/AndreZiviani/odi-oss/blob/d37abe14e9552c0c5cc342cc0b50edb5156bda0c/docs/EPON.md) |

The EPON proposal was closed without merging. Its author reported testing two sticks on one line. Keep this work separate from the reproducible GPON baseline.

## XPON status package

The [LuCI workflow](https://github.com/Mr-T-443/rtl9602c-openwrt/actions/workflows/luci.yml) produces an architecture-independent APK for an OpenWrt environment with LuCI, rpcd and the ODI kernel interfaces. Installing it on a host router alone cannot read a remote ONU. The page appears under **Status → XPON**. It reports a valid LLID separately from internet service and returns unknown when no driver data is available.

Run the local tests with `python3 tests/xpon.py` and `node tests/view.cjs`. Neither command needs a device.
