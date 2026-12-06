################################################################################
#
# libxfce4ui (Xfce 4.20, linux3ds-enhanced desktop)
#
################################################################################

LIBXFCE4UI_VERSION = 4.20.2
LIBXFCE4UI_SOURCE = libxfce4ui-$(LIBXFCE4UI_VERSION).tar.bz2
LIBXFCE4UI_SITE = https://archive.xfce.org/src/xfce/libxfce4ui/4.20
LIBXFCE4UI_LICENSE = LGPL-2.0+
LIBXFCE4UI_LICENSE_FILES = COPYING
LIBXFCE4UI_INSTALL_STAGING = YES
LIBXFCE4UI_DEPENDENCIES = host-pkgconf host-gettext host-libglib2 libgtk3 libxfce4util xfconf
LIBXFCE4UI_CONF_OPTS = --disable-debug --disable-gtk-doc --enable-x11 --disable-wayland --disable-libsm --disable-startup-notification --disable-glibtop --disable-epoxy --disable-gudev --disable-gladeui2 --disable-introspection --disable-vala --disable-tests --with-vendor-info=linux3ds-enhanced
LIBXFCE4UI_CONF_ENV = $(L3DS_XFCE_CONF_ENV)
# ltmain.sh is libtool 2.5.4.23 (a 2.6 pre-release): buildroot would pick
# its 2.4.4 patch, which does not apply; the 2.6.0 one does.
LIBXFCE4UI_LIBTOOL_PATCH = NO
define LIBXFCE4UI_LIBTOOL_PATCH_V26
	for i in `find $(@D) -name ltmain.sh`; do \
		patch -i support/libtool/buildroot-libtool-v2.6.0.patch $$i || exit 1; \
	done
endef
LIBXFCE4UI_POST_PATCH_HOOKS += LIBXFCE4UI_LIBTOOL_PATCH_V26

$(eval $(autotools-package))
