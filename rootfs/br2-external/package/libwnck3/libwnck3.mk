################################################################################
#
# libwnck3 (needed by xfwm4, xfce4-panel, libxfce4windowing)
#
################################################################################

LIBWNCK3_VERSION_MAJOR = 43
LIBWNCK3_VERSION = $(LIBWNCK3_VERSION_MAJOR).3
LIBWNCK3_SOURCE = libwnck-$(LIBWNCK3_VERSION).tar.xz
LIBWNCK3_SITE = https://download.gnome.org/sources/libwnck/$(LIBWNCK3_VERSION_MAJOR)
LIBWNCK3_LICENSE = LGPL-2.0+
LIBWNCK3_LICENSE_FILES = COPYING
LIBWNCK3_INSTALL_STAGING = YES
LIBWNCK3_DEPENDENCIES = host-pkgconf host-gettext host-libglib2 libglib2 libgtk3 \
	cairo xlib_libX11 xlib_libXres
LIBWNCK3_CONF_OPTS = \
	-Dintrospection=disabled \
	-Dgtk_doc=false \
	-Dinstall_tools=false \
	-Dstartup_notification=disabled

$(eval $(meson-package))
