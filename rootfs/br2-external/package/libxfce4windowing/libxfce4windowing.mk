################################################################################
#
# libxfce4windowing (Xfce 4.20, linux3ds-enhanced desktop)
#
################################################################################

LIBXFCE4WINDOWING_VERSION = 4.20.7
LIBXFCE4WINDOWING_SOURCE = libxfce4windowing-$(LIBXFCE4WINDOWING_VERSION).tar.bz2
LIBXFCE4WINDOWING_SITE = https://archive.xfce.org/src/xfce/libxfce4windowing/4.20
LIBXFCE4WINDOWING_LICENSE = LGPL-2.1+
LIBXFCE4WINDOWING_LICENSE_FILES = COPYING
LIBXFCE4WINDOWING_INSTALL_STAGING = YES
LIBXFCE4WINDOWING_DEPENDENCIES = host-pkgconf host-gettext host-libglib2 libgtk3 libwnck3 libdisplay-info xlib_libX11
LIBXFCE4WINDOWING_CONF_OPTS = --disable-debug --disable-gtk-doc --enable-x11 --disable-wayland --disable-tests --disable-introspection
LIBXFCE4WINDOWING_CONF_ENV = $(L3DS_XFCE_CONF_ENV)

$(eval $(autotools-package))
