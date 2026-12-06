################################################################################
#
# xfce4-settings (Xfce 4.20, linux3ds-enhanced desktop)
#
################################################################################

XFCE4_SETTINGS_VERSION = 4.20.5
XFCE4_SETTINGS_SOURCE = xfce4-settings-$(XFCE4_SETTINGS_VERSION).tar.bz2
XFCE4_SETTINGS_SITE = https://archive.xfce.org/src/xfce/xfce4-settings/4.20
XFCE4_SETTINGS_LICENSE = GPL-2.0+
XFCE4_SETTINGS_LICENSE_FILES = COPYING
XFCE4_SETTINGS_INSTALL_STAGING = NO
XFCE4_SETTINGS_DEPENDENCIES = host-pkgconf host-gettext host-libglib2 libgtk3 libxfce4util libxfce4ui xfconf exo garcon xlib_libXi xlib_libXrandr xlib_libXcursor
XFCE4_SETTINGS_CONF_OPTS = --disable-debug --disable-gtk-doc --enable-x11 --disable-wayland --enable-xrandr --enable-xcursor --disable-xorg-libinput --disable-libxklavier --disable-libnotify --disable-gtk-layer-shell --disable-upower-glib --disable-colord --with-helper-path-prefix=/usr/lib
XFCE4_SETTINGS_CONF_ENV = $(L3DS_XFCE_CONF_ENV)

$(eval $(autotools-package))
