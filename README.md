# Earth Siege 2 — Static Recompilation

Static recompilation of **Earth Siege 2** (Dynamix / Sierra, 1996, Windows
95) from its shipping executables to native C. The game is two programs that
its launcher `ES.EXE` ran in turn: `VSHELL.EXE` (menus, hangar, briefings)
and `DBSIM.EXE` (the sim). Each is lifted whole into its own 32-bit host,
`es2shell.exe` and `es2sim.exe`, and `es2shell --play` does what `ES.EXE`
did. No emulator, no wrapper DLLs.

Built on the [pcrecomp](https://github.com/sp00nznet/pcrecomp) toolchain, on
its `main` branch, following its
shared house style.

![Mission 1: piloting a HERC across the Alpha sector](docs/screenshots/in-mission.png)

## Getting Started

You need **your own Earth Siege 2 CD** (the 1996 v1.0 release), copied to a
writable folder: the whole disc, `DBSIM.EXE`, `VSHELL.EXE`, `VOL\`, `AVI\`,
`DATA\` and the rest. Nothing from the game is in this repository or
downloaded for you, and no generated source: the lifted C is made on your
machine into the gitignored `src/recomp/gen/`. Windows only for now.
For the music, keep the disc's BIN/CUE image (its audio tracks) in that
folder or the one above it.

### The setup scripts

1. Download this repository (the green **Code** button, then **Download ZIP**)
   and unzip it somewhere with 1 GB free.
2. Double-click **`Setup.cmd`**. Give it the folder with your copy of the CD
   when it asks (or `Setup.cmd -GameDir D:\es2`).
3. Play with the **`Earth Siege 2`** shortcut in that folder.

The script asks before installing anything (Python, `pefile` and `capstone`,
git, the Visual Studio 2022 Build Tools), clones pcrecomp
(`main`) beside this folder, links your copy as `game`,
writes the two files the original installer did, then catalogs, lifts and
builds both programs in about ten minutes; a rerun skips finished steps.
Building by hand and the command line are in
**[docs/building.md](docs/building.md)**. `setup.sh` only says there is no
Linux or macOS build yet.

## What the remaster adds

Everything here is on by default; `--classic` gives the original window.

- **The window is yours.** The shared presenter (pcrecomp `runtime/present`)
  draws both the shell and the sim. Resize the window and the picture scales:
  sharp-bilinear, smooth, CRT, nearest or integer. **Alt+Enter** gives
  borderless fullscreen, and so does the game's own full-screen switch. The
  settings are kept in `earthsiege2.ini` beside the programs. In the shell
  **F12** cycles the scaling, **F11** toggles fullscreen and **F10** opens the
  settings. In the sim F9, F11 and F12 stay the game's (left view and its
  preferences). There F10, its right view, opens the settings, whose first
  item sends F10 on; a right-click on the bars opens them too.
- **The pad.** An Xbox controller is the game's joystick:
  - the left stick turns the HERC and its up and down work the throttle,
    which stays where you leave it (LB is all stop);
  - the right stick twists and tilts the torso;
  - A fires;
  - the rest are buttons 2-10 for the sim's F11 control screen.
- **The music.** The CD's six audio tracks play in missions as they did from
  the disc. The host reads them from your disc's BIN/CUE: a `.cue` in the game
  folder or the folder above it, or `[music] cue = D:\es2\EarthSiege 2.cue` in
  `earthsiege2.ini`.
- **No crash on the full-screen switch.** The 1996 full-screen mode (DirectDraw
  at 640x480x8) fails on today's Windows, and the game then quit, or faulted in
  its palette code. Its switch is the presenter's fullscreen now.

| | |
|---|---|
| ![The presenter: the sim, driven with the pad](docs/screenshots/presenter-pad.png) | ![The right stick twisting the torso](docs/screenshots/pad-torso.png) |

**Not (yet):**
- **Hi-res.** The sim's 3D takes a view size, but its 2D is laid out on a
  320x240 grid and the art comes at 320x240 and 640x480 only. The
  [ROADMAP](ROADMAP.md) has the route.
- **The movies.** They are Indeo 3, which has no decoder on today's Windows
  and no MIT-licensed one, so `--skip-movies` stays.

## Status

**v0.1.0-dev, early.** In game in mission 1: the HERC walks, turns and fires,
from the keyboard or a pad, in a scalable window with the CD's music.

| Stage | State |
|---|---|
| Version recompiled | the 1996 CD release, v1.0 (`VSHELL.EXE` 10 Mar 1996, `DBSIM.EXE` 8 Mar 1996); no copy protection |
| Lift | Borland C++ 4.5/5.0: shell 4,142 entries, sim 6,204, 0 errors; pcrecomp `disasm32` and `drive32`, no IDA |
| Hosts | every import bound; the Borland runtime (`cw3220.dll`, `bwcc32.dll`) and the sound library (`sos9503.dll`) load natively |
| Shell | intro, main menu, new pilot, hangar, mission 1 briefing, Rock & Roll |
| Sim | mission 1: the 3D terrain, cockpit, HUD, scanner and map; the keys or a pad turn, throttle, twist the torso and fire |
| `--play` | the shell hands over to the sim, with scripted input too (the palette fault was the sim's full-screen switch: [docs/bringup.md](docs/bringup.md)) |
| Window | the shared presenter: scaling, borderless fullscreen, F10 settings, `earthsiege2.ini`; `--classic` for the original |
| Movies | Indeo 3, which current Windows can't decode (and no MIT-licensed decoder exists); `--skip-movies` ends each at once |
| Sound | the game's own SOS library; CD music from your disc's BIN/CUE |
| Headless | `--headless`, `--shot`, `--record`, `--fake-pad`: a private desktop, frames from the game's 8-bit screen |
| Setup.cmd | tested from a fresh clone to the shortcut |
| Conformance harness | none yet |

[docs/bringup.md](docs/bringup.md) is the log of each wall and its fix, and
[ROADMAP.md](ROADMAP.md) what comes next.

## Screenshots

Recorded headlessly by the recompiled game (`--headless --shot`):

| | |
|---|---|
| ![Main menu](docs/screenshots/main-menu.png) | ![Hangar](docs/screenshots/hangar.png) |
| ![Mission 1 briefing](docs/screenshots/mission-1.png) | ![Cockpit](docs/screenshots/cockpit.png) |

## Documentation

- [docs/building.md](docs/building.md): building by hand, the pcrecomp branch, the command line
- [docs/bringup.md](docs/bringup.md): every wall so far and its fix
- [ROADMAP.md](ROADMAP.md), [CHANGELOG.md](CHANGELOG.md), [CONTRIBUTING.md](CONTRIBUTING.md)

## Contributors

See **[CONTRIBUTORS.md](CONTRIBUTORS.md)** for who did what.

## License

MIT for this repository's own code ([LICENSE](LICENSE)). Earth Siege 2 is
© 1996 Sierra On-Line / Dynamix; none of its files, and nothing generated
from them, is in this repository ([NOTICE.md](NOTICE.md)).
