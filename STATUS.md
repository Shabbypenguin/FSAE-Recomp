# Status

Version **0.6.0** (`VERSION`). Release assets (named from `VERSION`): `FourSwordsRecomp-<ver>-windows-x64.zip`,
`FourSwordsModkit-<ver>-windows-x64.exe` (also inside the Windows zip),
`FourSwordsRecomp-<ver>-linux-x64.tar.gz` and `FourSwordsRecomp-<ver>-linux-x64.AppImage` (one Linux build,
shipped twice), and `FourSwordsRecomp-<ver>-ps5-PPSA98002.pkg` (PS5 FPKG). Every build starts in the
controller-first Console UI; Preferences > General turns it off for the windowed desktop UI. Packages
contain no game data and no keys; the player supplies their own dump.

## Verified at this build

| Check | Result |
|---|---|
| `ctest --test-dir build/release` | **22/22** pass on Windows (the full suite is 21 tests on Linux, without the Windows-only `ui_smoke`; every configured test is ROM-free), including the `native2d` golden pixels, the `console_ui` and `update_check` tests, the `tcc` smoke, and the `melonds_patch` guard |
| Reduced build (`KQ9E_BUILD_GAME=OFF`, release preset) | fewer tests run (the reduced set configured when the game targets are omitted; `tcc`/`native2d`/`mods`/`settings`/`ui_smoke`/`relays` depend on game/SDL targets) |
| Copyright guard (`tools/check_no_game_data.py`) | clean over **1,370** files |
| Docs links (`python tools/check_docs_links.py`) | **106 OK** |
| melonDS patch reverse-check | clean against base `48afbe4`; the vendored melonDS gained only a notification hook for channel-enable writes (the patch is zero-context, so the checker uses `--unidiff-zero`) |
| Linux packages (build image) | one build, packed as tar.gz and AppImage; the Linux suite is 21 tests (no Windows-only `ui_smoke`); not boot-tested on hardware (the tar.gz/AppImage split is new and has not been run on the build host yet) |
| Public relay | redeployed 2026-12-17 from the current source (protocol 5, bounded status page); two-player password-room join and lockstep PASS over it |
| USA state-hash baseline | reproduces byte for byte (4,240 records, sha256 `9BE8CBCE99A25734A0919492F52DD47FBC5E845C6A38161C7CC36DB6A260430C`) |
| Audio gains at 100% | bit-identical output; the per-group gains are host settings, never part of savestates or the desync hash |
| Mixed-language netplay through the public relay | USA/Europe pairs and an EU four-player en/fr/de/it session verified with **0** differing desync regions |

## What works

- Boots through the title screen, file select and the multiplayer lobby into the Chambers of
  Insight, in single player and online, from a USA or Europe dump.
- Two-player online play over a relay or a direct connection. This release is delay-based
  lockstep: rollback netcode exists in the engine but is disabled here and its Preferences
  control has been removed (headless tests enable it with `KQ9E_NET_ROLLBACK=1` /
  `tools/netplay-test.ps1 -Rollback`; legacy `rollback = auto` in `settings.ini` is ignored).
- USA and Europe game-language selection is saved in `settings.ini`. Mixed-language rooms are
  allowed: the desync check ignores the language-text blocks (15 USA / 14 Europe, plus shared
  block 8489) and the sprite-attribute (OAM) shadow tail. Verified over the public relay with
  USA/Europe pairs and an EU four-player en/fr/de/it session (**0** differing regions).
- Preferences → Audio groups volume by kind: Volume (master), Music (including fanfares and
  jingles), Sound effects, Low-health warning (the repeating low-health heartbeat beep, scaled
  on top of Sound effects; default 100, never muted by default) and Mute. Gains are host
  settings with a short click-free ramp; unresolved channels fall back to master volume.
