# The boot guard: a new system on trial

An update writes the other system slot, checks it, and makes it the next boot. If that system never reaches the
menu, Banana goes back to the one that was running before it. The same happens when Settings > Previous version
switches slots. This page is what happens, what it cannot do, and how to get a card back by hand.

## What happens

1. `update apply` writes the new root, kernel, device tree and `boot-confirm` to the other slot. Before it writes
   anything it refuses a package whose device tree isn't the one that slot's label in `extlinux.conf` names (a
   missing one stops U-Boot before `rcS`, where no guard runs), a label whose kernel, root or device tree isn't the
   slot's own, and a partition whose name isn't the slot's (`banana-root-<slot>`); a refused package leaves both
   slots as they were. It then writes `/boot/trial` (`<new slot> <slot it came from> 0`) and only after that changes
   `extlinux.conf`'s `DEFAULT`. A slot built without `boot-confirm` is not put on trial: builds from before this
   feature have no menu code to confirm their own boot. The first update made by an updater from before this
   feature copies no `boot-confirm` either, so that one new system starts without a trial; updates from a system
   with this guard onward do.
2. `rcS` mounts the boot partition read-only and runs `/usr/libexec/banana/boot-guard early`, before `/data`. If
   `/boot/trial` names the running slot, the guard adds one to its start count, syncs it, and starts
   `boot-guard wait` in the background. The first start's count is one. A trial that has already started twice
   without reaching the menu rolls back at the next start instead of waiting again. One missed start is allowed, so a
   power cut during the first boot does not undo a good update by itself.
3. `banana-ui` writes `/run/banana/boot-ok` as soon as the menu is up. `/run` is a tmpfs made fresh at every
   boot, so an old confirmation can never keep a broken system.
4. `boot-guard wait` checks for `boot-ok` once a second. If it is there, it removes `/boot/trial` and the system
   stays. If it is not there after 120 s, the guard writes `DEFAULT` back to the previous slot, removes the trial,
   writes `/boot/rolled-back`, notes it in `banana/logs/updates.log` when `/data` is up, and restarts.
5. `boot-guard progress` copies `/run/banana/boot-times` to `banana/logs/boot-progress.txt` every 2 s for up to
   3 minutes, or until the menu is up, so a boot that hangs leaves its last milestone on the card. The boot before
   is `boot-progress.1.txt`; the last reset's pstore records are named at the top.

The rollback uses only what is already on the card: the previous slot's kernel, device tree, its existing
`extlinux` label, and the previous slot keeps its own root. The running slot's kernel and root are never written.
`extlinux.conf` is written to a new file, checked for `DEFAULT`, the previous slot's `LABEL`, its
`LINUX /<slot>/Image`, its `FDT` (or `FDTDIR`) pointing at something on the card, and its `APPEND ...
root=PARTLABEL=banana-root-<slot>` (a label whose root is another slot's is refused), synced, and renamed over the
old one; a rename that cannot happen leaves the old file and a `rollback-failed` note. The trial file is written
the same way. This is what keeps an interrupted write from making the card unbootable.

## What it cannot recover

The guard runs in userspace, from `rcS`. Anything that fails before that line has no Banana code running and
cannot be caught:

- **U-Boot** not loading (bad bootloader write, card not readable, wrong DRAM init) or `extlinux.conf` already
  broken. U-Boot has no boot counter or fallback label in this build; there is nowhere to keep one (its environment
  is not stored).
- **The kernel not starting**, a kernel that panics before `rcS`, an incompatible or missing device tree, or a
  kernel that cannot mount its root. A missing `Image` for the trial slot is caught early by the updater and by
  the guard's rollback check; the updater also refuses a package whose device tree isn't the one the slot's
  `extlinux.conf` names, and the rollback checks the previous slot's. A device tree removed after the update, or
  a kernel that starts and dies before `rcS`, never reaches the guard, so nothing can choose the other slot.
- **A hang in `rcS` before the guard line**: mounting `/proc`, `/sys`, `/dev`, `/run`, finding the card's disk,
  mounting `/boot` itself, or the first-boot code. The guard is placed as early as it can write `/boot`, but it
  cannot run before its own interpreter, the shell, or the root filesystem are readable.
- **An unwritable boot partition**, a full card, or a FAT filesystem that refuses writes. The guard says so in
  `boot-progress.txt`/`boot-times` and tries to write `rollback-failed`, but cannot change the default; the card
  needs a computer. It also cannot repair a corrupted file it cannot read.
- **A power cut during the rollback.** The new `extlinux.conf` and the trial file are temp-file-and-rename with
  `sync`, so the old or new file is whole, never half. If the cut comes before the rename, the trial remains and
  the guard tries again next boot; if it comes after the default changed but before the trial was removed, the
  other slot is already running and the guard clears the stale trial. If the boot partition itself loses the
  rename, `rollback-failed` says what happened; only a computer can finish it.
- **A menu that is up but cannot draw or take input.** `boot-ok` is written when the menu starts, not when a frame
  is drawn or a button is read. A menu that starts and then freezes is treated as a successful boot.
- **Hardware or a dead card**, including the boot ROM not finding the card. No software on the card can recover
  that.

A watchdog in the hardware could reset a kernel that hangs early, but it cannot choose the other slot. Making
pre-`rcS` failures recoverable needs a bootloader that can count attempts and try another label, which this
U-Boot build does not do.

## Getting a card back by hand

Put the card in a computer. `BANANA-BOOT` holds `extlinux/extlinux.conf`; set `DEFAULT a` or `DEFAULT b` to the slot
to run and delete `trial` and `rollback-failed` after reading them. `BANANA` holds the logs. On the handheld, if
the menu comes up, Settings > System > Updates > Previous version switches slots; it puts the other slot on trial
when that slot has `boot-confirm`.

## Files

| File | What |
|---|---|
| `/boot/trial` | `<new slot> <previous slot> <starts>`, written by the updater and the guard |
| `/boot/rolled-back` | why and when the guard went back; left for the next boot and the logs |
| `/boot/rollback-failed` | why it could not go back; the trial is left in place |
| `/boot/<slot>/boot-confirm` | `1` when that slot's menu writes `boot-ok`; older slots have none |
| `/run/banana/boot-ok` | the menu's confirmation for this boot (tmpfs, gone at reset) |
| `banana/logs/boot-progress.txt` | this boot's milestones, copied every 2 s; `.1.txt` is the boot before |
| `banana/logs/updates.log` | an update, a switch and a rollback, one line each |

The scripts are `system/rootfs/usr/libexec/banana/boot-guard` and the `set_default` part of
`system/rootfs/usr/libexec/banana/update`; the boot's two calls are in `system/rootfs/etc/init.d/rcS`. The build
writes `boot-confirm` into the image and the update package (`buildroot/board/rgds/post-image.sh`). The tests are
`ui/tests/boot-guard.sh` (the guard alone, every branch and fault injection), `ui/tests/update-apply.sh` (an
update cut off at each step, a corrupt label, a missing or renamed device tree refused) and `tools/qemu-boot.sh`
(an update and a switch in QEMU, reading the card as U-Boot does).
