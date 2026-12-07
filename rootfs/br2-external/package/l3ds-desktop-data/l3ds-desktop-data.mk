L3DS_DESKTOP_DATA_VERSION = local
L3DS_DESKTOP_DATA_SITE = $(BR2_EXTERNAL_LINUX3DS_WIFI_PATH)/../desktop-data
L3DS_DESKTOP_DATA_SITE_METHOD = local
L3DS_DESKTOP_DATA_LICENSE = GPL-2.0+
L3DS_DESKTOP_DATA_DEPENDENCIES = libgtk3 host-pkgconf

# power button dialog (src/l3ds-power-dialog.c)
define L3DS_DESKTOP_DATA_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) -Wall -Wno-unused-parameter \
		-o $(@D)/l3ds-power-dialog $(@D)/src/l3ds-power-dialog.c \
		`$(PKG_CONFIG_HOST_BINARY) --cflags --libs gtk+-3.0`
endef

define L3DS_DESKTOP_DATA_INSTALL_TARGET_CMDS
	cp -a $(@D)/usr/. $(TARGET_DIR)/usr/
	$(INSTALL) -D -m 0755 $(@D)/l3ds-power-dialog $(TARGET_DIR)/usr/bin/l3ds-power-dialog
endef

$(eval $(generic-package))
