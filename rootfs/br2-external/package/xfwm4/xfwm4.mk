################################################################################
#
# xfwm4 (Xfce 4.20, linux3ds-enhanced desktop)
#
################################################################################

XFWM4_VERSION = 4.20.0
XFWM4_SOURCE = xfwm4-$(XFWM4_VERSION).tar.bz2
XFWM4_SITE = https://archive.xfce.org/src/xfce/xfwm4/4.20
XFWM4_LICENSE = GPL-2.0+
XFWM4_LICENSE_FILES = COPYING
XFWM4_INSTALL_STAGING = NO
XFWM4_DEPENDENCIES = host-pkgconf host-gettext host-libglib2 libgtk3 libxfce4util libxfce4ui xfconf libwnck3 xlib_libXinerama xlib_libXrandr xlib_libXrender xlib_libXext
XFWM4_CONF_OPTS = --disable-debug --disable-gtk-doc --disable-compositor --disable-xpresent --disable-epoxy --disable-startup-notification --enable-xsync --enable-render --enable-randr --with-helper-path-prefix=/usr/lib
XFWM4_CONF_ENV = $(L3DS_XFCE_CONF_ENV)

$(eval $(autotools-package))
