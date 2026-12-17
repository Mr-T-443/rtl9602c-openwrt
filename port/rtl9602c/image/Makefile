# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/image.mk

# Deliberately refuse image assembly until the Lexra userspace is validated.
define Image/Build
	$(error RTL9602C kernel development only. No OpenWrt flash image yet)
endef

$(eval $(call BuildImage))
