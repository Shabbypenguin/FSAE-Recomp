# Packaging, setup and releases

Status: the Windows package is implemented in `tools/package.py` and is the documented build path in
[README.md](../README.md). The Linux target exists in the same script and in `CMakePresets.json`, but is
**not verified here** (the README calls Linux builds supported in code and unverified on this machine).
No package contains game code, game data or keys: `tools/check_no_game_data.py` is the repository guard,
and `tools/package.py` scans the staged tree before writing an archive.

## 0. Making a package

```
python tools/package.py windows
python tools/package.py windows --no-build                    # package the last build in build/pkg-windows
python tools/package.py linux                                 # Linux: tar.gz + AppImage from one build
python tools/package.py linux --no-build                      # package the last build in /build/pkg-linux
```

Release assets (named from `VERSION`, `<ver>`):

- `FourSwordsRecomp-<ver>-windows-x64.zip`
- `FourSwordsModkit-<ver>-windows-x64.exe` (standalone modkit exe, also inside the Windows zip)
- `FourSwordsRecomp-<ver>-linux-x64.tar.gz` (portable Linux build)
- `FourSwordsRecomp-<ver>-linux-x64.AppImage` (the same build as a single file)
- `FourSwordsRecomp-<ver>-ps5-PPSA98002.pkg` (bare FPKG, no zip)

Every build starts in the controller-first console UI (`KQ9E_CONSOLE_UI_DEFAULT=ON`); the windowed
desktop UI is one switch away (Preferences > General > **Console UI**, `console_ui = 0` in
`settings.ini`, or `KQ9E_CONSOLE_UI=0`).

`windows` configures a clean `build/pkg-windows` with the `release` preset, `-DKQ9E_PACKAGE=ON` and
`-DKQ9E_ROM=`, builds, and runs `ctest`
there.
It then copies `FourSwordsRecomp.exe` (its PDB is opt-in via `--with-pdb` and is not
copied by default), the standalone `FourSwordsModkit.exe` (built with PyInstaller, pinned
version `PYINSTALLER_VERSION` in `tools/package.py`, into `build/pkg-modkit-exe`; built
automatically, including with `--no-build`, if missing or outdated), `clang.exe`,
`lld-link.exe`, `ld.lld.exe` and clang's own headers from an LLVM install, plus `LICENSE`,
`NOTICE.md` and the licence texts, writes a `README.txt`, scans the stage for ROMs, saves
and generated game code, and produces `dist/FourSwordsRecomp-<version>-windows-x64.zip` plus the
standalone `dist/FourSwordsModkit-<version>-windows-x64.exe` (also inside the zip).

The packager pins LLVM 22.1.8 and will download and SHA-256-check that release into a cache if `--llvm-dir`
is not given. `--allow-llvm-version` is a development-only escape: it permits a locally installed LLVM of
another version, the script prints that reproducibility is not guaranteed in that case, and it is not part
of a release build.

For Windows the packager always builds with the LLVM it ships, regardless of any `clang-cl` on `PATH`, and
verifies this after configure: it reads `build/pkg-windows/CMakeCache.txt` and exits non-zero unless
`CMAKE_C_COMPILER`, `CMAKE_CXX_COMPILER`, `CMAKE_LINKER`, `CMAKE_RC_COMPILER` and `CMAKE_MT` all resolve to the
packaged tools. On success it prints `compiler check: <path> (the compiler the package ships)`. The same check
runs with `--no-build`, so a `build/pkg-windows` built by another compiler cannot be packaged. If `clang-cl` on
`PATH` resolves to a different file it warns, naming both paths and stating that the packaged one is used; a
differing `PATH` is normal, so this is informational, not an error. A Windows build attempted without an LLVM
exits with `a windows package must be built by the llvm it ships`.

`linux` runs in Docker (`kq9e-linux-build`, defined by `tools/docker/linux.Dockerfile`, Ubuntu 22.04 so the
binaries need no more than glibc 2.35): the preset is `linux-release` configured with
`-DKQ9E_CONSOLE_UI_DEFAULT=ON` in `/build/pkg-linux`, the executable is `FourSwordsRecomp`, and the staged
package holds it with `fonts/`, `toolchain/` (clang, lld, shared libraries and headers), `licenses/`,
`LICENSE`, `NOTICE.md`, `README_linux.txt` and `recomplauncher.json`. `xvfb-run` is used for the tests.
One build is written out twice:

- `dist/FourSwordsRecomp-<version>-linux-x64.tar.gz`: the stage under one top-level folder, symlinks and
  executable bits kept. Extract it into a writable folder (not a read-only location) and run
  `./FourSwordsRecomp`.
