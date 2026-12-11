################################################################################
#
# libretro-atari800
#
################################################################################

# Atari800: the Atari 400/800, XL/XE and XE Game System computers, and the 5200 console (systems.conf's [atari800] and
# [atari5200]). With no Atari ROMs in bios/ it starts on the replacements built into it, Avery Lee's AltirraOS and
# Altirra BASIC (free to copy, see atari800/src/roms), so a card needs no BIOS files; the original ROMs, when a card
# has them, are taken instead. GPL-2.0, but for three of the libretro port's helper files (libretro/retro_utils.c and .h,
# retro_disk_control.h), under libretro's non-commercial licence as Snes9x's and PicoDrive's are
LIBRETRO_ATARI800_VERSION = 87ed799f7c7f4366f4253169a1cddc7efb9ab80d
LIBRETRO_ATARI800_SITE = $(call github,libretro,libretro-atari800,$(LIBRETRO_ATARI800_VERSION))
LIBRETRO_ATARI800_LICENSE = GPL-2.0, non-commercial (three libretro helper files)
LIBRETRO_ATARI800_LICENSE_FILES = atari800/COPYING

define LIBRETRO_ATARI800_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) platform=unix CC="$(TARGET_CC)" CXX="$(TARGET_CXX)" AR="$(TARGET_AR)"
endef

define LIBRETRO_ATARI800_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0644 $(@D)/atari800_libretro.so $(TARGET_DIR)/usr/lib/libretro/atari800_libretro.so
endef

$(eval $(generic-package))
