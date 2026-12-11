# The RG DS's right stick in Pocket Native and BananaOS (investigation, 2026-12-07)

A report says the right analog stick does not work in Pocket Native. The first diagnosis was wrong: it
treated both boards as having one stick. The original RG DS has **two** physical sticks; the RG DS Plus has
**one**. Both expose the same Linux input identifiers, and on the Plus the unused ADC channels are reported
as `ABS_RX` and `ABS_RY`, so a pad-only check cannot tell the two handhelds apart. The first submitted fix
gated on those identifiers and would have disabled the original's real right stick.

The correction is board-specific detection: the Plus's right axes are ignored; the RG DS's right stick is
mapped; an unknown board keeps the right axes enabled so a real stick is not lost. BananaOS's PortMaster
workaround had the same wrong premise and stripped the original's right stick; the BananaOS fix in this branch
makes the mapping board-aware and restores RetroArch's right-stick bind on the original.

**Status: the BananaOS mapping fix is prepared in this branch and needs community hardware testing on both
models. The Pocket Native fix remains local and unsubmitted: Pocket Native PR #132 was manually closed; do not
reopen it, comment on it, or create a replacement PR. Hardware validation on both models is still pending.**

## 0. Evidence levels

This investigation separates the sources of its claims because the first version did not:

- **Verified from source:** both device trees' `model` and `compatible`, the shared `joypad-name`,
  `joypad-vendor` and `joypad-product` values, the four ADC channels and the driver's axis mapping; the
  BananaOS menu and PortMaster behaviour; the Pocket Native axis mapping.
- **Hardware-owner statement:** the original RG DS has two analog sticks and the RG DS Plus has one. This is
  the authority for the physical fitment; it was not measured in this investigation.
- **Prior evidence, not repeated here:** the Plus's empty axes drifting at about -300/+270 of 1800, moving
  with the left stick and with noise. Those readings came from earlier work and are the reason the drift was
  reported; they are not new measurements.
- **Hypothesis:** the Plus's `ABS_RX`/`ABS_RY` are the only axes that cause the reported cursor and tilt
  movement, and masking only them on the Plus is sufficient. This needs hardware validation.
- **Local test result:** the Pocket Native input tests pass with the proposed change, and the stated fault
  injections fail as expected. Tests validate the code's logic against its premises, not the premise that a
  physical stick is or is not fitted.

## 1. What the hardware and kernel provide

The two boards share a controller, but not their sticks:

| | RG DS | RG DS Plus |
|---|---|---|
| Physical sticks | Two (hardware-owner statement) | One (hardware-owner statement) |
| `model` (DTS:14) | `Anbernic RG DS` | `Anbernic RG DS Plus` |
| `compatible` (DTS:16) | `anbernic,rg-ds`, `rockchip,rk3568` | `anbernic,rg-ds-plus`, `rockchip,rk3568` |
| `banana.board=` (universal image) | `rgds` | `rgds-plus` |
| `joypad-name` (DTS:58 / 59) | `retrogame_joypad` | `retrogame_joypad` |
| `joypad-product` (DTS:59 / 60) | `0x1101` | `0x1101` |
| `joypad-vendor` (DTS:61 / 62) | `0x484B` | `0x484B` |

The identifiers are identical because both device trees copied the same joypad node; they do not identify
the model. The board identity is in the root node's `compatible` and `model`, and BananaOS's universal image
also puts `banana.board=` on the kernel command line
([`post-image.sh:21-23`](../../buildroot/board/rgds/post-image.sh)). The root-node values are verified from
the device trees; the command-line value is verified from that script.

The device trees do **not** say how many sticks are fitted; they define four ADC channels and the driver's
mapping. Both boards use `amux-count = <4>` and `amux-channel-mapping = <1 0 2 3>`
([`rk3568-anbernic-rg-ds.dts:75-76`](../../buildroot/board/rgds/dts/rk3568-anbernic-rg-ds.dts), and the Plus
variant at `:76-77`). The driver turns those into `ABS_RY`, `ABS_RX`, `ABS_Y` and `ABS_X`
([`rocknix-singleadc-joypad.c:319-325`](../../buildroot/board/rgds/kernel/rocknix-singleadc-joypad.c)).
The hardware owner says all four channels carry the original's two sticks, while the Plus's two channels
that become `ABS_RX` and `ABS_RY` are unpopulated. The driver still gives the Plus's empty channels input
codes ([`rocknix-singleadc-joypad.c:872-891`](../../buildroot/board/rgds/kernel/rocknix-singleadc-joypad.c)).

The driver's runtime calibration ([`rocknix-singleadc-joypad.c:43-50`][driver-cal]) learns each axis's
endpoints while it is used and normalises to the absinfo range. It has no per-unit store, so it relearns
after every boot. On a Plus, earlier measurements put the empty axes at about -300/+270 of 1800, moving with
the real stick; the port script also records that they swing when the left stick goes diagonally. On the
RG DS those axes are the right stick's real travel, per the hardware owner.

