<h1 align="center">OpenChocobo99</h1>

<p align="center">
  <a href="https://github.com/Fedecrash02/OpenChocobo99/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/Fedecrash02/OpenChocobo99?label=release&amp;color=orange"></a>
  <a href="https://github.com/Fedecrash02/OpenChocobo99/releases"><img alt="Downloads" src="https://img.shields.io/github/downloads/Fedecrash02/OpenChocobo99/total?label=downloads&amp;color=brightgreen"></a>
  <a href="https://github.com/Fedecrash02/OpenChocobo99/stargazers"><img alt="Stars" src="https://img.shields.io/github/stars/Fedecrash02/OpenChocobo99?style=flat&amp;label=stars&amp;color=blue"></a>
  <a href="https://github.com/Fedecrash02/OpenChocobo99/releases/latest"><img alt="Windows 10 and 11, 64-bit" src="https://img.shields.io/badge/Windows%2010%20%7C%2011-64--bit-brightgreen"></a>
  <a href="https://github.com/Fedecrash02/OpenChocobo99/commits/main"><img alt="Last commit" src="https://img.shields.io/github/last-commit/Fedecrash02/OpenChocobo99?label=last%20commit&amp;color=brightgreen"></a>
</p>

<p align="center">
  <a href="https://github.com/Fedecrash02/OpenChocobo99/releases/latest">Download for Windows</a> ·
  <a href="#quick-start-pre-built-release">Installation</a> ·
  <a href="#features">Features</a> ·
  <a href="#controls">Controls</a> ·
  <a href="#build-from-source">Build from source</a> ·
  <a href="https://github.com/Fedecrash02/OpenChocobo99/issues">Report a bug</a>
</p>

<p align="center">
  <a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>
</p>

An unofficial native port of *Chocobo Racing* (PlayStation, USA, SLUS-008.44) to Windows.
The program of the game is translated to C++ from your own disc (static recompilation);
the hardware of the console is written from scratch around it.

## A Quick Note from the Author

> My whole reason for making this port comes purely from my passion for this game and the ultimate goal of eventually porting its tracks over to *Crash Team Racing*. AI was used throughout the entire process, since I literally have zero coding skills. I really hope someone more knowledgeable than me eventually picks this up, improves it, and puts a bit more of a human touch into it.

---

## AI-Assisted Development Disclosure

This project was **designed, implemented, debugged, and documented through human–AI collaboration**. Transparency about how the codebase was built is a core part of this repository:

| Contributor / Tool | Role in the Project |
| --- | --- |
| **Claude** *(Anthropic)* | Primary coding and debugging agent. Executed codebase audits, wrote the C/C++ runtime subsystems (`ps1_gpu.c`, `ps1_gte.c`, `ps1_sio.c`, `ps1_memcard.c`, `ps1_spu.c`, `ps1_xa.c`, `audio_win32.c`, `build.ps1`), diagnosed compiler/recompiler edge cases (`0x80041BF4`, `func_8002DF08`), ran automated headless/Wine regression tests, and produced diagnostic logs and unit tests. |
| **Gemini** *(Google)* | Technical advisor, prompt architect, and reviewer. Helped structure development milestones, turn diagnostics into targeted engineering briefs, review test reports, plan the roadmap (SFX debugging, 16:9 widescreen, 60 FPS decoupling), and manage clean Git/GitHub Desktop workflows. |
| **Human Author** (`Fedecrash02`) | Project direction, architectural constraints (hardware fidelity, zero unnecessary external dependencies), real Windows hardware verification (audio, controls, visual inspection, gameplay testing), repository curation, and final approval of every change. |

Every subsystem listed below was validated both through automated tests and real gameplay on Windows.

---

![The launcher](docs/launcher.png)

**No ROMs, BIOS files, or disc data are included.** You must supply your own legal copy of the *Chocobo Racing* (USA, `SLUS-008.44`) disc image as a `.bin` file.

## Features

- 16:9 and 16:10 widescreen races, menus and story, with the HUD anchored to the sides; 60 FPS races and menus
- Grand Prix with 10 racers instead of 6 (on by default, `10 Racers` in the settings), for one or two
  players or in Spectator Mode (choose up to six, the others join at random): with Unlock All, most of the
  hidden characters can take part too. The other modes keep their number of racers