- Keyboard and gamepad input, four screen layouts and ten screen filters plus None (Sharp
  pixels, Smooth edges, CRT, Scanlines (240p), LCD Grid (DSi Subpixel), Handheld Color
  (GBA LUT), LCD Grid + Handheld Color, CRT Plus, Edge Smoothing, DS Colour).
- Console UI mode, on by default on every platform (`KQ9E_CONSOLE_UI_DEFAULT=ON`; switch it off with
  the Preferences > General checkbox, `console_ui = 0` in `settings.ini`, or `KQ9E_CONSOLE_UI=0`,
  persisted back to `settings.ini`): a controller-first full-screen home screen with PLAY /
  ONLINE / PREFERENCES / QUIT cards (selection in Link colours, footer hints follow the last input
  device/controller family, mouse click/hover-select, hold confirm ~1.2 s on Quit). In game `R3`
  toggles the console Online page, pressing `L2`+`R2` switches between the two screens (persistent toggle, Single
  screen layout only), and holding `Start`+`Select` ~0.5 s returns home leaving any joined room
  cleanly. The launcher (home/Online pages opened from home) suspends the game and pauses audio
  while Console UI is on; the in-game R3 overlay does not pause. **PREFERENCES** and `Start`/`F1`
  (from Online rooms/room view, General tab) open a full-screen console Preferences screen
  (Video/Audio/Controls/General; Video has a Screen layout choice: Stacked / Side by side / Single
  screen / Large + small, default Single screen; L/R or shoulders cycle tabs, D-pad selects,
  Left/Right adjusts, A changes, B backs) - the desktop Preferences popup is used only when
  `console_ui` is off. The console Online page (relay/rooms, Relays/Create/Password dialogs, refresh
  Select/R) and room view (seats/chat, Launch game / Leave room / Home, Start/F1 = Prefs) replace
  the desktop Online window in console mode only. The first-run Setup/ROM screen follows the
  console UI style when console mode is on (shared backdrop, panels, device-aware footer hints).
  See [README.md](README.md) Interface and [ARCHITECTURE.md](docs/ARCHITECTURE.md).
- Update notices: one background GitHub releases check at launch (plain HTTPS GET, ~4 s
  timeout, off the UI thread, once per run, nothing from the game or settings sent). A newer
  stable release shows a gold notice in the desktop menu bar and in the console UI beside the
  version; clicking opens the release page. Nothing is downloaded, failed/offline checks are
  silent, and prereleases/drafts are ignored (Windows WinHTTP; Linux libcurl when available
  at build time, otherwise disabled).
