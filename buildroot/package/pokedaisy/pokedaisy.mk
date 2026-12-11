################################################################################
#
# pokedaisy: PokeDaisy (gitlab.com/pokedaisy/pokedaisy, pokedaisy.com, GPL-3.0), the emulator made for the Pokémon
# games with a companion beside the game, built from its source as its own release for these handhelds is
# (scripts/ci/linux_aarch64.sh: the Linux program and its three libretro cores; linux/package.py --portmaster: what
# goes beside them), with Buildroot's toolchain. The program, the cores, their licences and where their source is go
# in /usr/lib/pokedaisy; its tile (PokeDaisy.app, as Döda Kvarter's) in /usr/share/banana/apps/pokedaisy;
# /usr/libexec/banana/run-pokedaisy starts it (and prefers this build to the Store's 1.7.0, which has one screen).
#
# 0001-*.patch is TEMPORARY: PokeDaisy's second screen (POCKET_SECOND_SCREEN: the companion on the bottom panel,
# #370), backported to 1.7.0 from the change prepared for PokeDaisy's Linux issue #14. When a PokeDaisy release has
# POCKET_SECOND_SCREEN, move POKEDAISY_VERSION and the submodule commits below to that release and delete the patch
# (or drop this package and let the Store's release be the only one: run-pokedaisy takes a release with it as it is).
#
################################################################################

POKEDAISY_VERSION = 1.7.0
POKEDAISY_SITE = https://gitlab.com/pokedaisy/pokedaisy/-/archive/v$(POKEDAISY_VERSION)
POKEDAISY_SOURCE = pokedaisy-v$(POKEDAISY_VERSION).tar.gz
POKEDAISY_LICENSE = GPL-3.0 (PokeDaisy, DSperate), MPL-2.0 (mGBA, armGBA), LGPL-2.1+ (blip_buf), BSD-3-Clause (inih), Zlib
POKEDAISY_LICENSE_FILES = LICENSE NOTICE third_party/mgba/LICENSE third_party/armgba/LICENSES/MPL-2.0.txt \
	third_party/zlib/LICENSE third_party/dsperate-lr/LICENSE third_party/dsperate-lr/DSperate/LICENSE
# SDL2 (the program's window, with BananaOS's SDL patches: both panels as one window); Python runs two of the DS
# core's generators (its data and guide tables, read from PokeDaisy's own sources)
POKEDAISY_DEPENDENCIES = sdl2 host-python3 $(BR2_CMAKE_HOST_DEPENDENCY)

# Its git submodules at the v1.7.0 tag (the archive has their folders empty): only the ones the Linux program and its
# cores are built from. armGBA's own armulators submodule is left out: only its SDL frontend uses it.
POKEDAISY_MGBA_VERSION = 26b7884bc25a5933960f3cdcd98bac1ae14d42e2
POKEDAISY_ZLIB_VERSION = 51b7f2abdade71cd9bb0e7a373ef2610ec6f9daf
POKEDAISY_ARMGBA_VERSION = 385879ae336c489e75d1102292a0dd2324407d1f
POKEDAISY_DSPERATE_LR_VERSION = 801a2dc2bd9ddc6ec66eefd7b8f621d1d4b8adb6
POKEDAISY_DSPERATE_VERSION = 99618eb956c66083618395dbae9bb5cbf0241d16
POKEDAISY_EXTRA_DOWNLOADS = \
	https://github.com/mgba-emu/mgba/archive/$(POKEDAISY_MGBA_VERSION).tar.gz \
	https://github.com/madler/zlib/archive/$(POKEDAISY_ZLIB_VERSION).tar.gz \
	https://github.com/ratherDashing/armGBA/archive/$(POKEDAISY_ARMGBA_VERSION).tar.gz \
	https://github.com/thwonp/dsperate-lr/archive/$(POKEDAISY_DSPERATE_LR_VERSION).tar.gz \
	https://github.com/beebono/DSperate/archive/$(POKEDAISY_DSPERATE_VERSION).tar.gz

# pokedaisy-submodule <commit> <its folder>: one of the archives above where the submodule would be
POKEDAISY_SUBMODULE = mkdir -p $(@D)/$(2) && $(call suitable-extractor,$(1).tar.gz) $(POKEDAISY_DL_DIR)/$(1).tar.gz | \
	$(TAR) --strip-components=1 -C $(@D)/$(2) $(TAR_OPTIONS) -

