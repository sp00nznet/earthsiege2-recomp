# Roadmap

## Done

- Both programs lifted whole with 0 errors, each in its own host, with no
  commercial tools.
- The shell from the intro to Rock & Roll, and mission 1 in the sim: the
  terrain renderer, cockpit, HUD, scanner and map, the HERC under keyboard
  control.
- `--play` end to end with scripted input. The palette fault was the sim's
  own full-screen switch, which now goes to the presenter.
- The window: the shared presenter (scaling, borderless fullscreen, the
  settings menu, the ini). `--classic` gives the original.
- An Xbox pad as the game's joystick: turn, throttle, torso, fire.
- CD music from the disc's BIN/CUE.
- Headless runs, screenshots and recordings.
- Setup.cmd from a fresh clone to a shortcut.

## Next

In order:

1. **A conformance harness** (boot milestones in the shell and the sim,
   checked headless) and a netlab recipe.
2. **Fire weapons, finish mission 1**, and the hand-back to the shell
   (`data\results.dat`; an assert in `src\game.cpp` line 362 fires when the
   shell starts at state 4 without one).
3. **The pad by hand:** checked so far with `--fake-pad` only, not with a
   real controller.
4. **Hi-res.** The sim's 3D renderer takes its view size (0x4D25C2/C6: 320x240
   or 640x480, drawn into a 1280x960 DIB), but its 2D sits on a 320x240 grid
   scaled by a per-mode shift (about 230 places), and the art comes in two
   sets only (`*.D*` for 320x240, `*.H*` for 640x480). A larger mode would
   mean the 3D at 2x into its own buffer, with the 640x480 cockpit scaled over
   it. The same split would give Hor+.
5. **Movies**: Indeo 3 has no decoder on current Windows and no MIT-licensed
   one (FFmpeg's is LGPL). They are skipped (`--skip-movies`).
6. **Upstream** the two catalog seed scans (Borland method pointers at any
   offset, unrolled span loops) into pcrecomp's `disasm32`.

## Deferred

- The 1996 full-screen mode (DirectDraw at 640x480x8); the presenter's
  fullscreen takes its place.
- Linux and macOS: native32 is MSVC x86 inline assembly; a clang-cl cross
  build under Wine is the likely first path.

## Out of scope

- Distributing the game, its data, or the lifted C.
- Multiplayer over IPX or modem.