Because empty ADC inputs still have a full absinfo range, the axes alone cannot distinguish a real stick
from an unpopulated channel. Only the board identity can.

## 2. What BananaOS already does

- The menu masks every axis but `ABS_X` and `ABS_Y`, so no right axis wakes the menu on either model:
  [`ui/src/input.cpp:114-126`](../../ui/src/input.cpp). That is a menu policy, not a statement that the
  original has no right stick; games still read the evdev device directly.
- PortMaster's BananaOS module used to remove `rightx`/`righty` from the pad's controller database line on both
  models, so its menu did not scroll by itself and ports did not see a right-stick direction, from #337 and
  #344 ([`mod_BananaOS.txt:17-36`][mod]). On the Plus that matches the one-stick hardware. On the original it
  removed a legitimate control. The module now asks [`board`][board]: a Plus loses the axes, the original keeps
  them, and an unknown board keeps them too. `board` reads `/etc/banana/board` on a one-board image and the device
  tree's `model` on a universal one (with `banana.board=` on the command line as a fallback); `BANANA_BOARD`
  overrides it in the tests and in update(1).
- The RetroArch pad profile used to leave the right axes unbound on both models, both to keep the Plus's empty
  channels quiet and to keep N64's C buttons on R2 + A/B/X/Y. The profile now binds `ABS_RX`/`ABS_RY`, and
  `run-retroarch` selects a generated one-stick copy for the Plus and for N64 on either board
  ([`retrogame_joypad.cfg:1-8`](../../buildroot/package/retroarch/retrogame_joypad.cfg),
  [`run-retroarch:74-87`](../../system/rootfs/usr/libexec/banana/run-retroarch)).

None of these is a fix for an app that maps the kernel's axes itself. The Apple-to-apple check is the app's
own input path, not an emulator's controller profile.

## 3. What Pocket Native did, and the local proposal

`read_pad` in `frontend/src/input.rs` maps the pad's absolute axes by position:

- `ABS_X`/`ABS_Y` to axes 0/1 (the left stick);
- `ABS_RX`/`ABS_RY` to axes 3/4 (the right stick) on every RK3566 pad that reports them.

The rest of the frontend treats 3/4 as a real right stick:

- the touch cursor (`frontend/src/lib.rs:566`),
- L2 tilt (`frontend/src/lib.rs:507-508`),
- the C-stick input for New 3DS titles (`frontend/src/lib.rs:555`).

The first version submitted as PR #132 recognised the shared pad identifiers and applied the Plus's
one-stick rule to both boards. That fixed the Plus's drift but removed the original's right-stick input,
including the touch cursor, tilt and C-stick. The PR was manually closed and must not be reopened,
commented on, or replaced.

The local, unsubmitted proposal:

- `rg_ds_pad` recognises the shared pad by name, vendor `484b` and product `1101`;
- `rg_ds_board_from` reads the board directly from a device tree's `compatible` and `model`, falling back
  to BananaOS's `banana.board=` command line. A Plus from any source wins; an Original is returned only when
  a source names one; an unknown tree returns `None` so the caller can preserve the right axes;
- `one_stick_pad` requires both the RG DS pad and a detected Plus, so the original and all other RK3566
  pads keep their right stick;
- `rk3566_axes(true)` maps only axes 0/1 for the Plus, while `rk3566_right_axes` refuses `ABS_RX`/`ABS_RY`
  only for that board. Unknown boards keep the right axes mapped, which is the safe failure for the model
  with a real stick.

A Plus whose device tree is unreadable would still report drift; the warning names that case. That is a
known limitation of this proposal and a reason to validate the detection source on both models. The known
reliable sources are the device tree and `banana.board`; the pad identifiers are not.

The right-stick setting still offers "Touch cursor" and "C-stick" (`frontend/src/settings.rs:135`,
`frontend/src/menu.rs:411`). On the RG DS those choices are expected to work; on the Plus choosing C-stick
turns L2/R2 into ZL/ZR and disables the touch cursor, but cannot produce a C-stick direction. Hiding the
setting on one-stick hardware would be a separate UI change.

## 4. Tests

Local result on 2026-12-07: `cargo test -p pocket-native --lib input::tests` passed, 18 tests. The tests
cover:

- both models sharing one set of pad identifiers, so the pad check cannot be the model check;
- `rg_ds_board_from` with each model's `compatible` and `model`, a Plus tree that also lists the generic
  `anbernic,rg-ds`, and the `banana.board` command line for both models;
- an unknown board, which must keep `ABS_RX`/`ABS_RY` mapped;
- `one_stick_pad` for a Plus, an original and an unknown board, and the same path with the board detected
  from the identity sources;
