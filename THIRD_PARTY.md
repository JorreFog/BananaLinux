# Third-party parts

Banana's own code (ui/src, system/, buildroot/package, tools/) is under the MIT license in LICENSE. It also carries:

| What | Where | From | License |
|---|---|---|---|
| ROCKNIXDS Pixel's engine (RndsRaster, RndsUI) and its theme assets (icons, sounds, Pixelify Sans) | ui/rnds, ui/assets/rnds | [ROCKNIXDS](https://github.com/Bananalinux/ROCKNIXDS), imported by tools/import-rnds.sh | MIT; Pixelify Sans: SIL OFL 1.1 (fonts/OFL.txt), modified for Banana: Cyrillic О and П mapped to its O and Π glyphs (it had no others for them); console icons: BenJelter's Console Icon Pack (see systems.cfg) |
| M PLUS Rounded 1c Medium, the Store's typeface in its 3DS and DSi styles | buildroot/patches/rocknixds-store/0007 (src/nfont_data.h) | [google/fonts](https://github.com/google/fonts/tree/main/ofl/mplusrounded1c), baked by the patch's tools/make-nfont.py | SIL OFL 1.1 (src/OFL-MPLUSRounded.txt in the patch) |
| Inter (the Carts theme's typeface) | ui/assets/banana/fonts | [rsms/inter](https://github.com/rsms/inter) v4.1 | SIL OFL 1.1 (fonts/Inter-LICENSE.txt) |
| The Glass themes' console icons (Canvas's system icons, trimmed and resized to 192 px PNGs; the others in that folder are Banana's own drawings) | system/rootfs/usr/share/banana/themes/glass/icons (nds, gba, gbc, gb, nes, snes, megadrive, psx, n64, gameandwatch, psp, arcade, neogeo, cps1, cps2, cps3, ports, pico-8) | [Canvas](https://github.com/Siddy212/canvas-es) by Siddy212, _inc/systems/carousel-icons-icons | CC0 1.0 |
| The Plaza themes' system icons: RetroArch's monochrome system shapes, cleaned to plain white shapes (tools/plaza-theme/ra) and drawn on Plaza's coloured tiles (tools/plaza-theme/make.py) | system/rootfs/usr/share/banana/themes/plaza/icons (all but storeapps, rocknixdsstore, activity, favorites, recently-played, search, together, files, downloads: Banana's own), tools/plaza-theme/ra | [libretro/retroarch-assets](https://github.com/libretro/retroarch-assets) src/xmb/monochrome | CC BY 4.0 (credited in Settings > System > Credits) |
| Nunito (the Plaza themes' typeface), its variable font made into four static weights and cut to Latin | system/rootfs/usr/share/banana/themes/plaza/fonts | [googlefonts/nunito](https://github.com/googlefonts/nunito) (Google Fonts' ofl/nunito) | SIL OFL 1.1 (fonts/OFL.txt) |
| RetroArch's app icon (the Apps shelf's RetroArch tile, every theme; its square cropped and resized to 192 px) | ui/assets/rnds/icons/retroarch.png | [libretro/RetroArch](https://github.com/libretro/RetroArch) media/icons/playstore/icon.png | GPL-3.0 (RetroArch's) |
| Fusion Pixel Font 12px, proportional, zh_hans (the CJK characters of the menu's languages), unmodified | ui/assets/rnds/fonts/fusion-pixel-12px-proportional-zh_hans.ttf | [TakWolf/fusion-pixel-font](https://github.com/TakWolf/fusion-pixel-font) 2026.10.16 | SIL OFL 1.1 (fonts/fusion-pixel-licenses/: its own, and those of Ark Pixel Font, Cubic 11 and Galmuri, which it merges) |
| The Simplified Chinese translation | ui/assets/lang/zh-cn.tsv | by Majirefy | given to BananaOS by its translator |
| The Russian translation | ui/assets/lang/ru.tsv | by Vladislav (LVD) and Ruslan (Nestrahoff) | given to BananaOS by its translator |
| The Italian translation | ui/assets/lang/it.tsv | by Olympicus | given to BananaOS by its translator |
| The Finnish translation | ui/assets/lang/fi.tsv | by HANHITSI | given to BananaOS by its translator |
| The Spanish translation | ui/assets/lang/es.tsv | by Pixelado Dev | given to BananaOS by its translator |
| The Brazilian Portuguese translation | ui/assets/lang/pt-br.tsv | by marlupatrocinio | given to BananaOS by its translator |
| The Traditional Chinese translation | ui/assets/lang/zh-hant.tsv | by Majirefy and Zhimiao | given to BananaOS by its translators |
| The BananaUI banana mark (redrawn as pixel art by tools/make-pixel-banana.py) | ui/assets/banana, the logo and boot animation | [JorreFog/helios](https://github.com/JorreFog/helios) app/src/main/res/drawable-nodpi/banana_mark.png | the same author's |
| DraStic settings and button map for the RG DS | buildroot/board/rgds/drastic.cfg | ROCKNIX drastic-sa (config/RK3566/drastic.cfg.rgds) | GPL-2.0 (ROCKNIX) |
| stb_truetype (v1.28; Activity's CJK fallback, #405) | store/apps/activity | [nothings/stb](https://github.com/nothings/stb) | public domain / MIT |
| stb_image, stb_image_write | ui/third_party, store/apps/randomizer | [nothings/stb](https://github.com/nothings/stb) | public domain / MIT |
| QR Code generator (the pairing screen's QR code) | ui/src/qr | [nayuki/QR-Code-generator](https://github.com/nayuki/QR-Code-generator) v1.8.0, unchanged (ui/src/qr/UPSTREAM) | MIT |
| rcheevos' rhash (identifies a game's file for the Achievements page), unmodified, only the hashing parts | ui/third_party/rcheevos | [RetroAchievements/rcheevos](https://github.com/RetroAchievements/rcheevos) v12.5.0 | MIT (rcheevos/LICENSE); its md5.c: zlib-style licence (L. Peter Deutsch, Aladdin Enterprises, in the file); its aes.c: tiny-AES-c, the Unlicense |
| Kernel patches, RG DS and RG DS Plus device trees, kernel config, U-Boot patches | buildroot/board/rgds | [ROCKNIX](https://github.com/ROCKNIX/distribution), pinned in board/rgds/ROCKNIX | GPL-2.0 |
| Generic DSI panel driver | buildroot/board/rgds/kernel/panel-generic-dsi.c | ROCKNIX (stolen/overlay_server) | GPL-2.0 |
| ROCKNIX joypad driver | buildroot/board/rgds/kernel/rocknix-* | [hackbar/rocknix-joypad](https://github.com/hackbar/rocknix-joypad) | GPL-2.0-or-later |
| RK3568 TF-A (BL31) | buildroot/board/rgds/rkbin | [rockchip-linux/rkbin](https://github.com/rockchip-linux/rkbin) | Rockchip's binary license (rkbin/LICENSE) |
| Nintendo DS cheat files (Action Replay codes, for BananaDS) | buildroot/package/libretro-cheats-nds (tarball) | [libretro/libretro-database](https://github.com/libretro/libretro-database) cht/Nintendo - Nintendo DS at 12c21cf | CC BY-SA 4.0 |
| BananaBrowser Store icon (also embedded in screen.png) | store/apps/bananabrowser | [belzerra/BananaBrowser](https://github.com/belzerra/BananaBrowser) v0.0.2 | MIT |

Ardens, the Arduboy core by Peter Brown (`buildroot/package/libretro-ardens`, MIT, with miniz: MIT), is downloaded at
build time.

Randomizer's baked glyphs (`store/apps/randomizer/randomizer-font.h`) are Pixelify Sans (SIL OFL 1.1), generated from `ui/assets/rnds/fonts` by Activity's `tools/make-font.py`; its `stb_image.h` is a copy of `ui/third_party/stb_image.h`. The die shelf icon is Banana's own drawing (`store/apps/randomizer/tools/make-icon.py`).

Atari800, the Atari 8-bit and 5200 core (`buildroot/package/libretro-atari800`), is downloaded at build time: GPL-2.0,
but for three helper files of its libretro port under libretro's non-commercial licence, as Snes9x's and PicoDrive's
are. It carries Avery Lee's AltirraOS and Altirra BASIC, replacements for the Atari's ROMs that anyone may copy
(their notice is in the core's atari800/src/roms), so no Atari ROM is in the image.

Bshare (`ui/src/bshare.cpp`, `ui/src/settings_bshare.cpp`) is Banana's own code: it speaks the open protocol of
[LocalSend](https://localsend.org), the free and open-source app by Tien Do Nam and its contributors, as documented in
[localsend/protocol](https://github.com/localsend/protocol), so that LocalSend's apps and the handheld can send each
other files. No LocalSend code, name or logo is included; Bshare's icon is Banana's own pixel drawing of the common
share symbol.

Caprice32, the Amstrad CPC's core (`buildroot/package/libretro-cap32`), is downloaded at build time: the emulator is
GPL-2.0, its libretro port a non-commercial licence (in its source files' headers), as Snes9x's and PicoDrive's are.
The CPC's firmware is built into it, under Amstrad's long-standing permission for emulators to include the CPC's ROMs
as long as their copyright messages stay (the CPC's start-up screen shows them). No CPC software is in the image.

RetroArch's joypad map for the RG DS (`buildroot/package/retroarch/retrogame_joypad.cfg`) is ROCKNIX's (GPL-2.0).

TIC-80, the fantasy console by Vadim Grigoruk (Nesbox) and its contributors (`buildroot/package/libretro-tic80`, MIT),
is downloaded at build time with eight of its submodules: Lua, giflib, jsmn, argparse and zip (MIT), zlib (zlib),
libpng (libpng) and blip-buf (LGPL-2.1).

BananaNES (the NES core: a fork of libretro-fceumm by CaH4e3 and the FCEUmm / libretro developers, GPL-2.0, with BananaOS' optimisations; its repo keeps the upstream history, licence and Authors file) is built from its own repo (buildroot/package/libretro-banananes).

Downloaded at build time, not kept here: RetroArch (GPL-3.0) and its cores (gpSP, Gambatte, FCEUmm, PCSX ReARMed and
Mupen64Plus-Next: GPL-2.0; mGBA: MPL-2.0; libretro's GLSL shaders: per shader, mostly GPL/public domain; RGUI's bitmap fonts from libretro/retroarch-assets rgui/font (CC BY 4.0; the Chinese/Japanese ones from PixelMPlus, free licence; the Korean one Galmuri, SIL OFL 1.1); Snes9x and PicoDrive: non-commercial licences; FinalBurn Neo: its own non-commercial licence, whose text is in the image at /usr/share/licenses/fbneo and which also bars a project that uses it from asking for donations), MAME 0.289 built with only its Game & Watch driver (mame-gnw: GPL-2.0+; Banana's patches to it in buildroot/patches/mame-gnw under the same licence), libudev-zero (ISC), for File sharing's SFTP gesftpserver (GPL-2.0+; Banana's patch to it in buildroot/patches/gesftpserver under the same licence) and libxcrypt (LGPL-2.1+), for Files' servers libsmb2 (LGPL-2.1+), libssh2 (BSD-3-Clause), libcurl (curl) and 7-Zip's 7zz (LGPL-2.1+ with the unRAR restriction for its RAR codecs; BSD for its LZFSE, Zstandard and xxHash parts, see its DOC/License.txt), Linux, U-Boot, Buildroot and its packages, PPSSPP (GPL-2.0+, its standalone program, with four of ROCKNIX's patches in buildroot/package/ppsspp), SuperDrastic (MIT) and DraStic

Mupen64Plus-Next: GPL-2.0; mGBA: MPL-2.0; libretro's GLSL shaders: per shader, mostly GPL/public domain; RGUI's bitmap fonts from libretro/retroarch-assets rgui/font (CC BY 4.0; the Chinese/Japanese ones from PixelMPlus, free licence; the Korean one Galmuri, SIL OFL 1.1); Snes9x and PicoDrive: non-commercial licences; RACE, Beetle Cygne, Beetle VB, Beetle PCE FAST, Beetle PCE, Beetle NeoPop, Beetle Lynx, Beetle PSX, Stella, Stella 2014, ProSystem, FreeIntv, VBA-M, Nestopia UE and ParaLLEl N64: GPL-2.0; PokeMini, Gearcoleco, Gearboy, Gearsystem, Geargrafx, Mesen, SwanStation and vecx: GPL-3.0; Handy and gw: zlib; O2EM: Artistic-2.0; Snes9x 2010, Genesis Plus GX and MAME 2003-Plus: non-commercial licences; FinalBurn Neo and FB Alpha 2012: their own non-commercial licences, whose texts are in the image at /usr/share/licenses/fbneo and fbalpha2012 and which also bar a project that uses them from asking for donations), MAME 0.289 built with only its Game & Watch driver (mame-gnw: GPL-2.0+; Banana's patches to it in buildroot/patches/mame-gnw under the same licence), libudev-zero (ISC), for File sharing's SFTP gesftpserver (GPL-2.0+; Banana's patch to it in buildroot/patches/gesftpserver under the same licence) and libxcrypt (LGPL-2.1+), for Files' servers libsmb2 (LGPL-2.1+), libssh2 (BSD-3-Clause), libcurl (curl) and 7-Zip's 7zz (LGPL-2.1+ with the unRAR restriction for its RAR codecs; BSD for its LZFSE, Zstandard and xxHash parts, see its DOC/License.txt), Linux, U-Boot, Buildroot and its packages, PPSSPP (GPL-2.0+, its standalone program, with four of ROCKNIX's patches in buildroot/package/ppsspp), SuperDrastic (MIT) and DraStic
(proprietary freeware by Exophase, the build ROCKNIX packages; not redistributed by this repository).

Pocket Native (both images: `buildroot/package/pocket-native`, the 3DS shelf; MIT, by whovian64 and fearkov, with the
third-party licences its build lists in THIRD_PARTY_LICENSES.txt) is downloaded as a prebuilt zip made by
`tools/pocket-native/make-runtime.sh` from its release tag; it holds no game code or data. PokeDaisy (both images:
`buildroot/package/pokedaisy`; GPL-3.0, by the PokeDaisy team, with its cores' mGBA and armGBA: MPL-2.0, DSperate:
GPL-3.0, zlib) is built from its 1.7.0 source with one change, `buildroot/package/pokedaisy/0001-*.patch` (its
companion on the second screen, until a PokeDaisy release has it); the image has its licences, the patch and where
its source is in /usr/lib/pokedaisy. On BananaOS versions without it, the Store downloads its release from
pokedaisy.com. BananaBrowser (MIT, by belzerra) is not in the image: the Store downloads its release zip from GitHub
(the upstream archive bundles Debian ARM64 runtime libraries including WPE WebKit, GStreamer, Mesa, GLib, libstdc++,
libx265 and DejaVu fonts).

`tools/pocket-native/make-runtime.sh` from its release tag; it holds no game code or data. PokeDaisy (GPL-3.0) is not
in the image: the Store downloads its release from pokedaisy.com.

DOSBox Pure, the DOS core (`buildroot/package/libretro-dosbox-pure`, GPL-2.0, by Bernhard Schelling on DOSBox by the
DOSBox Team), is downloaded at build time.

Not in the image and not downloaded at build time: EasyPSP and EasyCast (github.com/artmanul7/easypsp,
github.com/artmanul7/easycast; PPSSPP and Flycast, GPL-2.0-or-later, with Arm's Mali userspace driver under Arm's
end-user licence and the GPL-2.0 mali_kbase kernel module). The handheld fetches their author's own release, with
its licences and source archive, when a PSP or Dreamcast game is first started (usr/libexec/banana/run-easy).
