################################################################################
#
# libretro-ardens
#
################################################################################

# Ardens, the Arduboy emulator (an ATmega32U4 with its 128x64 screen), as a libretro core (systems.conf's [arduboy]).
# Its CMake build needs only the miniz submodule, which GitHub's tarball leaves out: fetched as a second download and
# unpacked into deps/miniz. Without git data its version reads "HEAD" in RetroArch. MIT (miniz: MIT)
LIBRETRO_ARDENS_VERSION = 5653e15d75e61ce748699bd8f3283deac52c829f
LIBRETRO_ARDENS_SITE = $(call github,tiberiusbrown,ardens,$(LIBRETRO_ARDENS_VERSION))
LIBRETRO_ARDENS_LICENSE = MIT
LIBRETRO_ARDENS_LICENSE_FILES = LICENSE.txt
LIBRETRO_ARDENS_MINIZ_VERSION = ae07a3615925f252f54fecb84aee2e3cfd4f0676
LIBRETRO_ARDENS_EXTRA_DOWNLOADS = https://github.com/richgel999/miniz/archive/$(LIBRETRO_ARDENS_MINIZ_VERSION).tar.gz
LIBRETRO_ARDENS_CONF_OPTS = -DARDENS_LIBRETRO=ON -DARDENS_SDL=OFF -DCMAKE_BUILD_TYPE=Release

define LIBRETRO_ARDENS_MINIZ_EXTRACT
	mkdir -p $(@D)/deps/miniz
	$(call suitable-extractor,$(LIBRETRO_ARDENS_MINIZ_VERSION).tar.gz) \
		$(LIBRETRO_ARDENS_DL_DIR)/$(LIBRETRO_ARDENS_MINIZ_VERSION).tar.gz | \
		$(TAR) --strip-components=1 -C $(@D)/deps/miniz $(TAR_OPTIONS) -
endef
LIBRETRO_ARDENS_POST_EXTRACT_HOOKS += LIBRETRO_ARDENS_MINIZ_EXTRACT

define LIBRETRO_ARDENS_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0644 $$(find $(@D) -name ardens_libretro.so | head -1) $(TARGET_DIR)/usr/lib/libretro/ardens_libretro.so
endef

$(eval $(cmake-package))
