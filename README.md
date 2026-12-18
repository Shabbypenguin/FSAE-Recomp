# Four Swords Recomp

A native PC port of **Four Swords Anniversary Edition** (Nintendo DSiWare, 2011),
made by statically recompiling the game: its ARM9 and ARM7 code is translated to C
and compiled on your PC, not emulated.

> **Status: beta, and honest about it.** The game boots through the title
> screen, file select and the multiplayer lobby into the Chambers of Insight, with
> two-player online play verified (delay-based; rollback is disabled in this release — see
> Online play). It has not been played to completion.
> A PS5 beta port (title `PPSA98002`) builds, installs and runs on a PS5, boots into
> gameplay, and has verified online rooms and a PC↔PS5 two-player session over the
> relay; it is still a beta, not a final release. See [STATUS.md](STATUS.md) for what is verified and what is not, and
> [docs/KNOWN_ISSUES.md](docs/KNOWN_ISSUES.md) for its known limitations.

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

## You need your own copy of the game

This repository contains **no** game code, no game data and no keys. The program asks
for your own dump on first launch, checks it, and builds everything it needs locally,
on your machine.

You need a USA or Europe Four Swords Anniversary Edition dump (`KQ9E` or `KQ9V`), as a
`.nds`, `.srl` or `.dsi` file, as a `.cia`, or as a `.zip` containing one of those. A plain
dump works, and so does one whose modcrypt or secure area has already been removed - setup
normalises the dump to the console form before checking it. Only unencrypted CIAs are accepted:
an encrypted CIA gets a message asking you to decrypt it with your own tools first. `.7z` and
other archives must be extracted first. No keys are ever handled.

The setup identifies a dump by:

| Region | Game code | Size | Identity SHA-1 | File SHA-1 |
|---|---|---:|---|---|
| USA | `KQ9E` | 14,496,768 bytes | `8d77ab26c662a587d7cdebeffea4f512539ee0d6` | `e0a0086df319f4a921111083fbea18a66527a801` |
| Europe | `KQ9V` | 14,848,000 bytes | `aca4b2fd6fd8b212ab7bc29703b138206dea4600` | `f151325756b6804d5c27e20ab8e70fe69239cbbf` |

Choose a game language in setup or Preferences: USA supports English, French and Spanish;
Europe supports English, French, German, Italian and Spanish. The selected language is saved
in `settings.ini` and takes effect when the game next starts. Mixed-language rooms are allowed:
the desync check ignores the language-text blocks (15 localized text/UI blocks for USA and 14
for Europe, plus shared block 8489) and the sprite-attribute (OAM) shadow tail. This is verified
over the public relay with USA/Europe pairs and an EU four-player en/fr/de/it session
(0 differing desync regions).

There is a single **Language** setting (Preferences > General) that controls both the interface
and the game text: USA supports English, French and Spanish; Europe supports English, French,
German, Italian and Spanish. It starts from your system language, is saved as `language` in
`settings.ini`, applies to the interface immediately, and takes effect for game text the next
time the game starts. `KQ9E_UI_LANGUAGE=en|fr|de|it|es` (or `1`..`5`) overrides it for one run
without saving, for screenshots and tests. The interface is fully translated: console UI, desktop menus and Preferences, the Online window, the setup screen and filter names are available in English, French, German, Italian and Spanish, and follow the single Language setting immediately (game text takes effect on next start).

If your dump fails these checks it is not one of the supported regional DSiWare releases,
or it is encrypted in a form where its header cannot be read.

## PS5 (beta)

