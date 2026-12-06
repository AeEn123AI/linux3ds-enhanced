################################################################################
#
# thunar (Xfce 4.20, linux3ds-enhanced desktop)
#
################################################################################

THUNAR_VERSION = 4.20.10
THUNAR_SOURCE = thunar-$(THUNAR_VERSION).tar.bz2
THUNAR_SITE = https://archive.xfce.org/src/xfce/thunar/4.20
THUNAR_LICENSE = GPL-2.0+, LGPL-2.0+
THUNAR_LICENSE_FILES = COPYING
THUNAR_INSTALL_STAGING = YES
THUNAR_DEPENDENCIES = host-pkgconf host-gettext host-libglib2 libgtk3 pango gdk-pixbuf libxfce4util libxfce4ui xfconf exo
THUNAR_CONF_OPTS = --disable-debug --disable-gtk-doc --disable-introspection --disable-gudev --disable-notifications --disable-exif --disable-apr-plugin --disable-sbr-plugin --disable-tpa-plugin --disable-uca-plugin --disable-wallpaper-plugin --with-helper-path-prefix=/usr/lib
THUNAR_CONF_ENV = $(L3DS_XFCE_CONF_ENV)

$(eval $(autotools-package))
