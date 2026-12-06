################################################################################
#
# libxfce4util (Xfce 4.20, linux3ds-enhanced desktop)
#
################################################################################

LIBXFCE4UTIL_VERSION = 4.20.1
LIBXFCE4UTIL_SOURCE = libxfce4util-$(LIBXFCE4UTIL_VERSION).tar.bz2
LIBXFCE4UTIL_SITE = https://archive.xfce.org/src/xfce/libxfce4util/4.20
LIBXFCE4UTIL_LICENSE = LGPL-2.0+
LIBXFCE4UTIL_LICENSE_FILES = COPYING
LIBXFCE4UTIL_INSTALL_STAGING = YES
LIBXFCE4UTIL_DEPENDENCIES = host-pkgconf host-gettext host-libglib2 libglib2
LIBXFCE4UTIL_CONF_OPTS = --disable-debug --disable-gtk-doc --disable-introspection --disable-vala
LIBXFCE4UTIL_CONF_ENV = $(L3DS_XFCE_CONF_ENV)

$(eval $(autotools-package))