Title `PPSA98002` ("Four Swords Recomp"). `ps5/build-title.sh` assembles the title inside the
`pokemmo-ps5-buildenv` image (uses SDL3 3.4.18 headers; runs `ps5/gen_sources.py` to
reproduce CMake-generated files without cmake; builds the frontend, engine, melonDS and
TinyCC for the PS5 toolchain). Output: `build/ps5/PPSA98002/dist/PPSA98002/`
(`eboot.bin`, `sce_module/libc.prx`, `sce_sys/param.json|icon0.png|pic0.dds|pic1.dds|keystone`),
packaged as an FPKG with `fpkg-cli` (`fpkg-cli build --source build/ps5/PPSA98002/dist/PPSA98002 --output <dir>`).
`ps5/sdl3_shim/` provides the PS5 SDL3 compatibility layer (core/window/timers/events/gamepad
via scePad/DualSense touchpad, GL-backed SDL_Renderer on ps5-opengl EGL/GL 3.3 core, audio
stream over sceAudioOut, and libc compatibility shims). `ps5/branding/keystone` is a
generated placeholder (not a Sony key).

On-console flow: you upload your own ROM through a small HTTP page served by the app on the
LAN (port 8099: `/` upload page, `PUT /upload/<name>`, `/log`, `/debug`; module
`kq9e/rom_server.*`). The setup screen (console-UI styled in console mode) validates the
ROM, recompiles it on the console, and compiles the generated C in memory with vendored
TinyCC (`third_party/tinycc`); no PC toolchain is needed. On FPKG installs the app's
writable folder is `/download0/root/fsaerecomp/` (no directory listing available there;
logs/uploads use fixed file names and a `latest.txt` manifest).

The title builds, installs and runs on a PS5 (fw 13.60, kstuff), boots into gameplay,
and has verified online rooms (create/join, chat) and a PC joining the PS5's room for a
two-player session over the relay. It is a beta port, not a final release.

## How to play

1. Build the program (below), or unpack a release package.
2. Run `FourSwordsRecomp.exe`.
3. Choose your dump. Setup checks it, then shows a **Ready to build** confirmation naming
   the detected dump and the languages that dump supports. Press **Build** and it is
   copied and recompiled into a game module for your PC. This happens once, and takes a
   few minutes.
4. Play.

Everything the program creates lives **beside the executable**:

```
FourSwordsRecomp.exe
game/kq9e_game.dll     the recompiled game, built from your ROM
game/rom.nds           your ROM copy (the game's data is read from it)
saves/kq9e.sav         your save
saves/backups/         the last 10 save versions
settings.ini           preferences
logs/                  run logs beside the executable: the last 10 log-<pid>.log
                       files (one per running instance, truncated at start, each
                       capped at 2 MiB; the current run's file is never pruned)
                       and ntr-fatal.log (truncated at start when oversized);
                       credential-style values and absolute paths in both logs
                       are redacted (<redacted> / <path>)
mods/                  optional mods, if you install any
```

Because everything is beside the executable, install it somewhere you can write to,
not under `Program Files`.

