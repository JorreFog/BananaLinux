# stress-c64 calibration

**Unvalidated**: the owner has no C64 games on the handhelds (2026-11-28) and no freely licensed C64 game has been run
against it yet. The scenes are modelled on documented hardware use (VIC-II raster splits and sprite multiplexing, SID
$D418 digis, KERNAL loads with true drive emulation), labelled synthetic until checked.

| Date | Device | Build | Scene | Result |
|---|---|---|---|---|
| 2026-11-28 | RG DS Plus, BananaOS 0.5.4 | VICE x64sc 3.10 (libretro 5ebe7d3), BananaFront a23fad9 | all | stock: 27.3 fps of 50, 21.4 ms/frame, 108 sound breaks/10 s (reSID resampling, 60 Hz panel) |
| 2026-11-28 | RG DS Plus | + reSID fast, panel at 50.136 Hz (BananaFront c64/match-rate) | all | 50.13 fps, 11.8-13.0 ms/frame, 0 repeats, 0 late, 0 breaks over a full loop |

Next check: a freely licensed C64 game (e.g. from a csdb.dk compo release whose authors allow it) run once on the
Plus, its ms/frame against the table above.