- Redesigned Four Swords-era UI with bundled fonts; Preferences is fixed-size with only the
  tab content scrolling. The setup screen fits the default 514 px window and the Online play
  dialogs keep a fixed width. The app shows its version in Help > About (with the
  clickable project link https://github.com/Shabbypenguin/FSAE-Recomp) and in the start-up log line as 0.6.0,
  and in executable properties as 0.6.0.0.
- Setup: choosing a dump (file dialog, drag-and-drop or command line) shows a
  **Ready to build** confirmation with the detected dump and the languages it supports;
  pressing **Build** starts the recompile. Unattended:
  `FourSwordsRecomp.exe --setup-only <rom-or-cia> [--language <id>]` builds and exits, and
  `--setup-and-run <rom-or-cia>` then starts the game.
- PS5 beta port (title `PPSA98002`, "Four Swords Recomp"): `ps5/build-title.sh` assembles the
  title in the `pokemmo-ps5-buildenv` image (SDL3 3.4.18 headers, `ps5/gen_sources.py` for
  CMake-generated files, frontend/engine/melonDS/TinyCC built for the PS5 toolchain). Output
  `build/ps5/PPSA98002/dist/PPSA98002/` (`eboot.bin`, `sce_module/libc.prx`,
  `sce_sys/param.json|icon0.png|pic0.dds|pic1.dds|keystone`), packaged as an FPKG with
  `fpkg-cli`. `ps5/sdl3_shim/` provides the SDL3 compatibility layer (core/window/timers/
  events/gamepad via scePad/DualSense touchpad, GL-backed SDL_Renderer on ps5-opengl EGL/GL
  3.3 core, audio over sceAudioOut, libc compatibility shims). On-console flow: the app serves
  a small HTTP ROM upload page on the LAN (port 8099: `/`, `PUT /upload/<name>`, `/log`,
  `/debug`; `kq9e/rom_server.*`), validates the ROM, recompiles on the console, and compiles
  generated C in memory with vendored TinyCC (`third_party/tinycc`); no PC toolchain needed.
  On FPKG installs the writable folder is `/download0/root/fsaerecomp/` (fixed file
  names/`latest.txt` manifest, no directory listing). The title builds, installs and runs on a
  PS5 (fw 13.60, kstuff) and now also has an on-screen keyboard for text fields and chat.
  Online rooms (create/join, chat) and a PC joining the PS5's room for a two-player session over
  the relay have been verified. `ps5/branding/keystone` is a generated placeholder.
- **Updating from an earlier build.** The generated module embeds its ROM SHA-1 and config
  id (module ABI version 3) and the runtime checks them at startup; a mismatch is shown as
  a message instead of crashing. A `game/` folder from an earlier version is rejected and
  Setup rebuilds it once from the kept `game/rom.nds` copy (re-choose your dump if that
  copy is missing). `--setup-only` is the unattended rebuild path.
- Mods: NitroFS overrides and per-entry archive patches.
- Savestates in melonDS's format, so a save moves between this and other DS emulators.

Eight subsystems are implemented natively and enabled by default: scheduler, audio, LCD,
timers, RTC, DMA, SPI and IPC. `NTR_<NAME>=melonds` hands any one back to melonDS, and
`NTR_LEGACY=1` reverts all of them. The emulator core is built without the melonDS ARM
JIT: `third_party/CMakeLists.txt` compiles an explicit source list with no ARM JIT emitter
and does not define `ENABLE_JIT`, so upstream melonDS CMake's `ENABLE_JIT` default does not
describe this build. The game's ARM9 and ARM7 code runs as recompiled native code.
[ARCHITECTURE.md](docs/ARCHITECTURE.md) describes the seam;
[RECOMP_FORKING.md](docs/RECOMP_FORKING.md) explains how to reuse it on another game.

## Not yet verified

- **The 4-player warp route.** The four-player lobby, join and the fairy conversation work,
  but the warp route is still not solved.
- **Direct connections.** Proven on loopback, on two local machines and in the owner's own
  real-network tests; wider coverage is welcome.
- **Europe on real networks.** The Europe build has been run on loopback and through the
  public relay with local peers (including four players in four languages), but not between
  two separate machines on separate connections.
- **Linux and Steam Deck.** A `linux-release` preset and a self-contained portable Linux
  package (tar.gz and AppImage) exist, but the Linux build has not been boot-tested here.
  The Linux packages are experimental and not verified on this machine. Windows is the
  supported, verified package.
- **Cross-region rooms.** USA and Europe players still cannot share a room: the game's own
  wireless layer filters by a game ID that differs between regions, so cross-region play is
  impossible by design for now.

## Known limitations

Six numbered limitations, plus five short residual limits, are recorded in
[KNOWN_ISSUES.md](docs/KNOWN_ISSUES.md). The most player-visible is that rollback is disabled
in this release (the engine keeps it for headless tests only), so every online session runs
on the delay-based path.

## Where to go next

- [README.md](README.md) — build and run.
- [docs/ROADMAP.md](docs/ROADMAP.md) — milestones and what remains.
- [docs/KNOWN_ISSUES.md](docs/KNOWN_ISSUES.md) — beta limitations.
- [docs/LEGAL.md](docs/LEGAL.md) — copyright policy: no game data ships.