With `--data <dir>` on the command line, or when `RECOMPLAUNCHER_DATA` is set,
everything the program creates goes into that folder instead (the program, its fonts
and its bundled compiler stay where they are). The RecompLauncher manifest
(`recomplauncher.json`) uses this. The run log is `logs/log-<pid>.log` (a `.log`,
so RecompLauncher's crash reports pick it up automatically). The interface language
is chosen in game (Preferences > General; region-filtered: USA English/French/Spanish,
Europe all five) - the manifest does not list a language setting.

**Updating from an earlier build.** The generated module embeds the SHA-1 and config id
of the ROM it was built from (module ABI version 3), and the runtime checks them at
startup. A `game/` folder from an earlier version therefore does not match: Setup
rebuilds it once from the kept ROM copy (`game/rom.nds`), with no need to choose the dump
again. If that copy is missing, run Setup with your dump again — `--setup-only` (below)
is the unattended path. A startup mismatch is reported as a message, not a crash.

## Controls

Keyboard and gamepad are both supported, and every binding can be changed in the
Preferences menu.

| Key | Action |
|---|---|
| `F1` | Preferences |
| `F2` | Next screen layout |
| `F3` / right-stick click | Swap the two screens |
| `F11` or `Alt+Enter` | Fullscreen |
| `Esc` | Show the menu bar in fullscreen |

Mouse on the bottom screen acts as the touch screen.

With the Console UI on (the default; see below), the pad shortcuts change: `R3` toggles the
console Online page, pressing `L2`+`R2` switches between the two screens (persistent toggle), and holding
`Start`+`Select` for about 0.5 s returns to the home screen (leaving any joined online room
cleanly, so peers are told). `Select` and `Start` on their own stay game buttons. Opening the
launcher while joined in game holds the other players until you close it.

## RetroAchievements

Four Swords Recomp supports RetroAchievements in casual (softcore) mode. Sign in with your
retroachievements.org account under Preferences -> General (desktop) or the console UI
General tab. Only a sign-in token is stored, in the game data folder as `retroachievements.json`;
your password is never saved. Unlocks are sent directly to retroachievements.org and work with or
without RecompLauncher. Gameplay mods put RetroAchievements on hold. The achievement set currently
lists the Europe (KQ9V) hash, so USA (KQ9E) copies show "No achievement set for this copy of the game"
until RetroAchievements adds them.

Powered by RetroAchievements (retroachievements.org)

## Mods

Mods override files inside the game's NitroFS, or individual entries inside the large
archives, so several mods can apply at once. A 64-bit hash of the active mod set is
announced in online rooms, and players whose mods differ cannot join the same group.
USA (`KQ9E`) and Europe (`KQ9V`) dumps also use separate rooms.

See [docs/MODS.md](docs/MODS.md) for the complete guide: the `mods/` directory layout, the asset tools in `tools/`, and a step-by-step walkthrough for editing in-game images and loading them.

The easiest route is the modkit workspace tool: double-click `FourSwordsModkit.exe` for a small window, or run `FourSwordsModkit.exe dump <rom.nds> <workspace>` to turn a dump into editable files, edit under `<workspace>/edit/`, then `FourSwordsModkit.exe build <workspace> mods/<name>` to produce a per-entry mod. "dump"/"extract" only copies and converts your ROM's files into the workspace and never modifies the ROM. The Windows release package ships `FourSwordsModkit.exe` next to the game exe (built with pinned PyInstaller); from a source tree use `python tools/modkit.py` or `tools/build_modkit_exe.ps1`.

## Online play

Online play replaces the game's wireless layer rather than the game. Each player runs
their own copy; a small relay forwards the game's per-frame data sharing between them.

Open **Multiplayer** from the menu bar. The project's public relay is preconfigured, so
choose it, then create a room or join one by name. Everyone in a room must run the same
build, but players may use different game languages. USA and Europe players still cannot
share a room — the game's own wireless layer filters by a game ID that differs between
regions — so cross-region play is impossible for now.

The public relay list comes from this repository's [`relays.json`](relays.json), fetched once
on each start and cached beside `settings.ini`. Those entries are marked **(official)** and are
read-only in the program: they are replaced whenever the published list changes. When the fetch
fails the cached list is used, and with no cache at all the built-in `shabbyflix.xyz:27400`.
A list published for another protocol version is ignored. Relays you add yourself are never
touched by any of this.

To host your own relay instead, run `kq9e-relay.exe --port 27400` and add `127.0.0.1` in
the same window; the relay list is saved to `settings.ini`.

Online play in this release is delay-based lockstep. Rollback netcode exists in the engine
but is disabled in this release and its Preferences control has been removed; it is enabled
only for headless tests (`KQ9E_NET_ROLLBACK=1`, or `tools/netplay-test.ps1 -Rollback`). An
existing `rollback = auto` value in `settings.ini` is ignored (the saver writes
`rollback = off`). The relay and the clients must speak the same protocol version
(currently 5, `kProtocol` in `kq9e/netplay/protocol.hpp`); a mismatch is refused silently, so
if joining fails with no error, check versions first.

See [docs/NETPLAY.md](docs/NETPLAY.md) and [docs/ROLLBACK.md](docs/ROLLBACK.md).

## Building from source

### The quick way

From a fresh clone, run:

- **Windows:** `.\build.ps1`
- **Linux:** `./build.sh`

The script detects CMake, Ninja, clang/clang-cl (including the ones shipped with
Visual Studio on Windows, where it also enters the `vcvars64` environment for you),
configures the release preset, builds, and - unless you pass `-NoPackage` /
`--no-package` - produces a distributable archive in the repo root. Useful flags:
`-Clean`/`--clean`, `-Tests`/`--tests`, `-Game OFF`/`--game OFF` (ROM-free build),
`-Version`/`--version` (overrides the package version for that run).
The package version resolves as: git tag, then `-Version`/`--version`, then the
`VERSION` file at the repo root; a release tag wins when one exists.
If a tool is missing it prints exactly what to install and where, then exits
non-zero.

The Linux script (`build.sh`) is provided but has not been exercised in this
project's release process yet - please report any problems you hit.

### Manual steps

**Windows** (the verified path):

### Prerequisites

- **Visual Studio 2022 or later** (the Build Tools edition is fine) with the
  **Desktop development with C++** workload: the MSVC tools and the Windows SDK.
  Even though the presets compile with `clang-cl`, the build still needs the MSVC
  environment (`vcvars64.bat` sets the include paths and library paths); without
  it the compile fails on missing standard headers.
- **LLVM** (`clang-cl` and `lld-link`): the presets call both by bare name, so
  LLVM's `bin` directory must be on `PATH` (typically `C:\Program Files\LLVM\bin`).
  The presets do not check an LLVM version; the release packager pins LLVM 22.1.8
  (`--allow-llvm-version` is a development-only escape from that pin; see Packaging).
- **CMake 3.28+**, **Ninja** and **CTest**: CMake/CTest are not necessarily on
  `PATH` even when Visual Studio is installed — they ship inside it, under
  `...\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\`, and Ninja under
  `...\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\`. The presets use the
  Ninja generator by name, so that directory must be on `PATH` too.
- **Python 3** (for the `ui_smoke` test and the tools under `tools/`).
- **The melonDS source** is vendored in `third_party/melonDS` (committed in-tree).
  The game build hard-fails if that directory is missing. (The no-game build
  below does not need it.)
- **Network access on the first configure**: SDL3 (`release-3.4.18`) is fetched
  from GitHub at configure time into the build tree; it is not vendored.

### Build commands

From a `cmd.exe` prompt (or an **x64 Native Tools** prompt, which already has the
Visual Studio environment set up):

```bat
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
set "PATH=C:\Program Files\LLVM\bin;C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"
cmake --preset release
cmake --build --preset release
```

Adjust the `18\Community` segment to your Visual Studio edition and version if it
differs (for example `2022\BuildTools`). If a command is reported as not found,
the matching directory above is not on `PATH` in this shell yet.

On first run, choose or drop your own supported `.nds`, `.srl`, `.dsi`, unencrypted
`.cia`, or `.zip` (containing one of those) dump, confirm the detected dump and language on the
**Ready to build** screen, then press **Build**. CIA and ZIP content is extracted and stored as
`game/rom.nds`; encrypted CIA content must be decrypted with your own tools first. `.7z` and
other archives must be extracted first.

Unattended setup builds the game module without the confirmation screen:

```bat
FourSwordsRecomp.exe --setup-only <rom-or-cia> [--language <id>]
FourSwordsRecomp.exe --setup-only <rom-or-cia> --target ps5
FourSwordsRecomp.exe --setup-and-run <rom-or-cia>
FourSwordsRecomp.exe --prepare [--game=<rom-or-cia>] [--data <dir>]
```

`--setup-only` builds and exits; `--setup-and-run` then starts the game. `--language <id>` selects the game language (ids 1–5, falling back as in the setup screen when the detected
dump does not support it). Add `--target ps5` to `--setup-only` to emit a freestanding PS5
module into `ps5/game/` (`kq9e_game.elf` + `rom.nds` + `manifest.ini`) instead of the Windows
module; the PS5 title built from it runs on console (see "PS5 (beta)" above). `--target ps5` cannot be
combined with `--setup-and-run`.

`--prepare` is the same build without a window, printing `progress` lines for launchers; with no
`--game` it rebuilds from the kept `game/rom.nds`. `--game=<path>` (or `--game <path>`) passes
your dump in any mode, and `--data <dir>` moves everything the program writes into that folder
(the `RECOMPLAUNCHER_DATA` environment variable does the same; `--data` wins).

The program lands at `build/release/kq9e/FourSwordsRecomp.exe` (with
`kq9e-headless.exe` and `kq9e-relay.exe` beside it).

To build the game module at build time instead of on first run (faster iteration):

```bat
cmake --preset release -DKQ9E_ROM="path\to\your\dump.nds"
cmake --build --preset release
```

`KQ9E_ROM` must be a modcrypt-removed, normalized development copy (secure area
zeroed), not the dump as distributed; see the header of `kq9e/CMakeLists.txt`.
This dev-mode build uses the USA config set only; the Europe config set is
generated by `tools/make_eu_config.py`.

### Building and testing without melonDS or a ROM

```bat
cmake --preset release -DKQ9E_BUILD_GAME=OFF
cmake --build --preset release
ctest --test-dir build/release --output-on-failure
```

`KQ9E_BUILD_GAME=OFF` leaves out the runtime and the game executable, so this
configuration needs neither the vendored melonDS source nor a ROM (SDL3 is not fetched
either), and the library and recompiler targets build and test without them.
With `KQ9E_BUILD_GAME=OFF`, configure and build succeed and the reduced set of tests
runs and passes; the rest are correctly omitted because their dependencies
are not built. With it ON (the default), the full suite is 22 tests on Windows
(21 on Linux, without the Windows-only `ui_smoke`); every configured test is ROM-free.
Run `ctest` in the same shell you configured in, so `ctest` is on `PATH`.

**Linux** builds are supported in the code but are **not verified here**. The Linux release is
one self-contained build made in Docker and shipped as a portable tar.gz and an AppImage;
both are experimental and not boot-tested here. Windows is the supported, verified package.

## Packaging

Release assets (named from `VERSION`, `<ver>`):

- `FourSwordsRecomp-<ver>-windows-x64.zip` (Windows x64)
- `FourSwordsModkit-<ver>-windows-x64.exe` (Windows x64 modkit, also inside the Windows zip)
- `FourSwordsRecomp-<ver>-linux-x64.tar.gz` (portable Linux x64)
- `FourSwordsRecomp-<ver>-linux-x64.AppImage` (the same Linux build as a single file)
- `FourSwordsRecomp-<ver>-ps5-PPSA98002.pkg` (PS5 FPKG, bare package)

```bat
python tools/package.py windows
python tools/package.py linux
```

The Windows command produces a zip under `dist/` containing the program, the compiler it needs to
build the game on the player's machine, and the licences — and nothing of the game.
The Linux package is one build made in the `tools/docker/linux.Dockerfile` build image and written
out twice: a self-contained portable tar.gz (extract to a writable folder) and an AppImage (a
single file; it needs `--data <folder>` or `RECOMPLAUNCHER_DATA` for its writable data, because its
own mount is read only). Every build starts in the Console UI; Preferences > General turns it off. The package pins LLVM 22.1.8
(downloaded and SHA-256-checked if `--llvm-dir` is not given) and the version check is strict.
`--allow-llvm-version` permits an LLVM other than the pinned 22.1.8; it is a development-only
escape (reproducibility is not guaranteed with it), not part of a release build.

The PS5 FPKG is built from the assembled title output (`build/ps5/PPSA98002/dist/PPSA98002/`)
with `fpkg-cli` (see [docs/PACKAGING.md](docs/PACKAGING.md)). GitHub Actions builds and
tests the code (`.github/workflows/build.yml` builds and runs the tests for Linux, Windows
and PS5; no artifacts are uploaded); release packaging is in `.github/workflows/release.yml`, which drafts a
release for a `v<ver>` tag (tag must match `VERSION`) with the five assets and
`SHA256SUMS.txt`.

This project does not use upstream melonDS's CMake: `third_party/CMakeLists.txt`
compiles an explicit source list that has no ARM JIT emitter and does not define
`ENABLE_JIT`, so the emulator core is built without the melonDS ARM JIT (the
`ENABLE_JIT` default in upstream melonDS's own `CMakeLists.txt` does not describe
this build). The game's ARM9 and ARM7 code runs as recompiled native code; no
JIT speedup is claimed for the emulator core.

Before committing anything, run the copyright guard:

```bat
python tools/check_no_game_data.py
```

## Starting a DS/DSi recompilation? Start here

If you're an AI coding agent or an experienced engineer looking for a worked example of
recompilation for a DSiWare title, this repository is worth reading as a starting point: both
the ARM9 and the ARM7 are recompiled, with the recompiled ARM7 running alongside the ARM9.
[docs/RECOMP_FORKING.md](docs/RECOMP_FORKING.md) covers where this project came from, the
pitfalls that cost time here, what is specific to Four Swords, what transfers to other DS/DSi
recompilation projects, and where to start.

## Testing

```bat
ctest --test-dir build/release --output-on-failure
```

Run this in the same shell used for the build above, so `ctest` is on `PATH`.

The full suite is 22 tests on Windows (21 on Linux, without the Windows-only
`ui_smoke`); the reduced `KQ9E_BUILD_GAME=OFF` build runs fewer (it omits tests that
depend on the game/runtime/SDL targets, including `tcc`). Every configured test is
ROM-free (no game data):

`tcc`, `common`, `log_redaction`, `cia`, `zip`, `ra`, `aes`, `gx`, `input`, `native2d`, `mods`, `kq9e_layout`,
`game_language`, `i18n`, `settings`, `protocol`, `console_ui`, `desync_blocks`, `update_check`,
`relays`, plus `ui_smoke` (Windows) and the `melonds_patch` guard

`mods` covers the mod loader, BLZ/LZ11 codecs and NitroFS patching; `kq9e_layout` pins
the on-disk layout above; `protocol` covers the relay wire format and the mod hash.
`i18n` covers the interface translations: lookup and language switching, and a pass over every
registered table that fails on an empty translation, a mismatched `printf` specifier or a
duplicate key.

The `ui_smoke` test (Windows only) runs `FourSwordsRecomp` under SDL's dummy video and audio drivers, with no ROM and no display, and checks that it starts and completes SDL/ImGui initialisation (renderer created, start-up log line and `settings.ini` written) without crashing. It does not verify that the setup screen was reached, and it does not exercise gameplay.

## Interface

The UI uses a redesigned Four Swords-era theme (original art only) and an embedded PNG window
icon. Preferences has Video, Audio, Controls and General tabs in a fixed-size window; only the
tab content scrolls. General starts with a **Netplay name** field (16 characters, applied to online sessions immediately). The Online play window is restyled to match. Preferences → Audio groups
volume by kind — Volume (master), Music (including fanfares and jingles), Sound effects,
Low-health warning and Mute. The setup screen fits the default 514 px window, the Online play
dialogs keep a fixed width, and the app shows its version in Help > About (with the
clickable project link https://github.com/Shabbypenguin/FSAE-Recomp) and in the start-up log
line as 1.0.1, and in executable properties as 1.0.1.0.

Fonts: Selawik for body text, TeX Gyre Pagella Bold for headings and Inconsolata for
monospace. The fonts are bundled, so the UI does not read Windows fonts; see
`assets/fonts/SOURCES.md` for their sources and [NOTICE.md](NOTICE.md) for their licences.

Video filters (Preferences → Video → Filter): None, Sharp pixels, Smooth edges, CRT,
Scanlines (240p), LCD Grid (DSi Subpixel), Handheld Color (GBA LUT), LCD Grid + Handheld
Color, CRT Plus, Edge Smoothing and DS Colour. Scanlines and CRT place the dark band in the
lower part of each source row, so they show at exactly 2x window scale.

**Console UI (the default).** A controller-first, full-screen home screen in the original
storybook style, with four same-sized cards - **PLAY**, **ONLINE**, **PREFERENCES** and **QUIT**
(centered play triangle, globe, gear and exit door with arrow tip). Selection shows only in colour, gold and the gem: the
selected card takes its Link colour (Play green, Online red, Preferences blue, Quit violet).
Left/right moves the selection; the confirm/back buttons follow the last input device and the
controller family (South confirms and East goes back, swapped on Nintendo pads; PlayStation
labels are Cross/Circle/Square/Triangle), and keyboard/mouse use shows the bound keys (arrows,
default `X` select, `Z` back). With the mouse, click a card to choose it and hover (mouse moved)
to select it. Quit needs a hold: keep the confirm button (or the mouse button) held on the Quit
card for about 1.2 s while a ring fills. It is on by default on every platform. Turn it off for
the windowed desktop UI with the **Console UI** checkbox in Preferences > General, `console_ui = 0`
in `settings.ini`, or the environment variable `KQ9E_CONSOLE_UI=0` (`1` turns it back on; the value
is persisted to `settings.ini`). Building with `KQ9E_CONSOLE_UI_DEFAULT=OFF` makes a
windowed-by-default program instead. When console UI is on, the first-run Setup/ROM screen uses the same console UI
style (shared backdrop, panels, device-aware footer hints); the desktop keeps the existing
layout. When it is
enabled, the layout defaults to **Single screen** (top screen, main) — startup promotes
on a brand-new install with Console UI on, the Stacked default is promoted to Single screen and saved; an existing user's saved Stacked layout is kept;
Preferences → Video →
Screen layout offers Stacked / Side by side / Single screen / Large + small (two-screen parts
such as the DS file select can use Stacked to show both). The pad shortcuts above apply: `R3`
toggles the console Online page, pressing `L2`+`R2` switches between the two screens (persistent
toggle, Single screen layout only), and holding `Start`+`Select` for about 0.5 s returns to the home screen,
leaving any joined online room cleanly so peers are told. **PREFERENCES** (and `Start`/`F1` from
the Online rooms page or room view) opens a full-screen console Preferences screen - tabs Video,
Audio, Controls, General (shoulder buttons or bound L/R cycle tabs, D-pad selects, Left/Right
adjusts, A changes, B backs, mouse click) - and the desktop Preferences popup is used only when
`console_ui` is off. When Console UI is on, the launcher (home screen, and Online pages opened
from home) suspends the game and pauses audio - even while joined to a room and regardless of the
desktop 'Pause the game while menus are open' setting. Opening the Online overlay in game with R3
does not pause, so an active game/group keeps running. With `console_ui` off the desktop app is
unchanged: the game boots straight in, with the menu bar and `F2`/`F3`.

**Online in Console UI mode.** The **ONLINE** card (or `R3` in game) opens a full-screen
console Online page in the same storybook style, replacing the desktop Online play window in
console mode only (the desktop window is unchanged when `console_ui` is off). All console screens share the home backdrop (gradient, light sweep, gold frame with corner ticks). It shows the
selected relay (Name (host:port), and Connecting / Connected / Unreachable state - Connected only after the relay answers a room-list request; relays are changed only via the Relays dialog (X)) and a parchment rooms list (Room / Host / Players / Status): up/down
selects, confirm joins an open room, a locked room opens a password prompt, and the list refreshes
on open and about every 2 s (`No rooms yet: create one.` when empty). Rooms refresh with Select (controller) or R (keyboard). Footer pills (labelled for
the last input device, as on the home screen) are Join / Back / Refresh / Relays / Create / Prefs; Start/F1 opens the console Preferences screen (General tab). The parchment dialogs are a Relays manager (Use, Add, Edit,
Delete, Back; the add/edit form takes Name / Address / Port with validation), Create room (Room
name, Password - blank means open), and the locked-room Password prompt. Back/`Esc` cancels a
dialog first and only backs out of the page when no dialog is open; leaving the page clears dialog
state, and up/down move between form fields in the pressed direction. Create/join reports
`Not connected to a relay.`, the relay error, or `No response from relay.` after about 3 s, and
stays retryable. Text fields use SDL text input (an on-screen keyboard where the platform
provides one).

Once joined, the room view shows the room name with Host / Waiting / In game status, a SEATS
panel (each player's gem in their Link colour, name with You and Host markers, ping, and
relay/direct link type) and a CHAT panel (wrapped log; player lines are tinted in the speaker's
seat Link colour, system lines dim, `PageUp`/`PageDown` scroll, a hint naming the device's chat button (e.g. `Press Square to chat` on PlayStation, the bound key on keyboard): the chat
button starts typing, `Enter`/confirm sends, back/`Esc` cancels). The room view's text and
footer scale with the window. Footer keys (device-labelled as above) are Launch game, Chat,
Leave room, Home and Start/F1 = Prefs (opens the console Preferences screen on the General tab; console
input is paused while Preferences is open and `B`/`Esc` closes it). Launch game closes the
console UI and shows the game immediately while staying in the room (`R3` in game reopens the
room view), `B` returns to the home screen keeping the room joined, and `Y` opens a Leave room
confirmation. A dim guidance line reminds players to use the game's own multiplayer menu in game
to create or join a group.

**Update notices.** At launch the app makes one background check of the GitHub releases API
(`api.github.com/repos/Shabbypenguin/FSAE-Recomp/releases/latest`, a plain HTTPS GET with a
~4 s timeout, off the UI thread, once per run, sending nothing from the game or settings).
If a newer stable release exists, a gold **Update: vX** notice shows at the right of the
desktop menu bar, and **Update available: vX** shows at the top right of the console home
screen beside the version; clicking either opens the release page in your browser. Nothing is
downloaded. Offline or failed checks are silent, and prereleases and drafts are ignored.
Windows uses WinHTTP; Linux uses libcurl when it is available at build time, otherwise the
check is disabled.

## Where things are

| Path | What |
|---|---|
| `recompiler/` | `ntr-recomp`: ARM decoder, function discovery, C emitter |
| `runtime/` | The DS hardware model, guest CPU, threads, video, audio, networking |
| `kq9e/` | This game: application, hooks, mods, netplay, the frontend |
| `common/` | ROM parsing, compression codecs, AES, SHA-1, NitroFS patching |
| `tools/` | Packager, copyright guard, `rominfo`, mod asset tools |
| `tests/` | Unit tests |
| `docs/` | [Documentation index](docs/README.md): guides, testing procedures and measured notes |
| `ps5/` | PS5 title build script, SDL3 shim and branding/packaging helpers |
| `third_party/` | melonDS (vendored snapshot, patched at configure time), SDL3 (fetched at configure time from GitHub), Dear ImGui, TinyCC, rl-achievements (RetroAchievements SDK with rcheevos/cJSON), puff (inflate for zipped dumps) |

## Contributing

- Read [STATUS.md](STATUS.md) before starting: it says what is verified and what is not.
- **This is a git repository.** Take a snapshot of any file you might
  need to restore before editing it.
- Tests must never require a ROM.
- Run `python tools/check_no_game_data.py` before handing work over. It must report clean.
- Run `python tools/check_docs_links.py` after changing any documentation. It must report every link OK.
- Preserve the `[ARM7-WIN]` and `[MODS]` tags where they already exist.

## Credits

Built on [melonDS](https://github.com/melonDS-emu/melonDS) (GPL-3.0-or-later),
[SDL3](https://github.com/libsdl-org/SDL) (zlib) and
[Dear ImGui](https://github.com/ocornut/imgui) (MIT). Prior art:
[N64Recomp](https://github.com/N64Recomp/N64Recomp),
[ndsrecomp](https://github.com/RetroPortingToolKit/ndsrecomp), and ds-decomp.

## Legal

*Four Swords Anniversary Edition* is © Nintendo. This project is not affiliated with or
endorsed by Nintendo. Licensed under GPL-3.0-or-later; see [LICENSE](LICENSE) and
[docs/LEGAL.md](docs/LEGAL.md).
