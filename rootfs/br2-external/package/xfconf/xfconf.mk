################################################################################
#
# xfconf (Xfce 4.20, linux3ds-enhanced desktop)
#
################################################################################

XFCONF_VERSION = 4.20.0
XFCONF_SOURCE = xfconf-$(XFCONF_VERSION).tar.bz2
XFCONF_SITE = https://archive.xfce.org/src/xfce/xfconf/4.20
XFCONF_LICENSE = GPL-2.0+, LGPL-2.0+
XFCONF_LICENSE_FILES = COPYING
XFCONF_INSTALL_STAGING = YES
XFCONF_DEPENDENCIES = host-pkgconf host-gettext host-libglib2 libxfce4util libglib2 dbus
XFCONF_CONF_OPTS = --disable-debug --disable-gtk-doc --disable-gsettings-backend --disable-introspection --disable-vala --disable-checks --with-helper-path-prefix=/usr/lib
XFCONF_CONF_ENV = $(L3DS_XFCE_CONF_ENV)

$(eval $(autotools-package))
