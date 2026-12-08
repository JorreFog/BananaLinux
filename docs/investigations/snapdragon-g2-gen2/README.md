# Banana OS on a Snapdragon G2 Gen 2 device: chip study and port plan

Research only, nothing is implemented. Written 2026-12-08 from the BananaLinux tree (0.6.0.1).

**The setup.** The device Banana will be ported to is *not* the Retroid Pocket G2 used here. The two share only
the chip, the Snapdragon G2 Gen 2. The RP G2 is a lab bench: everything it tells us about the chip carries over;
everything about its board (screen, controls, amps, battery, boot unlock) does not. So this document keeps the two
apart: **chip layer** (study now, reuse later) and **board layer** (unknown until the target device is in hand).

Reference dumps from the RP G2 are in [`soc-reference-rpg2/`](soc-reference-rpg2/): the live device tree as text
(`rpg2-live.dts`, 26.7k lines, from Android's running kernel, not root-gated), the Android kernel's config, dmesg,
getprop, the fastboot variables and two sysfs probes. The device's serial number is replaced by `<serial>` in `getprop.txt` and
`getvar-all.txt`.

## 1. The short answer

Porting Banana to this chip is feasible, and much of the chip work exists already in the community. It is a new
port, not a board variant of Banana's RK3568 build: the boot chain, kernel, GPU stack, audio and firmware handling
are all replaced, and the UI may need a one-screen mode depending on the target. Banana's userland (banana-ui,
Settings, Files, banana-fetch, launchers, store, emulators rebuilt for the new CPU, most of bananad) carries over.

What we can do before the target device arrives is most of the **chip layer**: kernel base, SoC device tree,
GPU stack, Qualcomm userland, firmware handling, CPU/GPU clock profiles, Buildroot packaging, and tests on a
reference board. That is real time saved.

## 2. What Banana OS is today (what has to change)

| Layer | Today (RG DS / RG DS Plus, RK3568) | Chip or board? |
|---|---|---|
| Boot | Boot ROM → U-Boot at SD sector 64 → `extlinux.conf` | Chip (Qualcomm ABL replaces it) + board (unlock) |
| Storage layout | SD card: FAT boot, squashfs root A/B, exFAT data | Mostly reusable; boot part changes |
| Kernel | ROCKNIX's RK3566 kernel at a pinned commit | Chip |
| GPU | Mesa 25.0.7, Panfrost only, no LLVM | Chip |
| Displays | Two 640x480 DSI panels, `banana-panel-tune` for Rockchip VOP | Board (panels) + chip (DPU) |
| Input | ADC joypad driver, touchscreen, lid | Board |
| Sound | RK817 codec, AW88166 amp, ALSA `default` written by bananad | Chip (LPASS/AudioReach) + board (codec, amps) |
| Init | busybox init, `rcS`, no udev | Reusable, plus Qualcomm daemons |
| UI | banana-ui, software rendering on KMS dumb buffers, two screens | Reusable; screen count is board |
| bananad | Lid and power sleep, battery, LEDs, sound routing | Reusable core; sleep and power are chip; lid, LEDs are board |
| Updates | `.update.tar`, squashfs slot, `extlinux.conf` `DEFAULT` | Changes with the boot chain |
| Emulators | ~15 libretro cores, DraStic/SuperDrastic, BananaDS, `-O2` for Cortex-A55 | Rebuild for the new CPU |

How tied Banana's code is to the RG DS: the lid shows up in 46 files of `ui/src`, 9 in bananad and hundreds of
lines of `system/rootfs`; the two-panel layout in 22 files of `ui/src`; `ui/src/kms.cpp` looks for exactly two
connectors. Rockchip, Panfrost and RK817 names are few and contained.

## 3. The chip: Snapdragon G2 Gen 2

Everything in this section comes from the RP G2 but belongs to the chip, so it holds for the target too.

### Identity