- truncated `compatible` files, invalid bytes, conflicting sources and an unknown `banana.board` value;
- `rk3566_axes` and `rk3566_right_axes` for both models, plus another RK3566 board and missing ranges.

Fault injection was run, then the mutation reverted: making `one_stick_pad` depend on `rg_ds_pad` alone (the
first version's defect) fails the original-board tests; returning `RgDsBoard::Plus` for a compatible that asks
for the original fails the original, unknown and malformed-source tests. Both are checked by deleting the
guard, not only by the passing suite.

These results do not confirm the physical stick count or the drift. They only show that the proposed code
implements the stated board split and preserves input on the model that has it. A test suite built on the
wrong hardware premise passed before; a green run is not hardware validation.

## 5. Issues and PRs checked

- Pocket Native #110 (closed) is the left stick failing to reach full range under InputPlumber. Different
  defect: it is about scale, not a missing stick.
- Pocket Native #31 (merged) maps the RK3566 right stick to `ABS_RX`/`ABS_RY`. That is right for the RG353,
  RG503 and the original RG DS; it is also what let the Plus's empty axes become a right stick.
- Pocket Native #99 (open) reports inconsistent Circle Pad input on the RG DS Plus. It is about the left
  stick's response, not a right stick.
- BananaOS #337 and #344 are PortMaster reading the empty axes as a right stick. The `mod_BananaOS.txt`
  workaround is from those reports and, as written, also affected the original. The BananaOS fix in this
  branch is the correction; no open BananaOS PR covered it when the branch was prepared.
- Pocket Native PR #132 was manually closed. It is not an active PR; do not reopen, comment on, or replace
  it. Its earlier one-stick-for-both version is the failed investigation recorded below.

## 6. Other emulators

- **BananaOS menu**: reads only the left stick, so no right axis moves it on either model.
- **PortMaster ports**: the shared BananaOS module used to strip the axes from the controller database on both
  models. It now strips them only on a Plus; the original keeps its real right stick, and an unknown board
  keeps it. This is a BananaOS change, separate from the local Pocket Native proposal.
- **RetroArch**: the original's profile now binds `ABS_RX`/`ABS_RY`; the Plus and N64 use the generated
  one-stick copy. A core with a right-stick input (for example an N64 core other than mupen64plus-next with
  its C buttons) therefore sees the original's real stick, while the Plus's empty axes stay unbound.
- **Game & Watch and PokeDaisy launchers**: both export a pad mapping with `rightx`/`righty` on either model
  ([`run-gw:57`](../../system/rootfs/usr/libexec/banana/run-gw),
  [`run-pokedaisy:23`](../../system/rootfs/usr/libexec/banana/run-pokedaisy)). They are unchanged here: there
  is no evidence yet that the Plus's empty axes affect either program, and removing a real stick from the
  original to test that would repeat the original mistake. They need their own hardware check.
- **BananaDS and SuperDrastic**: the DS has no right stick, so their input paths do not use one. Not tested
  on hardware here.

## 7. Hardware validation still needed

No RG DS or RG DS Plus hardware was used for this investigation. On each device, or with the owner's direct
confirmation where a step cannot be run:

1. RG DS Plus: move the left stick; the touch cursor must stay put, and L2 alone must not tilt. Confirm the
   log says the Plus's empty right axes are ignored, and that no right-stick direction is produced.
2. RG DS: move the right stick; the touch cursor and L2-held tilt must respond, and the C-stick setting must
   produce a direction. Confirm the log says the right stick is on `ABS_RX` and `ABS_RY`. The right stick
   must not be masked by this proposal.
3. Check the detected board on each device: `compatible` and `model` from
   `/proc/device-tree` (or `/sys/firmware/devicetree/base`), and the `banana.board` command-line value.
   Confirm the proposal logs the same model as the physical hardware.
4. RG353/RG503 or another RK3566 pad with a real right stick: axes 3/4 still map and the C-stick/touch-cursor
   settings still work.
5. Check the right-stick setting's help text on the Plus: it still promises a C-stick the board cannot
   produce. This is a UI issue, not an input-routing bug.
6. BananaOS RG DS: in a PortMaster port and in RetroArch with a core that uses a right stick, move the right
   stick and confirm the input arrives. Confirm PortMaster's generated database line still has
   `rightx`/`righty` and that `/data/retroarch/retroarch.cfg` has `joypad_autoconfig_dir` set to
   `/usr/share/libretro/autoconfig`.
7. BananaOS Plus: confirm PortMaster's generated line has no `rightx`/`righty`, that PortMaster's menu and
   ports do not move by themselves, and that `joypad_autoconfig_dir` is
   `/usr/share/libretro/autoconfig-one-stick`.
8. BananaOS N64 on either model: confirm C buttons are still R2 + A/B/X/Y and the right stick does not move
   them (the one-stick profile is selected for N64 on both boards).

## 8. Calibration: what is feasible later

The kernel already does automatic endpoint calibration for sticks; a future manual calibration feature would
not start from zero, but it cannot be done in Pocket Native alone:

- **Persistence**: there is no per-unit calibration store. `/data/banana` is the writable place (the root is
  a read-only squashfs); a boot service would seed the driver before the pad is used.
- **Kernel interface**: the driver has no sysfs/ioctl for setting endpoints. A real manual calibration needs
  a small driver interface (or a documented module parameter set at load) for centre, min/max and perhaps
  deadzone. A userland evdev remapper would add latency and would have to grab the device, which conflicts
  with RetroArch/PortMaster.
- **UI**: a Settings entry (or a `banana-calibrate` helper) that asks for centre and full extents, verifies
  the range, writes the store, and offers reset. It must not rescale again what the kernel already
  normalises.
- **Scope**: the RG DS has two sticks to calibrate; the Plus has only the left one. The same UI could cover
  both with the right stick hidden on the Plus, using the board detection above. The Plus's empty channels
  must never become a calibration target.

This is feasible, but it is kernel work plus a UI and a boot-time store, not a Pocket Native setting. It is
not part of this local proposal.

## 9. Peelosophy

### Failed investigation: the RG DS right-stick diagnosis

This incident is recorded as a failed investigation, not a successful correction story.

1. A report said the right stick did not work in Pocket Native.
2. The first investigation inferred from the Plus's behaviour, the shared pad identifiers and existing
   BananaOS workarounds that **both** boards had one stick.
3. It tested that premise only against source code and a local test suite, then submitted Pocket Native
   PR #132 with a pad-only gate. The tests passed because they encoded the same wrong premise.
4. The hardware owner corrected the fact: the original RG DS has two sticks; only the Plus has one. The
   pad-only gate would have disabled a real control on the original.
5. The PR was manually closed. The corrected investigation and code remain local and are presented for
   review, not submitted.

What went wrong:

- **Source code was treated as hardware evidence.** The device tree and driver prove which axes the software
  can address, not which sticks are fitted.
- **One model was generalized to the other.** The Plus's empty channels were assumed to apply to the whole
  RG DS family, despite different `model` and `compatible` values in the trees.
- **An existing workaround was treated as proof.** PortMaster's mask for the Plus's phantom axes was read as
  evidence that the original also lacked a right stick, when it was evidence of a shared assumption.
- **The submission happened before the hardware fact was verified or the owner approved an upstream PR.**
  That created upstream noise and forced a closure.
- **A passing test concealed the bad premise.** The regression test asserted the one-stick assumption; it
  could not catch that the assumption itself was false.

### Lessons now applied

- **Ask the hardware owner before touching input fitment.** A stick, button, sensor or peripheral is a
  physical fact; source code cannot establish it. Ask when uncertain, and record who confirmed it.
- **Label evidence.** Separate verified facts, assumptions, hypotheses and test results. A green suite is a
  test result, not a hardware verification.
- **Never generalize across models.** The original RG DS has two analog sticks; the RG DS Plus has one. Test
  both, including the behaviour that must remain enabled on each.
- **Passing tests do not validate an incorrect underlying assumption.** Test the premise independently, or
  the suite only proves internal consistency.
- **Unknown must fail toward keeping legitimate input.** When the board cannot be read, preserve the right
  stick and warn; silently applying the one-stick rule disables a real control on the original.
- **Build-time identity is not boot-time identity.** A universal image's `/etc/banana/board` says `universal`;
  only the device tree's `model` says which board actually booted. Anything that changes behaviour by model must
  resolve that at runtime, with the build-time file as a fallback, not as the answer.
- **Containment had the same wrong scope.** BananaOS's PortMaster workaround stripped the original's right
  stick; it was evidence of the same wrong assumption, not proof that both boards are one-stick. The fix
  replaces it with board detection instead of citing it.
- **Correct shared workarounds, not only the new code.** A workaround copied between projects can carry the
  original mistake into each one; fixing one without the other leaves the same defect reachable.
- **Prepare upstream work locally.** No upstream PR, including a draft, without explicit approval. No
  reopening of human-closed items, and no replacement issue or PR to circumvent a closure.
- **Hardware still decides.** No amount of unit testing proves a stick was read; the final check is on both
  devices, with the original's right stick working and the Plus's phantom axes ignored.

[driver-cal]: ../../buildroot/board/rgds/kernel/rocknix-singleadc-joypad.c
[mod]: ../../system/rootfs/usr/share/banana/portmaster/mod_BananaOS.txt
[board]: ../../system/rootfs/usr/libexec/banana/board
