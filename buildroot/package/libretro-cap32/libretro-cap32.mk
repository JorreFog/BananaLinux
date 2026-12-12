################################################################################
#
# libretro-cap32
#
################################################################################

# Caprice32: the Amstrad CPC 464, 664 and 6128, and the 6128 Plus with its cartridges. The CPC's firmware is built into
# the core (cap32/rom), under Amstrad's long-standing permission for emulators to include the CPC's ROMs as long as
# their copyright messages stay (the arrangement Fuse's Spectrum ROMs are under too), so a card needs no BIOS files.
# The emulator (cap32/) is GPL-2.0; the libretro port around it (libretro/, cap32/lightgun) is under libretro's
# non-commercial licence, as Snes9x's and PicoDrive's are
LIBRETRO_CAP32_VERSION = 53ad3c3757fb8a7db1e77188248414be21ae20a0
LIBRETRO_CAP32_SITE = $(call github,libretro,libretro-cap32,$(LIBRETRO_CAP32_VERSION))
LIBRETRO_CAP32_LICENSE = GPL-2.0 (cap32), non-commercial (libretro port)
LIBRETRO_CAP32_LICENSE_FILES = cap32/COPYING.txt

define LIBRETRO_CAP32_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) platform=unix CC="$(TARGET_CC)" CXX="$(TARGET_CXX)" AR="$(TARGET_AR)"
endef

define LIBRETRO_CAP32_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0644 $(@D)/cap32_libretro.so $(TARGET_DIR)/usr/lib/libretro/cap32_libretro.so
endef

$(eval $(generic-package))