| | | Source |
|---|---|---|
| Marketing name | Snapdragon G2 Gen 2 | Retroid, community |
| Qualcomm IDs | `chip_id SGP_LAMMA`, `msm-id 700 (0x2bc)`, machine `SG_CLIFFS7P`, DT `qcom,cliffs`, `qcom,cliffsp` | socinfo, device tree |
| Family | **cliffs7 / "Lamma" = SM7675 (Snapdragon 7+ Gen 3)**, sibling of SM8635 (8s Gen 3, "Palawan"/cliffs). Boot firmware variant `SocPalawanLAA` | socinfo `images` |
| Android platform name | `pineapple` (the SM8650 BSP the cliffs family is built from) | getprop |

### CPU

| Cluster | Cores | Max | OPPs (MHz) | Idle states |
|---|---|---|---|---|
| policy0 (silver) | 3x Cortex-A520 (cpu0-2) | 1.90 GHz | 365 … 1901, 14 steps | WFI, C3 (1.15 ms), cluster (1.3 ms) |
| policy3 (gold) | 4x Cortex-A720 (cpu3-6) | 2.61 GHz | 480 … 2611, 18 steps | WFI, C3 (1.5 ms), cluster (1.6 ms) |
| policy7 (prime) | 1x Cortex-X4 (cpu7) | 2.80 GHz | 480 … 2803, 16 steps | WFI, C3 (1.65 ms), cluster (1.85 ms) |

`/proc/cpuinfo` lists NEON with i8mm, bf16, dotprod, sha3/sm4, BTI and PAC; it lists no SVE/SVE2, so the Android
kernel doesn't expose it (whether mainline can is an open question; don't build for it).
Clocks are driven by `qcom-cpufreq-hw` (firmware OPP tables), which mainline supports. 4 KB pages in the Android
kernel; Banana should keep 4 KB (DraStic and some dynarecs assume it).

Compared with the RK3568's 4x A55 at ~2 GHz this is roughly 4–6x the single-thread speed, which changes Banana's
CPU budget: software rendering at 1080p becomes realistic, and SuperDrastic's governor, banana-perf's profiles and
the build flags all need redoing.

**Build flags: never `armv9-a` or `-mcpu=cortex-a720`/`cortex-x4`.** Those imply SVE/SVE2, which these cores don't
expose; the turnip-a22 project (below) built Mesa with `-march=armv9-a` and it died with `SIGILL` at device
enumeration. The flags that work, taken from the cores' own feature list:
`-march=armv8.6-a+crypto+crc+dotprod+fp16+i8mm+bf16`. Buildroot's target CPU must be chosen to match (a generic
ARMv8 target plus these `-march` flags, not a Cortex-A720 preset), for every package, emulators included.

### GPU

| | |
|---|---|
| Device tree | `qcom,adreno-gpu-gen7-11-0` (KGSL); sold as "Adreno A22" |
| Mainline / Mesa name | Adreno **735** class (a7xx, gen3), firmware `gen71100_sqe.fw`, `gen71100_gmu.bin`, `gen71100_zap.mbn` (all present in the RP G2's `/vendor/firmware`) |
| Clocks | 255, 353, 500, 633, 684, 736, 835, 900, 950 MHz |
| Linux stack | msm DRM + Mesa freedreno (GL/GLES) and Turnip (Vulkan); reported working on SM7675 with Mesa 26.3.1 |
| No LLVM | freedreno's ir3 compiler is Mesa's own, so Banana's "no LLVM on the handheld" rule holds |

**Chip ID `0x43030b00`.** Upstream Mesa 26.3.1's `src/freedreno/common/freedreno_devices.py` lists
`GPUId(chip_id=0xffff43030B00, name="FD735")` (any speed bin), with `a7xx_base` + `a7xx_gen2` properties, beside
`Adreno X1-45` and another 735 variant. So stock Mesa ≥ 26.3.1 recognizes this GPU with no patches; Banana's
`mesa3d-freedreno` can pin 26.3.1 (older releases not checked). A community Android Turnip build for this chip
("turnip-a22-26.3.1.adpkg", Mesa 26.3.1, KGSL backend, bionic) confirms the same version works on Android; the binary
itself can't be used on Banana (Android libc, `/dev/kgsl` instead of mainline's `msm` DRM).