- `dist/FourSwordsRecomp-<version>-linux-x64.AppImage`: the same files as an AppDir
  (`usr/bin/FourSwordsRecomp` with `fonts/` and `toolchain/` beside it, which is where the program looks
  for them; licences in `usr/share/doc/kq9e/`; `AppRun`, `FourSwordsRecomp.desktop`, the icon and
  `recomplauncher.json` at the AppDir root), packed by `/opt/appimagetool` with the type-2 runtime from the
  image. The AppImage mount is read only, so a standalone run needs a writable data folder:
  `--data <folder>` or `RECOMPLAUNCHER_DATA` (RecompLauncher passes `--data` itself).

`--no-build` repackages `/build/pkg-linux`. `--variant` is accepted and ignored (it prints a note): there is
one Linux build again. `--smoke` is disabled (no verified boot test). The Linux details above are read from
`tools/package.py`; they have not been exercised on the development machine.

The PS5 title is assembled by `ps5/build-title.sh` inside the `pokemmo-ps5-buildenv` image
(uses SDL3 3.4.18 headers; runs `ps5/gen_sources.py` to reproduce CMake-generated files without
cmake; builds the frontend, engine, melonDS and TinyCC for the PS5 toolchain). Output:
`build/ps5/PPSA98002/dist/PPSA98002/` (`eboot.bin`, `sce_module/libc.prx`,
`sce_sys/param.json|icon0.png|pic0.dds|pic1.dds|keystone`). The FPKG is built with `fpkg-cli`
(PSVIETHOA-FPKG-Builder v3.2.0): `fpkg-cli build --source build/ps5/PPSA98002/dist/PPSA98002 --output <dir>`.
The release workflow renames the produced package to `FourSwordsRecomp-<ver>-ps5-PPSA98002.pkg`.
`ps5/branding/keystone` is a generated placeholder (not a Sony key).

`.github/workflows/build.yml` builds and runs the tests for Linux, Windows and PS5 (no artifacts uploaded);
release packaging is in `.github/workflows/release.yml`, which runs on a
`v<ver>` tag (the tag must match `VERSION`) and drafts a release with the five assets and
`SHA256SUMS.txt`. Nothing is published until that draft is released manually.

## 1. Goal

A release download that contains **no game code, no game data and no keys**: only our runtime, UI, the
recompiler and a way to build the game. The player supplies their own Four Swords Anniversary Edition
dump (USA `KQ9E` or Europe `KQ9V`, as `.nds`/`.srl`/`.dsi`, an unencrypted `.cia`, or a `.zip`
containing one of those; `.7z` and other archives must be extracted first, and an encrypted
`.cia` must be decrypted by the player) once; setup
verifies it, keeps a copy, generates C from it and compiles a game module locally.
An update that does not change the generated code does not ask for setup again.

This is the shipped state, not a plan: `kq9e/CMakeLists.txt` embeds the config files (`functions.txt`,
`arm7.txt`, `labels.txt`, `hooks.txt`, `regions.txt`) and `ntr/recomp.h` into `FourSwordsRecomp.exe`, and
`kq9e/setup.cpp` runs the recompiler and links `kq9e_game.dll` on the player's machine. The recompiled
game is a module loaded at run time, not code linked into the distributed executable.

## 2. Current behaviour (verified in the tree)