define POKEDAISY_SUBMODULES_EXTRACT
	$(call POKEDAISY_SUBMODULE,$(POKEDAISY_MGBA_VERSION),third_party/mgba)
	$(call POKEDAISY_SUBMODULE,$(POKEDAISY_ZLIB_VERSION),third_party/zlib)
	$(call POKEDAISY_SUBMODULE,$(POKEDAISY_ARMGBA_VERSION),third_party/armgba)
	$(call POKEDAISY_SUBMODULE,$(POKEDAISY_DSPERATE_LR_VERSION),third_party/dsperate-lr)
	$(call POKEDAISY_SUBMODULE,$(POKEDAISY_DSPERATE_VERSION),third_party/dsperate-lr/DSperate)
endef
POKEDAISY_POST_EXTRACT_HOOKS += POKEDAISY_SUBMODULES_EXTRACT

# pokedaisy-cmake <source folder> <build folder> [options]: configured as Buildroot's CMake packages are (its toolchain
# file: the compiler, the flags, a release build, the staging folder's SDL2)
define POKEDAISY_CMAKE
	cd $(@D) && rm -rf $(2) && PATH=$(BR_PATH) $(BR2_CMAKE) -S $(1) -B $(2) \
		-DCMAKE_TOOLCHAIN_FILE="$(HOST_DIR)/share/buildroot/toolchainfile.cmake" \
		-DCMAKE_COLOR_MAKEFILE=OFF -DBUILD_TESTING=OFF \
		-DPython3_EXECUTABLE=$(HOST_DIR)/bin/python3 $(3)
endef

# link-time optimisation (armGBA's own) needs an archiver that indexes LTO objects: the external toolchain's gcc-ar
# and gcc-ranlib (host/bin's names for them go through the compiler wrapper), as bananads
ifeq ($(BR2_TOOLCHAIN_EXTERNAL),y)
POKEDAISY_LTO_AR = -DCMAKE_AR=$(TOOLCHAIN_EXTERNAL_CROSS)gcc-ar -DCMAKE_RANLIB=$(TOOLCHAIN_EXTERNAL_CROSS)gcc-ranlib
endif

# mGBA's frontends and optional libraries, which the program doesn't build (it links no emulator) but mGBA's CMake
# would look for in the staging folder: off, as PokeDaisy's GBC core has them
POKEDAISY_MGBA_OFF = -DBUILD_QT=OFF -DBUILD_SDL=OFF -DBUILD_GL=OFF -DBUILD_GLES2=OFF -DBUILD_GLES3=OFF \
	-DUSE_DISCORD_RPC=OFF -DUSE_LUA=OFF -DUSE_FFMPEG=OFF -DUSE_LIBZIP=OFF -DUSE_SQLITE3=OFF -DUSE_ELF=OFF -DUSE_LZMA=OFF

# The program first (its zlib sources must be as the archive has them: armGBA's build renames zconf.h). The GBA core
# without -j, as PokeDaisy's own CI: under make -jN, GCC's LTO wrapper loses make's jobserver (it splits the link
# work itself).
define POKEDAISY_BUILD_CMDS
	$(call POKEDAISY_CMAKE,linux,build-host,-DBUILD_LTO=OFF $(POKEDAISY_MGBA_OFF))
	PATH=$(BR_PATH) $(BR2_CMAKE) --build $(@D)/build-host -j$(PARALLEL_JOBS) --target pokedaisy-linux
	$(call POKEDAISY_CMAKE,libretro,build-gbc)
	PATH=$(BR_PATH) $(BR2_CMAKE) --build $(@D)/build-gbc -j$(PARALLEL_JOBS) --target pokedaisy_gbc_libretro
	$(call POKEDAISY_CMAKE,libretro/armgba,build-gba,$(POKEDAISY_LTO_AR))
	PATH=$(BR_PATH) $(BR2_CMAKE) --build $(@D)/build-gba --target pokedaisy_gba_libretro
	$(call POKEDAISY_CMAKE,linux/libretro-ds,build-ds)
	PATH=$(BR_PATH) $(BR2_CMAKE) --build $(@D)/build-ds -j$(PARALLEL_JOBS) --target pokedaisy_ds_libretro
endef

POKEDAISY_LIB = $(TARGET_DIR)/usr/lib/pokedaisy
POKEDAISY_TILE = $(TARGET_DIR)/usr/share/banana/apps/pokedaisy