- OpenGL 3.3 renderer: native resolution, bilinear and anisotropic filtering, FXAA,
  sub-pixel precision, nearest-neighbor sprites; or the original software rasteriser
- Speed in mph or km/h (`Speed Unit` in the settings)
- Longer draw distance, fast loading (or no loading screen at all), optional CRT scanlines, and an Unlock All toggle (RAM-only)
- Keyboard; Xbox (XInput), DualShock 4 and DualSense controllers, by USB or Bluetooth, and other USB pads
  with the usual order of buttons; Memory Card stored as a local file
- Standalone dark-mode Windows launcher with automatic disc verification and drag & drop
- All settings can be changed in-game under `OPTIONS > GRAPHICS SET-UP`

## Quick Start (Pre-built Release)

No compilation or extra runtimes required:

1. Download the latest archive from the [**Releases**](https://github.com/Fedecrash02/OpenChocobo99/releases) page and extract it to a folder.
2. Run **`ChocoboRacingLauncher.exe`**.
3. Click **Browse...** (or drag and drop directly onto the window) and select your legal *Chocobo Racing (USA)* `.bin` file.
4. Once verified, click **PLAY**.

The release also works with [RecompLauncher](https://recomplauncher.com): it asks for the disc
image, shows the settings and starts the game directly. Saves, settings and logs are then in the
`recompdata` folder instead of next to the program.

No PlayStation BIOS is required. The disc is verified by the MD5 of its program (name and contents of `SLUS_008.44`), the same hash used by RetroAchievements: `dbddd86cda9d33ad59ac62955d1b7871` (this is not the MD5 of the entire `.bin` file).

## Build from Source

If you prefer to generate and compile the port yourself on Windows 10 or 11 (64-bit), you need:

- [llvm-mingw](https://github.com/mstorsjo/llvm-mingw/releases) (`ucrt-x86_64`; tested with
  20261202), extracted in `C:\llvm-mingw\`
- [Python 3](https://www.python.org/) and [Git](https://git-scm.com/)

```powershell
git clone https://github.com/Fedecrash02/OpenChocobo99.git
cd OpenChocobo99
python tools\generate.py "D:\Chocobo Racing (USA).bin"
powershell -ExecutionPolicy Bypass -File .\build.ps1
.\dist\ChocoboRacingLauncher.exe
```

`generate.py` only needs to run once: it verifies your disc, downloads and compiles
[ps1-recomp](https://github.com/PS1Recomp/ps1-recomp) at a pinned commit, and writes
`src/runtime/recompiled_out.cpp`. That generated file is ignored by Git and must not be
committed to this repository.

The pre-built release also has small icons for the hidden characters and for the positions from
7th to 10th. They are based on the graphics of the game, so they are not in this repository: a
build from source works the same and shows `?` in their place.

## Controls

| Console | Keyboard | Console | Keyboard |
|---|---|---|---|
| D-pad | Arrows | L1 / R1 | Q / E |
| Cross | Z or Space | L2 / R2 | 1 / 2 |
| Circle | X | Start | Enter |
| Square | A | Select | Backspace |
| Triangle | S | Quit | Esc |

## Source Layout

| Folder | Contents |
|---|---|
| `src/runtime` | console hardware (memory, GPU, GTE, SPU, MDEC, CD-ROM, pads, BIOS calls) and enhancements |
| `src/engine` | Windows windowing, OpenGL renderer, audio, and input |
| `src/launcher` | standalone Win32 launcher |
| `tools` | `generate.py` and the hook definitions (`hooks.txt`) |

To modify the translated code locally, edit your `recompiled_out.cpp` and run
`python tools\generate.py <disc> --save-hooks`: `hooks.txt` records where the changes go
without including the original game code around them.

## License and Credits

GPL-3.0, see [LICENSE](LICENSE). `src/runtime/ps1_runtime_macros.h` and part of the
dispatcher in `tools/hooks.txt` derive from
[PS1Recomp](https://github.com/PS1Recomp/ps1-recomp), Copyright (C) 2026 Italo Dell Areti,
GPL-3.0; both were modified for this port.

This is a fan project, not affiliated with or endorsed by Square Enix or Sony. *Chocobo
Racing* and its characters, the Chocobo of the icon included, belong to Square Enix and
are not covered by the license above; PlayStation is a trademark of Sony.
