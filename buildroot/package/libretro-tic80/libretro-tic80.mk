################################################################################
#
# libretro-tic80
#
################################################################################

# TIC-80, the free fantasy console, as a libretro core (systems.conf's [tic-80]), built with Lua, the language most
# carts are written in, and none of TIC-80's other script engines. Its CMake build needs eight of its submodules,
# which GitHub's tarball leaves out: each is a second download, unpacked into vendor/ (a git download with submodules
# would also fetch SDL and the other engines). Without git data its version reads "1.5.0 ()" in RetroArch.
# TIC-80: MIT; Lua, giflib, jsmn, argparse, zip: MIT; zlib: zlib; libpng: libpng; blip-buf: LGPL-2.1
LIBRETRO_TIC80_VERSION = 7ef43af8ff4f26a71ac963cb60b1026e673d12af
LIBRETRO_TIC80_SITE = $(call github,nesbox,TIC-80,$(LIBRETRO_TIC80_VERSION))
LIBRETRO_TIC80_LICENSE = MIT, Zlib, Libpng, LGPL-2.1 (blip-buf)
LIBRETRO_TIC80_LICENSE_FILES = LICENSE vendor/zlib/LICENSE vendor/libpng/LICENSE vendor/blip-buf/license.txt \
	vendor/giflib/COPYING vendor/jsmn/LICENSE vendor/argparse/LICENSE vendor/zip/LICENSE.txt

# the submodules, at the commits TIC-80's tree names
LIBRETRO_TIC80_LUA = lua/lua 75ea9ccbea7c4886f30da147fb67b693b2624c26
LIBRETRO_TIC80_ZLIB = madler/zlib 51b7f2abdade71cd9bb0e7a373ef2610ec6f9daf
LIBRETRO_TIC80_BLIP_BUF = nesbox/blip-buf 330226d9b55ecbeea644e17b5e0f096a165ca07e
LIBRETRO_TIC80_ZIP = kuba--/zip 296ff2421b6bdb82575dd943fb8b5d7d5d443903
LIBRETRO_TIC80_GIFLIB = nesbox/giflib 1aa11b06d0025eda77b56aec8254130654d4397b
LIBRETRO_TIC80_LIBPNG = glennrp/libpng ed217e3e601d8e462f7fd1e04bed43ac42212429
LIBRETRO_TIC80_JSMN = zserge/jsmn 25647e692c7906b96ffd2b05ca54c097948e879c
LIBRETRO_TIC80_ARGPARSE = cofyc/argparse 0d5f5d0745df14a3f373f7eed85bf524714f4524

LIBRETRO_TIC80_VENDOR = LUA:lua ZLIB:zlib BLIP_BUF:blip-buf ZIP:zip GIFLIB:giflib LIBPNG:libpng JSMN:jsmn \
	ARGPARSE:argparse
libretro-tic80-repo = $(word 1,$(LIBRETRO_TIC80_$(1)))
libretro-tic80-sha = $(word 2,$(LIBRETRO_TIC80_$(1)))

LIBRETRO_TIC80_EXTRA_DOWNLOADS = $(foreach v,$(LIBRETRO_TIC80_VENDOR),\
	https://github.com/$(call libretro-tic80-repo,$(firstword $(subst :, ,$(v))))/archive/$(call libretro-tic80-sha,$(firstword $(subst :, ,$(v)))).tar.gz)

define LIBRETRO_TIC80_VENDOR_ONE
	mkdir -p $(@D)/vendor/$(2)
	$(call suitable-extractor,$(call libretro-tic80-sha,$(1)).tar.gz) \
		$(LIBRETRO_TIC80_DL_DIR)/$(call libretro-tic80-sha,$(1)).tar.gz | \
		$(TAR) --strip-components=1 -C $(@D)/vendor/$(2) $(TAR_OPTIONS) -

endef

define LIBRETRO_TIC80_VENDOR_EXTRACT
	$(foreach v,$(LIBRETRO_TIC80_VENDOR),$(call LIBRETRO_TIC80_VENDOR_ONE,$(firstword $(subst :, ,$(v))),$(lastword $(subst :, ,$(v)))))
endef
LIBRETRO_TIC80_POST_EXTRACT_HOOKS += LIBRETRO_TIC80_VENDOR_EXTRACT

# curl is in the image (Files' servers): without the last option TIC-80 would also want its naett submodule, the
# network code that the core has no use for
LIBRETRO_TIC80_CONF_OPTS = \
	-DBUILD_LIBRETRO=ON -DBUILD_SDL=OFF -DBUILD_SOKOL=OFF -DBUILD_PLAYER=OFF -DBUILD_TOOLS=OFF \
	-DBUILD_WITH_ALL=OFF -DBUILD_WITH_LUA=ON -DBUILD_EDITORS=OFF -DBUILD_SURF=OFF \
	-DBUILD_STATIC=ON -DBUILD_SHARED_LIBS=OFF -DCMAKE_BUILD_TYPE=MinSizeRel \
	-DCMAKE_DISABLE_FIND_PACKAGE_CURL=ON

define LIBRETRO_TIC80_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0644 $$(find $(@D) -name tic80_libretro.so | head -1) $(TARGET_DIR)/usr/lib/libretro/tic80_libretro.so
endef

$(eval $(cmake-package))
