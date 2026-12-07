CTR_OSK_VERSION = local
CTR_OSK_SITE = $(BR2_EXTERNAL_LINUX3DS_WIFI_PATH)/../../tools/ctr-osk
CTR_OSK_SITE_METHOD = local
CTR_OSK_LICENSE = GPL-2.0+

define CTR_OSK_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) -std=gnu11 -Wall -Wextra -Werror \
		-o $(@D)/ctr-osk $(@D)/ctr_osk.c $(@D)/osk_core.c
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) -std=gnu11 -Wall -Wextra -Werror \
		-o $(@D)/ctr-mouse $(@D)/ctr_mouse.c $(@D)/mouse_core.c
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) -std=gnu11 -Wall -Wextra -Werror \
		-o $(@D)/ctr-powerd $(@D)/ctr_powerd.c
endef

define CTR_OSK_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/ctr-osk $(TARGET_DIR)/usr/sbin/ctr-osk
	$(INSTALL) -D -m 0755 $(@D)/ctr-mouse $(TARGET_DIR)/usr/sbin/ctr-mouse
	$(INSTALL) -D -m 0755 $(@D)/ctr-powerd $(TARGET_DIR)/usr/sbin/ctr-powerd
endef

$(eval $(generic-package))
