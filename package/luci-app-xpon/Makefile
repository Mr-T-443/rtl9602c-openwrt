include $(TOPDIR)/rules.mk

PKG_NAME:=luci-app-xpon
PKG_VERSION:=0.1.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-or-later

include $(INCLUDE_DIR)/package.mk

define Package/luci-app-xpon
  SECTION:=luci
  CATEGORY:=LuCI
  TITLE:=Read-only XPON link status for ODI drivers
  DEPENDS:=+rpcd +luci-base
  PKGARCH:=all
endef

define Build/Compile
endef

define Package/luci-app-xpon/install
	$(CP) ./files/* $(1)/
endef

$(eval $(call BuildPackage,luci-app-xpon))
