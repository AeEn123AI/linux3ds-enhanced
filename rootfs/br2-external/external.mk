include $(sort $(wildcard $(BR2_EXTERNAL_LINUX3DS_WIFI_PATH)/package/*/*.mk))

ifeq ($(BR2_PACKAGE_XSERVER_XORG_SERVER),y)
# Xvfb only: no GL driver exists, so never build GLX/DRI even though
# libglvnd's dispatch libGL satisfies buildroot's HAS_LIBGL.
XSERVER_XORG_SERVER_CONF_OPTS += --disable-glx --disable-dri
endif

ifeq ($(BR2_PACKAGE_NETSURF)$(BR2_PACKAGE_XCB_UTIL_IMAGE),yy)
# Let libnsfb build its X (xcb) surface so the same netsurf-fb binary runs
# in a window on the Xfce desktop (see patches/netsurf/0102).
$(NETSURF_TARGET_CONFIGURE): | libxcb xcb-util xcb-util-image xcb-util-keysyms xcb-util-wm
endif

# Xfce's configure wants absolute paths for the glib build tools (the
# staging .pc files only name them)
L3DS_XFCE_CONF_ENV = \
	GDBUS_CODEGEN=$(HOST_DIR)/bin/gdbus-codegen \
	GLIB_COMPILE_RESOURCES=$(HOST_DIR)/bin/glib-compile-resources \
	GLIB_GENMARSHAL=$(HOST_DIR)/bin/glib-genmarshal \
	GLIB_MKENUMS=$(HOST_DIR)/bin/glib-mkenums

# dbus lives in xfce.sqfs (session bus only); its setuid system-bus launch
# helper is not in the initramfs, so drop its permissions table entry
ifeq ($(BR2_PACKAGE_DBUS),y)
DBUS_PERMISSIONS =
endif