**What the turnip-a22 project measured on this GPU** ([marlupatrocinio/turnip-a22](https://github.com/marlupatrocinio/turnip-a22),
Mesa 26.3.1 for Android on the RP G2; its docs are KGSL-based, but the GPU facts and the Turnip fixes hold on Linux):

| Finding | What it means for Banana |
|---|---|
| GMEM 1.5 MiB, UBWC 4.0, `highest_bank_bit` 16, measured from KGSL; they match Mesa's FD735 profile exactly | Use Mesa's profile as is; no invented tuning |
| Patch `0004`: on A7XX, Turnip writes render-backend registers (0x8e00–0x8eff, `RB_CCU_CNTL`) from the BV (binning) thread, which the hardware rejects. ~2,000 `CP: AHB bus error` interrupts per benchmark run, 0 with the patch. Still unfixed in Mesa `main` (2026-11) | It's in Turnip's command stream, not KGSL: **carry `0004` in Banana's Mesa package** (and check the msm kernel log for the same AHB errors without it) |
| Forced tiled rendering (`TU_DEBUG=gmem`, `TU_AUTOTUNE_ALGO=prefer_gmem`) corrupts BOTW; the default autotuner and `TU_DEBUG=sysmem` are correct. Root cause unknown | Never force GMEM. Let Banana's launchers set `TU_DEBUG=sysmem` per game or per system as an escape hatch (environment variables on Linux, instead of Android's `debug.mesa.*` properties) |
| Patch `0001` (name only, "Adreno (TM) 22") | Optional, cosmetic |
| Patches `0002`, `0003` (Windows build host), `0010` (Android UBWC buffers) | Not needed: Buildroot builds on Linux, no Android buffers |
| Mesa 27-devel: ~4 % faster on average but far more frames over 33 ms (25 % vs 1.5 %); BOTW 7 % slower | Pin 26.3.1 until 27.0 is released and re-measured |
| Mesa refuses LTO; PGO gave no measurable gain | Build Mesa `-O3` without LTO |
| BOTW on Eden: ~29 fps at its 30 fps cap, CPU-bound (GPU ~62 % busy); GPU throttles to ~910 MHz at 77–87 °C | A realistic Switch expectation; GPU profiles in `banana-perf` should leave the GPU governor room, and the target's cooling matters |
| Turnip: Vulkan 1.4, 128-wide subgroups (stock: 1.3, 64) | Same driver on Linux |
| `a22bench` / `a22test` probes, a dEQP runner, a frame-time capture method (warm-up, same clock, p95 not averages) | Reusable to compare Linux against Android on the same chip; the probes need their KGSL/Android HAL parts swapped for the Vulkan loader on Linux |

Note: its `HARDWARE_TELEMETRY.md` lists 4x A520 + 3x A720. `/proc/cpuinfo` on the same unit shows **3x A520
(cpu0-2) + 4x A720 (cpu3-6)** + 1x X4, matching the three cpufreq policies (0, 3, 7).

**The kernel side is not upstream.** Mesa knows this GPU; mainline Linux doesn't: the msm driver's GPU catalog
(`drivers/gpu/drm/msm/adreno/a6xx_catalog.c`, checked at v7.3) has a7xx entries for 0x07000200/0x07000400 (A702),
0x07030001 (A730), 0x43020100 (A725-class), 0x43050a01 (A740), 0x43050c01 and others, but **no 0x43030b00**. The SM7675
ports carry an entry for it in their kernel delta (with its `gen71100` firmware names, hardware clock-gating and
protected-register lists); Banana's kernel must carry it too until it is upstreamed.

`gen71100_sqe.fw` and `_gmu.bin` are generic (they are in linux-firmware for this generation); **the zap shader
(`*_zap.mbn`) is signed per OEM**, so it must come from the target device's own firmware.

### Display engine

