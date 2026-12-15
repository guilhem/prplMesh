# SPDX-License-Identifier: BSD-2-Clause-Patent

include $(TOPDIR)/rules.mk

LUCI_TITLE:=LuCI support for prplMesh
LUCI_DEPENDS:=+luci-base +rpcd-mod-iwinfo +coreutils-timeout
LUCI_URL:=https://github.com/guilhem/prplMesh

PKG_VERSION:=1.0.0
PKG_RELEASE:=1
PKG_PO_VERSION:=$(PKG_VERSION)-r$(PKG_RELEASE)
PKG_LICENSE:=BSD-2-Clause-Patent

include $(TOPDIR)/feeds/luci/luci.mk

# call BuildPackage - OpenWrt buildroot signature
