################################################################################
#
# exo (Xfce 4.20, linux3ds-enhanced desktop)
#
################################################################################

EXO_VERSION = 4.20.0
EXO_SOURCE = exo-$(EXO_VERSION).tar.bz2
EXO_SITE = https://archive.xfce.org/src/xfce/exo/4.20
EXO_LICENSE = GPL-2.0+, LGPL-2.0+
EXO_LICENSE_FILES = COPYING
EXO_INSTALL_STAGING = YES
EXO_DEPENDENCIES = host-pkgconf host-gettext host-libglib2 libgtk3 libxfce4util libxfce4ui
EXO_CONF_OPTS = --disable-debug --disable-gtk-doc --with-helper-path-prefix=/usr/lib
EXO_CONF_ENV = $(L3DS_XFCE_CONF_ENV)

$(eval $(autotools-package))
