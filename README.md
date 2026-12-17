# RTL9602C OpenWrt development

Work toward an OpenWrt and LuCI port for RTL9602C ONU sticks in the ODI DFP-34X-2C2 family.

**Status** — Research and build infrastructure. No hardware-qualified image is available here.

## Milestones

1. Rebuild the [odi-oss](https://github.com/AndreZiviani/odi-oss) GPON reference firmware on GitHub Actions and compare it with the upstream release.
2. Document CPU constraints, flash partitions, host link modes and recovery requirements by board revision.
3. Bring up an OpenWrt target and package the PON services. Evaluate [experimental EPON work](https://github.com/AndreZiviani/odi-oss/pull/578) separately.
4. Expose link and registration status in LuCI and validate on hardware.

## Hardware safety

Keep factory dumps, calibration data, PON identifiers and credentials outside this public repository. Do not attach them to issues or CI logs. A matching model name alone does not establish board compatibility. Preserve a verified stock backup and recovery path before testing firmware.