Qualcomm DPU/SDE (`qcom,sde-kms` in the Android tree; mainline `msm` DPU + DSI). Two DSI PHYs and controllers
(dual DSI possible), DisplayPort (over USB-C, `card0-DP-1`), DSC and UBWC. The u880 port runs it at 60/90/144 Hz.
**The panel itself is board-specific**: each target panel needs its own DSI driver (init sequence and timings from
the vendor's device tree).

### Memory and storage

- RAM: 8 GB on the RP G2 (amount is board-dependent; the DDR type wasn't readable without root).
- UFS 4.0 host (`1d84000.ufshc`; RP G2 has an SK hynix `HN8T05DEHKX073`), boot device for ABL.
- One SD host (`8804000.sdhci`): microSD, if the board wires it.
- USB: one DWC3 controller (`a600000`) with QMP combo PHY: USB 3 and DisplayPort alt mode.
- PCIe0 present (unused on the RP G2).

### Subsystems (remote processors)

| Processor | Firmware | Role | Needed for |
|---|---|---|---|
| ADSP | `adsp2.mdt` (Android names) | Audio DSP, **and battery/charger via PMIC GLINK** | Sound, battery level, charging, USB-C role |
| WPSS | `qca6750/wpss.mdt` | Wi-Fi processor | Wi-Fi |
| CDSP | (present, Hexagon NPU) | Compute | Nothing Banana needs |
| MSS | node present | Modem (unused on a G-series part) | Nothing |

All need board-signed firmware from the target device, plus the Qualcomm userland: `qrtr`, `pd-mapper`,
`tqftpserv`, `rmtfs`. Without the ADSP there is **no battery reading and no sound**, so it's on the critical path.

### Wi-Fi and Bluetooth

The SoC's WPSS pairs with the **WCN6750** companion (`qcom,wcn6750`, Bluetooth `qcom,wcn6750-bt` over a QUP UART).
Mainline: ath11k (AHB, WCN6750) and `hci_uart` with btqca. WCN6750 is the reference pairing for this chip, so the
target very likely has it too, but that is a board choice to confirm.

### Audio

LPASS with the codec macros (`lpass-cdc` RX/TX/VA macros, SoundWire masters), LPI pinctrl, AudioReach on the ADSP.
Mainline needs an AudioReach topology file and ALSA UCM per board. The codecs and amps are board parts (RP G2:
WCD937x for the jack, WCD939x over I2C, two AW883xx amps). Banana's "no sound server" model can stay, but bananad's
routing moves from RK817 mixer names to UCM verbs.

### Power management (PMICs)

The PMIC set is Qualcomm's reference platform set, usually carried over by OEMs as-is:
`pmk8550` (power key, RTC), `pm7550ba` (main), `pm8550vs`, `pm8550ve`, `pmr735a`, `pmxr2230` (battery current
limiting), `pm8010` x2 (cameras), `pmg1110`. Charging and fuel gauge go through the ADSP (PMIC GLINK).
Power key and volume-down (`resin`) come from `pmk8550`.

Sleep: mainline reaches **s2idle only** on this family so far (no deep SoC states). Banana's sleep flow
(`deep` in `mem_sleep`, TF-A powering the SoC down) must become an s2idle flow; battery drain asleep will be higher
than on Android.

### Thermal

Per-core sensors (`cpu-0-*`, `cpu-1-*`, `cpu-2-*`), `cpuss`, NSP, GPU and DDR zones, three tsens controllers.
Mainline needs cooling maps in the device tree; the u880 port adds a thermal-guard daemon. A fan is a board part.

### Video codecs (Iris)

Decode AV1, HEVC, VP9, AVC; encode HEVC, AVC (`c2.qti.*`). Mainline driver: `qcom-iris`. Only useful to Banana for a
video player app.

### Boot chain (generic Qualcomm, observed on the RP G2)

XBL → UEFI (`uefi_a/b`) → ABL, Qualcomm's edk2 LinuxLoader (`fastboot getvar kernel` = `uefi`). It boots Android
boot images (header v3/v4 with `vendor_boot`, DTBs plus `dtbo` overlays) from A/B slots. ABL wants a DTB that keeps
the stock SoC's structure (the u880 port's finding). Gunyah hypervisor runs underneath; mainline boots under it.
What varies per device: **whether the OEM lets the bootloader unlock**, whether `fastboot boot` (RAM boot) is
allowed, and slot state. On the RP G2: unlocked, critical partitions unlocked, slot a marked unbootable, RAM boot
untested; full table in `soc-reference-rpg2/getvar-all.txt`.

No public EDL (firehose) programmer is known for this chip: **a bad write to `xbl`/`abl` is not recoverable**.

## 4. Board layer: the checklist for the target device

To be answered the day the target device (or its firmware) is available. Each answer picks the matching work
item in section 6.

| Question | Why it matters | How to find out |
|---|---|---|
| Does the bootloader unlock? RAM boot? | Without unlock there is no port | `fastboot getvar all`, `fastboot flashing unlock` policy, OEM docs |
| How many screens, resolution, DSI or eDP, video or command mode, panel name | Panel drivers; one-screen vs two-screen UI | `dumpsys display`, `/sys/class/drm`, dmesg `dsi_panel` lines |
| Touchscreen chip and bus | Touch driver | `getevent -pl`, input sysfs |
| How the controls are read: GPIO/ADC, an MCU over UART/I2C, USB HID | Input driver (`rsinput`-like or new) | `getevent`, logcat while pressing keys, input sysfs paths |
| Lid or hall sensor | bananad's lid logic stays or goes | `getevent` (`SW_LID`) |
| Audio codec(s) and amps | AudioReach topology, UCM, amp drivers | `/sys/bus/i2c/devices/*/name`, `/proc/asound`, modules |
| Wi-Fi/BT chip (WCN6750 expected) | ath11k or other | getprop, modules |
| Battery capacity, charger, USB-C PD | PMIC GLINK config | `/sys/class/power_supply` |
| Fan, LEDs, rumble, other extras | Small drivers | I2C list, modules |
| Storage: UFS size, microSD slot | Install target (SD vs UFS) | `/proc/partitions`, dmesg |
| Firmware set (zap shader, ADSP, WPSS) | Extracted at first boot | `/vendor/firmware`, `/vendor/firmware_mnt/image` |
| Live device tree | The base for the target's DTS | `adb shell tar -C /sys/firmware/devicetree/base` (no root needed, as done here) |

Every row except unlock can be answered from a stock Android over plain ADB, as was done on the RP G2 today.

## 5. Who has already done chip work

- **Mainline on the same die.** [revolverXD/u880-mainline](https://github.com/revolverXD/u880-mainline) (Alldocube
  iPlay 70 mini Ultra, SM7675): Linux 7.4-rc4 plus an out-of-tree delta (~220 files), booted by ABL. Reports CPU
  frequency, thermals, DPU/DSI/DSC, freedreno/Turnip (Mesa 26.3.1, A735), ath11k on WCN6750, AW88261 amps, UFS,
  microSD, USB-C with DP, PMIC GLINK battery working; s2idle only. GPL-2.0. Built on the MIT senemos-uke series
  (Xiaomi Pad 7, SM8635; also [yym108/xiaomi-pad-7-pro-mainline-linux](https://github.com/yym108/xiaomi-pad-7-pro-mainline-linux)).
  **This is the chip-layer starting point.**
- **Retroid's Linux tree.** [RetroidPocket/linux](https://github.com/RetroidPocket/linux) `retroidpocket/v7.3` (for
  QCS8550 and Eliza devices): `rsinput` UART gamepad driver, HTR3212 lights, AudioReach topology and UCM repos. Not
  this chip, but a model for handheld-specific board pieces.
- **ROCKNIX** ships SM8250, SM8550 and SM8650 images: its Qualcomm userland (qrtr, pd-mapper, rmtfs, tqftpserv,
  firmware extraction, UCM) and handheld conventions are the model for Banana's Qualcomm packaging. AYN's QCS8550
  device trees are going upstream ([patch series](https://patchew.org/linux/20260430-ayn-qcs8550-v6-0-06a7e7b54aaa@gmail.com/)).
- **SM7675/SM8635 upstream:** not upstream yet; community only
  ([Nura wiki](https://wiki.nura.eco/wiki/Qualcomm_Snapdragon_8s_Gen_3/7+_Gen_3_(SM8635/SM7675))).

## 5b. Decisions so far (2026-12-08)

- **The target has two screens.** Banana's UI, Settings, Files and the DS emulators are already built for two
  screens, so the one-screen redesign is off the table. What remains: both panels on the DPU's two DSI
  controllers (the chip has two DSI controllers and PHYs, as the RP G2's device tree shows), and banana-ui at the
  panels' real resolution (likely above 640x480: integer scaling of the 640x480 layout, or the layouts redone).
- **Banana lives on the SD card; Android stays on the internal storage, untouched.**

### How an SD-card Banana boots on a Qualcomm chip

The boot ROM, XBL and ABL only read the internal UFS, and ABL boots Android boot images from a UFS `boot` slot.
Unlike the RK3568, nothing can boot straight off the SD card. So something small must live on the UFS, and
everything else on the card. Three ways, safest first:

| Option | What goes on the UFS | Switching OS | Risk | Notes |
|---|---|---|---|---|
| 1. Inactive boot slot | Banana's kernel + a tiny initramfs in `boot_a` (and `vendor_boot_a`/`dtbo_a` if ABL needs them); root squashfs and data on the SD card | Set the active slot (`fastboot set_active`, or a small Android app / Banana's Settings writing the slot metadata in `misc`) and reboot | Low: `abl`/`xbl` untouched | An Android OTA may overwrite slot a: Banana's boot image then has to be written again. Slot a's firmware partitions (`abl_a`, `modem_a`...) also boot with it, so they must be a working set |
| 2. Stub + kexec | Same as 1, but the stub's initramfs finds the card and `kexec`s the real kernel from it | Same as 1 | Low | Kernel updates stay on the card, so Banana's current A/B update logic is unchanged; kexec under Gunyah is untested |
| 3. Custom ABL | A replacement ABL that boots the card's image when a Banana card is in and Android otherwise | Insert or remove the card | **High**: a bad `abl` with no EDL programmer is a brick | Best experience (ROCKNIX does this on some Snapdragon handhelds; OpenABL claims support for this chip, unverified) |

Recommendation: **start with option 1** (or 2, if kexec works), which never touches the boot chain. Consider option 3
only once a custom ABL is proven on this chip by others, and with full backups.

Either way, Banana's card layout barely changes: the squashfs root A/B and the exFAT `BANANA` data partition stay on
the card. The FAT boot partition and U-Boot go away (option 1) or the FAT partition keeps the kernels the stub loads
(option 2).

## 6. Plan

### Phase A — chip layer, can start now (no target device needed)

1. **Kernel base.** Take the u880 / senemos-uke delta onto a pinned mainline (7.4 or the next LTS when it lands),
   as `buildroot/board/<soc>/` in the style of `board/rgds` (pinned upstream, patches in order, one sync script).
   Trim the config the way `linux-banana.fragment` trims ROCKNIX's.
2. **SoC device tree.** A `sm7675-g2.dtsi`-style SoC include built from u880's DTS, checked node by node against
   `soc-reference-rpg2/rpg2-live.dts` (same die: interconnects, GDSCs, QUP wrappers, LPASS, remoteprocs, thermal).
3. **Boot image packaging.** Replace genimage's U-Boot layout with an Android boot image (mkbootimg header v4,
   kernel + DTB + a tiny initramfs that mounts the squashfs root from SD or UFS). Rewrite `update apply` for
   `boot_a`/`boot_b` slot switching (A/B metadata in `misc`) or for a chainloader on the SD card.
4. **Mesa.** A `mesa3d-freedreno` package beside `mesa3d-panfrost` (freedreno + Turnip, GBM, EGL, no LLVM):
   Mesa 26.3.1 with turnip-a22's patch `0004`, `-O3`, no LTO, the `armv8.6-a` flags above. On the kernel side, the
   msm GPU catalog entry for `0x43030b00` (section 3, GPU).
5. **Qualcomm userland packages.** `qrtr`, `pd-mapper`, `tqftpserv`, `rmtfs`, and a first-boot firmware extractor
   that copies the device's own signed firmware (ADSP, WPSS, GPU zap, Wi-Fi board data) to the data partition; the
   image never carries it.
6. **Banana userland, chip-side.** `banana-perf` profiles for three clusters and the GPU's devfreq; bananad's sleep
   path for s2idle; build flags for the new CPU; emulator cores that are now worth adding (N64 at higher res, PSP,
   Dreamcast, PS2-class experiments with Turnip).
7. **UI scaling.** banana-ui at 1080p: measure the software renderer at 1920x1080 on the RP G2 (it can run
   headless and on KMS under Linux once Phase B boots), decide whether a GPU backend is needed.
8. **Two screens at the target's resolution.** The target has two screens (section 5b), so no one-screen mode:
   banana-ui needs its two-panel layout scaled to the target's panels, decided once their resolution is known.
9. **SD-card boot.** The boot-slot install (section 5b, option 1 or 2): a boot image for the UFS `boot_a` slot that
   mounts the root from the card, and a way to switch between Android and Banana.

### Phase B — prove the chip layer on the RP G2 (optional, but the fastest way to test Phase A)

The RP G2 is unlocked and on hand. Booting the Phase A kernel on it validates everything chip-level before the
target exists. Steps, safest first: try `fastboot boot` with the stock boot image (is RAM boot allowed?); then RAM
boot our kernel; only if RAM boot is refused, flash `boot_a` (slot a is already marked unbootable, so Android in
slot b is untouched) and never `abl`/`xbl`/`tz`. It needs a minimal RP G2 board DTS (its panel, its MCU via an
`rsinput`-like driver), which is throwaway work but small. Back up every partition first.

### Phase C — target board layer (once the device is in hand)

Answer the checklist in section 4, then: board DTS on top of the SoC dtsi, panel driver(s), input driver, audio
topology + UCM + amp drivers, extras (fan, LEDs), board defconfig `banana_<board>_defconfig`, the board's firmware
list for the extractor, a hardware section in `ARCHITECTURE.md`.

### Phase D — CI and release

A one-screen QEMU boot test (if needed), an image job per board, update packages for the new slot scheme.

## 7. Risks

1. **Bootloader unlock on the target.** If the target's OEM doesn't allow unlocking, nothing else matters. Check first.
2. **Bricking.** No public EDL programmer for this chip. Only `boot` slots get written; full backups first.
3. **Firmware licensing.** OEM-signed firmware (zap shader, ADSP, WPSS) can't be shipped; it must be extracted
   from each user's device.
4. **Out-of-tree kernel.** SM7675 isn't upstream; the delta has to be carried and rebased until it is.
5. **Sleep.** s2idle only: worse standby battery than Android.
6. **One screen.** If the target has one screen, Banana's two-screen identity needs a real UI redesign.

## 8. Open research items that need nothing flashed

- Test `fastboot boot` on the RP G2 with its stock boot image (needs the image: official OTA, or root).
- Diff u880's DTS against `rpg2-live.dts` to list what the SoC dtsi needs beyond u880.
- Check which mainline Mesa release first lists gen7-11-0 / A735 by chip ID, to pin Banana's Mesa version.
- Read OpenABL's claims for this chip ([OpenHandheldCollective/OpenABL](https://github.com/OpenHandheldCollective/OpenABL)).
- Identify the target device and its OEM's bootloader policy.

## Sources

- [revolverXD/u880-mainline](https://github.com/revolverXD/u880-mainline)
- [yym108/xiaomi-pad-7-pro-mainline-linux](https://github.com/yym108/xiaomi-pad-7-pro-mainline-linux)
- [Nura Wiki: SM8635/SM7675](https://wiki.nura.eco/wiki/Qualcomm_Snapdragon_8s_Gen_3/7+_Gen_3_(SM8635/SM7675))
- [Retroid's Linux tree (Cart & Pixel)](https://cartandpixel.com/news/retroid-linux-kernel-pocket-6-nova-duo/)
- [Retroid mainline announcement (Retro Handhelds)](https://retrohandhelds.gg/retroid-announces-mainline-linux-support-for-a-few-of-its-latest-handhelds/)
- [armada-os/armada#238](https://github.com/armada-os/armada/issues/238)
- [ROCKNIX 20260701 release](https://newreleases.io/project/github/ROCKNIX/distribution/release/20260701)
- [AYN QCS8550 DTS series](https://patchew.org/linux/20260430-ayn-qcs8550-v6-0-06a7e7b54aaa@gmail.com/)
