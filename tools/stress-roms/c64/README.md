# Commodore 64 stress program (stress-c64)

Own code (GPL-3.0-or-later), 6502 assembly for ca65 (cc65, user-local in ~/.local/opt/cc65). `python3 -I build.py`
-> `out/stress-c64.d64` (a 1541 disk: STRESS, the program, and DATA, 32 blocks the loads scene reads) +
`out/stress-c64.prg` + `out/stress-c64.phases.tsv`. `tables.inc` (SID note frequencies, sine) is written by build.py.

PAL, no input needed, fixed seed. One logic tick per frame (raster IRQ at line 250); the top line shows the scene, its
frame counter, lag frames and the scene's running hash; line 24 keeps each finished scene's hash (TITLE SHOOTER RASTER
DIGI BITMAP LOADS), so a build that draws or times anything differently shows other numbers. 6 scenes x 1250 frames
(~25 s), loop ~150 s, after ~10 s of autostart loading through the emulated drive.

| # | Scene | Models | What it makes the emulator do |
|---|---|---|---|
| 0 | title | title/menu screens | text with colour cycling, 8 sprites on sine paths, 3-voice SID tune with a filter sweep |
| 1 | shooter | Armalyte, Katakis, Delta (horizontal shooters) | $D016 smooth scroll with a coarse shift of 20 rows + colour RAM every 8 px (a frame-long spike), 24 sprites multiplexed in 3 raster bands, a status-bar split, music + noise effects |
| 2 | raster | demos, Turrican-style title bars | a colour change on every line of a 64-line band (badlines included), FLD bounce through $D011 |
| 3 | digi | Ghostbusters/Impossible Mission speech, drum samples | 4-bit samples into $D418 from CIA2 timer NMIs at ~7.8 kHz |
| 4 | bitmap | Elite, Mercenary (vector graphics) | multicolour bitmap, a rotating shape drawn and erased each frame (Bresenham), sprites |
| 5 | loads | every disk game between levels | KERNAL LOAD of a 32-block file from drive 8 every 4 s (true drive emulation: the 1541's CPU runs) while the IRQ plays music |

How to run it on a handheld: `~/bananaos-c64/c64run.sh` (BananaFront's stats every 10 s through the real menu
launcher). In VICE x64sc the cost per frame barely depends on the scene (the C64's every cycle is emulated whatever it
does): 11.8-13.0 ms on the RG DS Plus with reSID "fast", the loads and bitmap scenes highest.
