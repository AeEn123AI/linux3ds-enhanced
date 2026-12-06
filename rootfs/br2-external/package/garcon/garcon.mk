################################################################################
#
# garcon (Xfce 4.20, linux3ds-enhanced desktop)
#
################################################################################

GARCON_VERSION = 4.20.0
GARCON_SOURCE = garcon-$(GARCON_VERSION).tar.bz2
GARCON_SITE = https://archive.xfce.org/src/xfce/garcon/4.20
GARCON_LICENSE = LGPL-2.0+
GARCON_LICENSE_FILES = COPYING
GARCON_INSTALL_STAGING = YES
GARCON_DEPENDENCIES = host-pkgconf host-gettext host-libglib2 libgtk3 libxfce4util libxfce4ui
GARCON_CONF_OPTS = --disable-debug --disable-gtk-doc --disable-introspection
GARCON_CONF_ENV = $(L3DS_XFCE_CONF_ENV)

$(eval $(autotools-package))