| Topic | What the repository shows |
|---|---|
| Platforms | Windows build/package path is documented in README.md. A portable Linux tar.gz and AppImage exist (`linux-release` preset, `package.py linux`) but are not verified here. PS5 beta title (`PPSA98002`) builds/installs/runs on console, boots into gameplay, and has verified online rooms and a PC↔PS5 two-player session; it is a beta, not a final release. No macOS target. |
| Compile step | `setup.cpp` compiles the generated C with clang at `-O1`, freestanding (`-DNTR_GAME_MODULE=1`), and links a shared library with lld. `--target ps5` (`--setup-only` only) instead compiles for `x86_64-unknown-freebsd` and links with the bundled `ld.lld` into `ps5/game/` (`kq9e_game.elf`, `rom.nds`, `manifest.ini`); the normal `game/` Windows output is unchanged. |
| ROM | Two supported dumps: USA, game code `KQ9E`, 14,496,768 bytes, identity SHA-1 `8d77ab26c662a587d7cdebeffea4f512539ee0d6`, file SHA-1 `e0a0086df319f4a921111083fbea18a66527a801`; Europe, game code `KQ9V`, 14,848,000 bytes, identity SHA-1 `aca4b2fd6fd8b212ab7bc29703b138206dea4600`, file SHA-1 `f151325756b6804d5c27e20ab8e70fe69239cbbf` (README.md). Accepted as `.nds`, `.srl`, `.dsi`, an unencrypted `.cia`, or a `.zip` containing one of those (`.7z` and other archives must be extracted first); an encrypted CIA is reported with a message asking the player to decrypt it with their own tools, and no keys are ever handled. A modcrypt/secure-area-removed dump is normalised to the console form before the check. The game language is chosen in setup or Preferences and saved in `settings.ini` (USA: En/Fr/Es; Europe: En/Fr/De/It/Es), and mixed-language rooms are allowed; its per-region config is in `kq9e/config/eu/` (addresses only, generated by `tools/make_eu_config.py`; see [kq9e-eu-port.md](research/kq9e-eu-port.md)). |
| Executable | `FourSwordsRecomp.exe`; the recompiler is linked into it, so there is no separate recompiler program for players. |
| Setup UI | An ImGui setup screen inside the application (`kq9e/app.cpp`), with a native file dialog. A dump chosen in the dialog, dropped on the window, or given as a command-line ROM path is checked first; the screen then shows a **Ready to build** confirmation with the detected dump and the languages it supports, and the recompile starts only when **Build** is pressed. Unattended: `FourSwordsRecomp.exe --setup-only <rom-or-cia> [--language <id>]` builds and exits, and `--setup-and-run <rom-or-cia>` then starts the game. |
| Data location | Everything lives beside the executable: `game/`, `saves/`, `settings.ini`, `logs/` (the last 10 `log-<pid>.log` files, one per running instance, truncated at start and each capped at 2 MiB - the current run's file is never pruned - plus `ntr-fatal.log`, truncated at start when oversized; credential-style values and absolute paths in both logs are redacted to `<redacted>` / `<path>` by the shared scrubber), `mods/`. There is no per-user AppData directory and no `portable.txt` mode. |
| Rebuild trigger | `game/manifest.ini` records `format`, `generator`, `region`, `abi`, `rom_plain_sha1`, `rom` and `module`; `generator` hashes the recompiler revision, ABI version, embedded config and module header. The generated module also embeds its ROM SHA-1 and config id (module ABI version 3) and the runtime checks them at startup; a mismatch is reported as a message instead of crashing. A manifest or identity mismatch asks for setup again — from an earlier build, Setup rebuilds the rejected `game/` folder once from the kept `game/rom.nds` copy. |
| Updates | Notice only (`kq9e/update_check.cpp`): one background GitHub releases check at launch; a newer stable release shows a clickable notice (desktop menu bar / console home screen). Nothing is downloaded and there is no self-replacement. Windows uses WinHTTP; Linux uses libcurl when available at build time, otherwise the check is disabled. |
| Licence | GPL-3.0-or-later; `NOTICE.md` carries the notices. |

## 3. Shape of the solution

```
release download                       beside FourSwordsRecomp.exe
├── FourSwordsRecomp.exe  host: window, ├── game/manifest.ini, game/rom.nds
│   runtime, UI, recompiler             └── game/kq9e_game.dll (generated, never shipped)
├── toolchain/bin/        clang + linker├── saves/kq9e.sav, saves/backups/
└── LICENSE, NOTICE.md, README.txt      ├── settings.ini, logs/
                                        └── mods/   (optional, user-installed)
```

- **Game module.** The generated code becomes a shared library (`kq9e_game.dll` on Windows,
  `libkq9e_game.so` on Linux, `libkq9e_game.dylib` on macOS - see `kq9e/paths.cpp`). It is freestanding:
  setup compiles it with `-ffreestanding -nostdlibinc -DNTR_GAME_MODULE=1` and links with `/dll /noentry
  /nodefaultlib`. `kq9e/module_loader.cpp` loads it and receives the guest code table. The
  `--setup-only ... --target ps5` path instead links a freestanding x86-64 FreeBSD ELF
  (`ps5/game/kq9e_game.elf`, exporting `ntr_game_load`, zero undefined symbols, `R_X86_64_RELATIVE`
  relocations only) plus `ps5/game/rom.nds` and `ps5/game/manifest.ini`; the normal `game/` output is unchanged.
- **Cache key.** `game/manifest.ini` is written by setup after a successful build. `generator_id()` in
  `kq9e/setup.cpp` SHA-1s the recompiler revision, `NTR_ABI_VERSION`, the embedded config files and
  `ntr/recomp.h`, and keeps the first 8 hex digits. The generated module also embeds the ROM SHA-1 and
  config id (module ABI version 3, `ntr/recomp.h`); the runtime checks them at startup and reports a
  mismatch as a message instead of crashing. The kept ROM copy is reused when only the generator
  changes.
- **ROM at runtime.** The kept copy at `game/rom.nds` is in the console form (modcrypt on); the runtime
  reads game data from it. A plain dump is encrypted back before it is kept, and a modcrypt-removed copy
  is generated into a work folder for the recompiler (`setup.cpp`).
- **Failure handling.** Setup reports progress and errors on the console (`[setup]` lines) and in the
  setup screen; a failure returns an error string and leaves the previous module in place, because the
  newly built module is only swapped in after the build succeeds.

### The setup screen

There is no separate wizard window. On launch `app.cpp` calls `kq9e::setup::check(base)`; if the manifest
does not match or the ROM copy is missing, the in-app setup screen offers the native file dialog. Choosing
a dump (in the dialog, dropped on the window, or passed as a ROM path on the command line) verifies it,
then shows a **Ready to build** confirmation naming the detected dump and the languages that dump
supports; pressing **Build** starts the build. When the kept ROM copy is still present but the manifest
no longer matches (an update from an earlier build), Setup instead rebuilds once from `game/rom.nds`
without asking again. The build then recompiles, compiles and links, writes the manifest and boots the
game behind the window; a failure keeps its message on screen. Unattended setup is
`FourSwordsRecomp.exe --setup-only <rom-or-cia> [--language <id>]` (build and exit) or
`--setup-and-run <rom-or-cia>` (build, then start the game); `--mods-dir` (alias `--mods`) remains the
option for mods (README.md).

### Update check

At launch the app makes one background check of the GitHub releases API
(`api.github.com/repos/Shabbypenguin/FSAE-Recomp/releases/latest`): a plain HTTPS GET with a ~4 s
timeout, off the UI thread, once per run, sending nothing from the game or settings. If a newer
stable release exists, a gold notice shows in the desktop menu bar (`Update: vX`) and at the top
right of the console home screen (`Update available: vX`); clicking opens the release page. Nothing
is downloaded, offline/failed checks are silent, and prereleases/drafts are ignored. Windows uses
WinHTTP; Linux uses libcurl when available at build time, otherwise the check is disabled. The
release workflow still creates draft releases; the app only ever sees a published latest release.

### Console UI builds

The controller-first console UI is the default on every platform (`KQ9E_CONSOLE_UI_DEFAULT` is `ON` in
`CMakeLists.txt`, and the Linux packager passes it explicitly). Turn it off for the windowed desktop UI
in Preferences > General > **Console UI**, with `console_ui = 0` in `settings.ini`, or with
`KQ9E_CONSOLE_UI=0` (persisted to `settings.ini`; `=1` turns it back on). Configuring with
`-DKQ9E_CONSOLE_UI_DEFAULT=OFF` builds a windowed-by-default program instead. In console mode the
first-run Setup/ROM screen uses the same console UI
style (shared backdrop, panels, device-aware footer hints), and the ONLINE card opens the
console Online pages (rooms, relays, room view/chat), which replace the desktop Online play
window; with `console_ui` off, the desktop app — including that window — is unchanged. See
[ARCHITECTURE.md](ARCHITECTURE.md).

## 4. Compiler choice

What is verifiable in this tree:

- `kq9e/CMakeLists.txt` builds the dev-mode game module at `/O1` (`-O1` on non-MSVC).
- `kq9e/setup.cpp` compiles generated sources at `-O1`, in parallel, with the clang found beside the
  program (`toolchain/bin`) or on PATH while developing; it links with lld (`/dll /noentry /nodefaultlib`
  on Windows).
- `tools/package.py` bundles `clang.exe`, `lld-link.exe` and `ld.lld.exe` (or their Linux equivalents) and clang's own
  headers. The exact size of this bundle has not been measured here.

There is no small-C-compiler path; libtcc is not used.

## 5. Prior-art notes

Research on other recompilation projects (Zelda 64: Recompiled, UnleashedRecomp, Dusklight, Ship of
Harkinian, sm64coopdx) is recorded in [RESEARCH.md](research/RESEARCH.md). No current behaviour is claimed from it.

## 6. Packaging and releases

| Platform | Package | Notes |
|---|---|---|
| Windows x64 | zip with `FourSwordsRecomp.exe`, `FourSwordsModkit.exe`, `toolchain/`, `LICENSE`, `NOTICE.md`, licence texts (in `licenses/` beside the program) and `README.txt` | Built on Windows. `FourSwordsModkit.exe` is the standalone modding tool (PyInstaller, pinned version in `tools/package.py`); no Python install needed. Extract to a writable folder, not Program Files: the program writes the ROM copy, generated module, saves and settings beside itself. Unsigned binaries trigger SmartScreen/antivirus warnings. |
| Linux x64 | portable tar.gz and AppImage (`tools/package.py linux`) | `FourSwordsRecomp-<ver>-linux-x64.tar.gz` and `FourSwordsRecomp-<ver>-linux-x64.AppImage`, both from one build (console UI by default). Implemented in Docker; experimental and not boot-tested on the development machine. Extract the tar.gz into a writable folder so setup can write `game/` beside the binary; the AppImage now stores the game, saves and settings in a per-user writable folder ($XDG_DATA_HOME/FourSwordsRecomp or ~/.local/share/FourSwordsRecomp) itself, so no `--data` flag is needed (override with `--data <folder>` or `RECOMPLAUNCHER_DATA`). Licence texts are in `licenses/` beside the program (`usr/share/doc/kq9e/` in the AppImage). |
| PS5 (beta) | FPKG (`ps5/build-title.sh` + `fpkg-cli`) | `FourSwordsRecomp-<ver>-ps5-PPSA98002.pkg` (bare FPKG). Title `PPSA98002`. Builds/installs/runs on PS5, boots into gameplay, and has verified online rooms and a PC↔PS5 two-player session over the relay; it is a beta, not a final release. User supplies own ROM via the app's LAN upload page. |
| macOS | none | `setup.cpp` has a dylib link branch, but there is no package target and no verified build. |

The workflow (`.github/workflows/release.yml`, on a `v<ver>` tag matching `VERSION`) builds the
release assets, checks the Windows package holds no game data (`tools/package.py` scanning plus the
guard), writes `SHA256SUMS.txt`, and creates a **draft** pre-release with the five assets (Windows
zip, standalone modkit exe, Linux tar.gz, Linux AppImage, PS5 FPKG). It never receives a ROM. Nothing is
published until the draft is released manually.

## 7. Linux and Steam Deck work this implies

`CMakePresets.json` has a `linux-release` preset and `tools/package.py` can build a self-contained portable
Linux package (tar.gz and AppImage) in Docker, but the development machine only verifies the Windows
path. The Linux packages are experimental and not boot-tested here. One build serves desktop and
handheld alike: it starts in the controller-first console UI (`KQ9E_CONSOLE_UI_DEFAULT=ON`, which suits
SteamOS/Steam Deck), and a desktop player turns Console UI off in Preferences > General. Unverified on Linux: setup with a real ROM, the screen
filters (they require a Vulkan driver), and Steam Deck/Game Mode operation. The Four Swords app uses Dear
ImGui on SDL3's renderer and keeps its files beside the executable.

## 8. Open questions

1. Code signing for Windows: no decision is recorded in this tree; the package is unsigned.
2. NOTICE/licence audit: `NOTICE.md` lists each shipped component and its licence; the texts copied by
   `tools/package.py` into `licenses/` (beside the program, in both Windows and Linux packages) include
   melonDS, SDL3, Dear ImGui and LLVM, plus the repository's own `LICENSE`/`NOTICE.md`, and the extracted
   texts collected in the repository `licenses/` folder.
3. Cross-region rooms: USA and Europe are both supported, but rooms are tagged per region, so a
   USA and a Europe player still cannot share a room — the game's own wireless layer filters
   by a game ID that differs between regions; cross-region play is impossible for now.
4. Bundle size and Linux/Steam Deck verification: not measured here.

## 9. Work breakdown (current state)

1. Loadable game module built from the player's dump: done (`kq9e/setup.cpp`, `kq9e/module_loader.cpp`;
   `kq9e/CMakeLists.txt` for the dev-mode module).
2. Compile step, manifest and rebuild rules: done (`kq9e/setup.cpp`, `game/manifest.ini`).
3. In-app setup screen with a native file dialog, a **Ready to build** confirmation before building, and
   unattended `--setup-only` / `--setup-and-run` modes: done (`kq9e/app.cpp`). No gamepad-only file
   browser; no "run setup again" entry.
4. Update check and banner: done (`kq9e/update_check.cpp`; notice only, nothing downloaded).
5. Windows/Linux packages and draft-release workflow: implemented (`tools/package.py`,
   `.github/workflows/build.yml`, `.github/workflows/release.yml`); the Linux tar.gz and AppImage are experimental and
   not boot-tested here. Release drafts attach the five assets + `SHA256SUMS.txt`.
6. PS5 title/FPKG: assembled by `ps5/build-title.sh` and packaged with `fpkg-cli` (beta;
   runs on console with verified online rooms and a PC↔PS5 two-player session; not a final release).
7. Copyright guard and package scan: done (`tools/check_no_game_data.py`, `tools/package.py scan`).
