################################################################################
#
# icewm (linux3ds-enhanced second desktop session)
#
################################################################################

ICEWM_VERSION = 4.1.0
ICEWM_SOURCE = icewm-$(ICEWM_VERSION).tar.lz
ICEWM_SITE = https://github.com/ice-wm/icewm/releases/download/$(ICEWM_VERSION)
ICEWM_LICENSE = LGPL-2.0
ICEWM_LICENSE_FILES = COPYING
ICEWM_DEPENDENCIES = host-pkgconf host-gettext imlib2 fontconfig xlib_libX11 \
	xlib_libXext xlib_libXft xlib_libXrender xlib_libXcomposite \
	xlib_libXcursor xlib_libXdamage xlib_libXfixes xlib_libXrandr \
	xlib_libXinerama xlib_libXres
ICEWM_SUPPORTS_IN_SOURCE_BUILD = NO
ICEWM_CONF_OPTS = \
	-DCONFIG_IMLIB2=ON \
	-DCONFIG_GDK_PIXBUF_XLIB=OFF \
	-DCONFIG_LIBRSVG=OFF \
	-DCONFIG_XFREETYPE=ON \
	-DCONFIG_COREFONTS=OFF \
	-DCONFIG_FRIBIDI=OFF \
	-DCONFIG_SESSION=OFF \
	-DENABLE_NLS=OFF \
	-DCONFIG_I18N=OFF \
	-DENABLE_LTO=OFF \
	-DCFGDIR=/etc/icewm \
	-DDOCDIR=/usr/share/doc/icewm

# NLS is off: do not build the translations (msgmerge/msgfmt step)
define ICEWM_NO_PO
	$(SED) 's/^add_subdirectory(po)/# &/' $(@D)/CMakeLists.txt
endef
ICEWM_POST_PATCH_HOOKS += ICEWM_NO_PO

# no sound support, no man/html docs on the 3DS
define ICEWM_TRIM
	rm -rf $(TARGET_DIR)/usr/share/doc/icewm $(TARGET_DIR)/usr/share/icewm/sounds
endef
ICEWM_POST_INSTALL_TARGET_HOOKS += ICEWM_TRIM

$(eval $(cmake-package))
