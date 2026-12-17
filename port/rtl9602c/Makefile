# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk

ARCH:=mips
BOARD:=rtl9602c
BOARDNAME:=Realtek RTL9602C (Lexra RLX5281 development)
CPU_TYPE:=rlx5281
CPU_CFLAGS_rlx5281:=-march=mips2 -mdivide-breaks -fno-isolate-erroneous-paths-dereference -fno-isolate-erroneous-paths-attribute -mabi=32 -msoft-float -EB
DEVICE_TYPE:=basic
FEATURES:=squashfs source-only
KERNEL_PATCHVER:=6.18
KERNELNAME:=vmlinux

define Target/Description
  ODI RTL9602C kernel bring-up. Requires an instruction-audited RLX5281
  toolchain. No flashable OpenWrt image recipe is enabled.
endef

include $(INCLUDE_DIR)/target.mk

$(eval $(call BuildTarget))
