AR6014_FWEXTRACT_VERSION = local
AR6014_FWEXTRACT_SITE = $(BR2_EXTERNAL_LINUX3DS_WIFI_PATH)/../../tools/ar6014-fwextract
AR6014_FWEXTRACT_SITE_METHOD = local
AR6014_FWEXTRACT_LICENSE = GPL-2.0+

define AR6014_FWEXTRACT_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) -std=gnu11 -Wall \
		-o $(@D)/ar6014-fwextract $(@D)/ar6014-fwextract.c
endef

define AR6014_FWEXTRACT_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/ar6014-fwextract $(TARGET_DIR)/usr/bin/ar6014-fwextract
endef

$(eval $(generic-package))
