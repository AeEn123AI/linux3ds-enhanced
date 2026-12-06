CTR_XBRIDGE_VERSION = local
CTR_XBRIDGE_SITE = $(BR2_EXTERNAL_LINUX3DS_WIFI_PATH)/../../tools/ctr-xbridge
CTR_XBRIDGE_SITE_METHOD = local
CTR_XBRIDGE_LICENSE = GPL-2.0+
CTR_XBRIDGE_DEPENDENCIES = xlib_libX11 xlib_libXtst xlib_libXdamage xlib_libXfixes

define CTR_XBRIDGE_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) -std=gnu11 -Wall -Wextra -Werror \
		-o $(@D)/ctr-xbridge $(@D)/ctr_xbridge.c $(@D)/xb_core.c \
		-lXdamage -lXfixes -lXtst -lXext -lX11
endef

define CTR_XBRIDGE_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/ctr-xbridge $(TARGET_DIR)/usr/bin/ctr-xbridge
endef

$(eval $(generic-package))
