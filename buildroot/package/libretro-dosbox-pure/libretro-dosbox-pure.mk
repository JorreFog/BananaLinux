################################################################################
#
# libretro-dosbox-pure
#
################################################################################

# DOSBox Pure: DOS games, from a zip as they are (systems.conf's [dos]), with its own start menu, on-screen keyboard
# (L3) and gamepad-to-keyboard maps. Its ARMv8 dynamic recompiler is chosen by __aarch64__ (include/config.h); the
# Makefile would otherwise read the build machine's uname for CPU flags and use the host's strip, so both are given.
# GPL-2.0; it needs no BIOS (MT-32 ROMs and SoundFonts in bios/ are optional)
LIBRETRO_DOSBOX_PURE_VERSION = e39497e7c2a32c67c26e6598dd14f6d58c384bfd
LIBRETRO_DOSBOX_PURE_SITE = $(call github,libretro,dosbox-pure,$(LIBRETRO_DOSBOX_PURE_VERSION))
LIBRETRO_DOSBOX_PURE_LICENSE = GPL-2.0
LIBRETRO_DOSBOX_PURE_LICENSE_FILES = LICENSE

define LIBRETRO_DOSBOX_PURE_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) platform=unix CXX="$(TARGET_CXX)" AR="$(TARGET_AR)" \
		STRIP="$(TARGET_STRIP)" MAKE_CPUFLAGS="-DPAGESIZE=4096 -mcpu=cortex-a55"
endef

define LIBRETRO_DOSBOX_PURE_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0644 $(@D)/dosbox_pure_libretro.so $(TARGET_DIR)/usr/lib/libretro/dosbox_pure_libretro.so
endef

$(eval $(generic-package))
