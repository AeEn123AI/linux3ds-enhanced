################################################################################
#
# xfdesktop (Xfce 4.20, linux3ds-enhanced desktop)
#
################################################################################

XFDESKTOP_VERSION = 4.20.2
XFDESKTOP_SOURCE = xfdesktop-$(XFDESKTOP_VERSION).tar.bz2
XFDESKTOP_SITE = https://archive.xfce.org/src/xfce/xfdesktop/4.20
XFDESKTOP_LICENSE = GPL-2.0+
XFDESKTOP_LICENSE_FILES = COPYING
XFDESKTOP_INSTALL_STAGING = NO
XFDESKTOP_DEPENDENCIES = host-pkgconf host-gettext host-libglib2 libgtk3 cairo libxfce4util libxfce4ui xfconf exo garcon libxfce4windowing libyaml
XFDESKTOP_CONF_OPTS = --disable-debug --disable-gtk-doc --enable-x11 --disable-wayland --enable-file-icons --disable-thunarx --disable-notifications --disable-tests
XFDESKTOP_CONF_ENV = $(L3DS_XFCE_CONF_ENV)

$(eval $(autotools-package))
