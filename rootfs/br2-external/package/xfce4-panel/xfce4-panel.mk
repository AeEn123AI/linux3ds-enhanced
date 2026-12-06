################################################################################
#
# xfce4-panel (Xfce 4.20, linux3ds-enhanced desktop)
#
################################################################################

XFCE4_PANEL_VERSION = 4.20.8
XFCE4_PANEL_SOURCE = xfce4-panel-$(XFCE4_PANEL_VERSION).tar.bz2
XFCE4_PANEL_SITE = https://archive.xfce.org/src/xfce/xfce4-panel/4.20
XFCE4_PANEL_LICENSE = GPL-2.0+, LGPL-2.0+
XFCE4_PANEL_LICENSE_FILES = COPYING
XFCE4_PANEL_INSTALL_STAGING = YES
XFCE4_PANEL_DEPENDENCIES = host-pkgconf host-gettext host-libglib2 libgtk3 cairo libxfce4util libxfce4ui garcon exo xfconf libxfce4windowing libwnck3 xlib_libX11 xlib_libXext
XFCE4_PANEL_CONF_OPTS = --disable-debug --disable-gtk-doc --enable-x11 --disable-wayland --disable-gtk-layer-shell --disable-dbusmenu-gtk3 --disable-introspection --disable-vala --with-helper-path-prefix=/usr/lib
XFCE4_PANEL_CONF_ENV = $(L3DS_XFCE_CONF_ENV)

$(eval $(autotools-package))