# what linux/package.py --portmaster puts beside the program (its README, LICENSE, NOTICE, the licences of what the
# cores are built from, where the source is), the patch as the change to it, and the tile with PokeDaisy's own art
define POKEDAISY_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/build-host/pokedaisy-linux $(POKEDAISY_LIB)/pokedaisy-linux
	$(INSTALL) -m 0755 $(@D)/build-gbc/pokedaisy_gbc_libretro.so $(@D)/build-gba/pokedaisy_gba_libretro.so \
		$(@D)/build-ds/pokedaisy_ds_libretro.so $(POKEDAISY_LIB)/
	$(INSTALL) -m 0644 $(@D)/linux/README.md $(@D)/LICENSE $(@D)/NOTICE $(POKEDAISY_LIB)/
	$(INSTALL) -D -m 0644 $(@D)/third_party/mgba/LICENSE $(POKEDAISY_LIB)/licenses/mGBA-MPL-2.0.txt
	$(INSTALL) -m 0644 $(@D)/third_party/mgba/src/third-party/blip_buf/license.txt $(POKEDAISY_LIB)/licenses/blip_buf-LGPL-2.1.txt
	$(INSTALL) -m 0644 $(@D)/third_party/mgba/src/third-party/inih/LICENSE.txt $(POKEDAISY_LIB)/licenses/inih-BSD.txt
	echo 'Pixel Operator by Jayvee Enaguas. CC0. See NOTICE.' > $(POKEDAISY_LIB)/licenses/PixelOperator.txt
	$(INSTALL) -m 0644 $(@D)/third_party/armgba/LICENSES/MPL-2.0.txt $(POKEDAISY_LIB)/licenses/armGBA-MPL-2.0.txt
	$(INSTALL) -m 0644 $(@D)/third_party/zlib/LICENSE $(POKEDAISY_LIB)/licenses/zlib.txt
	cd $(@D)/third_party/dsperate-lr && find . -type f \( -iname 'license*' -o -iname 'copying*' -o -iname 'notice*' \) | \
		while read -r f; do $(INSTALL) -D -m 0644 "$$f" "$(POKEDAISY_LIB)/licenses/dsperate-lr/$$f"; done
	$(INSTALL) -m 0644 $(POKEDAISY_PKGDIR)/0001-*.patch $(POKEDAISY_LIB)/
	printf '%s\n' \
		'PokeDaisy $(POKEDAISY_VERSION), built by BananaOS from its source with one change, the second screen' \
		'(0001-*.patch here: BananaLinux buildroot/package/pokedaisy, github.com/Bananalinux/BananaLinux).' \
		'Source: https://gitlab.com/pokedaisy/pokedaisy (tag v$(POKEDAISY_VERSION)), https://pokedaisy.com' \
		'mGBA: https://github.com/mgba-emu/mgba ($(POKEDAISY_MGBA_VERSION))' \
		'armGBA: https://github.com/ratherDashing/armGBA ($(POKEDAISY_ARMGBA_VERSION))' \
		'zlib: https://github.com/madler/zlib ($(POKEDAISY_ZLIB_VERSION))' \
		'DSperate libretro: https://github.com/thwonp/dsperate-lr ($(POKEDAISY_DSPERATE_LR_VERSION))' \
		'DSperate: https://github.com/beebono/DSperate ($(POKEDAISY_DSPERATE_VERSION))' \
		'Build: linux/README.md at the tag; BananaOS builds it as buildroot/package/pokedaisy/pokedaisy.mk says.' \
		> $(POKEDAISY_LIB)/SOURCE.txt
	$(INSTALL) -D -m 0644 $(@D)/linux/portmaster/screenshot.png $(POKEDAISY_TILE)/media/pokedaisy-image.png
	$(INSTALL) -m 0644 $(@D)/linux/portmaster/cover.png $(POKEDAISY_TILE)/media/pokedaisy-thumb.png
	$(INSTALL) -m 0644 $(@D)/linux/portmaster/marquee.png $(POKEDAISY_TILE)/media/pokedaisy-marquee.png
	$(INSTALL) -m 0644 $(POKEDAISY_PKGDIR)/gamelist.xml $(POKEDAISY_TILE)/gamelist.xml
	echo $(POKEDAISY_VERSION) > $(POKEDAISY_TILE)/VERSION
	touch $(POKEDAISY_TILE)/PokeDaisy.app
endef

$(eval $(generic-package))
