# Changelog

All notable changes to this project. Format: [Keep a Changelog](https://keepachangelog.com/en/1.1.0/);
versions follow [SemVer](https://semver.org/).

## [Unreleased]

### Fixed
- `--play` no longer faults in the sim's palette code. The fault came from the
  sim's own full-screen switch (command 0x21C: its preferences and the
  cockpit's top-right button). The switch sets its full-screen flag and then
  makes DirectDraw. When DirectDraw fails, the game posts WM_QUIT but never
  clears the flag, so its next palette change went to a DirectDraw palette
  that was never made. The host now clears the flag and drops that WM_QUIT,
  and the switch becomes the presenter's borderless fullscreen.

### Added
- The window is the shared presenter (pcrecomp `runtime/present`) in both
  programs. You can resize it, and the picture scales: sharp, smooth, CRT,
  nearest or integer. Fullscreen is borderless. F10 (or a right-click on the
  bars) opens the settings, which are kept in `earthsiege2.ini` beside the
  programs. The game's blits land in an 8-bit screen, so its dirty-rectangle
  updates (the shell blits `right x bottom`, past its DIB) are composed as
  GDI did. `--classic` gives the original window.
- An Xbox pad is the game's joystick (winmm's `joyGetPosEx`). The left stick
  turns the HERC and works a throttle that stays put (LB is all stop). The
  right stick twists and tilts the torso. A fires (the sim's button 1), and
  the other buttons are 2-10 for the sim's F11 control screen.
  `--fake-pad LX,LY,RX,RY,BUTTONS` holds a pad state for tests.
- CD music: MCI cdaudio, answered from your disc's BIN/CUE (`[music] cue` in
  the ini, else a `.cue` in the game folder or the folder above it) and played
  through waveOut.

## [0.1.0] - 2026-11-20

### Changed
- Builds against pcrecomp main; the `pcrecomp-ingame` branch is merged.

### Added
- `VSHELL.EXE` and `DBSIM.EXE` lifted whole (pcrecomp `disasm32` and
  `drive32`, no IDA) into two native32 hosts, `es2shell.exe` and
  `es2sim.exe`; `es2shell --play` does what `ES.EXE` did.
- Catalog seeds for Borland's vtable methods and the unrolled span loops
  (`tools/catalog.py`).
- GDI frame capture for `--shot` and `--record`, `--skip-movies`, and the
  cursor and key state under `--headless`.
- In game: mission 1, the HERC walking and turning under keyboard control.
- `Setup.cmd` and `tools/setup.ps1`, tested from a fresh clone; the
  installer workflow (by hand only) and `launcher/launcher.json`.
- `NOTICE.md`, `CONTRIBUTING.md`, `CONTRIBUTORS.md`, `docs/building.md`;
  `setup.sh`, which says there is no Linux or macOS build yet.
