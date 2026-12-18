# Architecture

> Status: describes the code in this tree. The product here is **Four Swords Anniversary Edition** only.
> See [STATUS.md](../STATUS.md) for what is verified, and [ROADMAP.md](ROADMAP.md) for what is left.

## 0. Goals

| Goal | How it is done here |
|---|---|
| Native PC executable, not an emulator for the whole console | Static recompilation of the game's ARM9 and ARM7 code to C, compiled on the player's PC; melonDS models the DS/DSi hardware only. |
| No copyrighted material in the repository | The player supplies a USA (`KQ9E`) or Europe (`KQ9V`) dump; all game-derived files are generated locally. `tools/check_no_game_data.py` guards commits and packages. See [LEGAL.md](LEGAL.md). |
| Two screens on one window | Layouts in `kq9e/app.cpp`: stacked, side-by-side, single screen, and large + small; screens can be swapped. |
| Native 2D rendering | `RuntimeOptions::video.renderer` defaults to `Renderer::Native2D` in `kq9e/app.cpp`; `NTR_RENDERER=melonds` selects melonDS's software renderer for comparisons. |
| Screen filters | `kq9e/screen_filter.cpp`: None, Sharp pixels, Smooth edges, CRT, Scanlines (240p), LCD Grid (DSi Subpixel), Handheld Color (GBA LUT), LCD Grid + Handheld Color, CRT Plus, Edge Smoothing and DS Colour, on SDL's GPU renderer when a Vulkan driver is present. |
| Online multiplayer | The game's wireless layer is replaced by a native WM service, a lockstep DataSharing service and a small relay; rollback exists in the engine but is disabled in this release (test-only via `KQ9E_NET_ROLLBACK=1`). No WFC revival servers are used. |
| Mods | NitroFS overrides and per-entry archive patches from `mods/`; the mod-set hash is announced in rooms. |
| Controller and keyboard play | SDL3 input, rebindable in Preferences; the bottom screen accepts mouse touches. |

**Not implemented in this product**: widescreen, 4K rasterisation, 30→60 fps frame interpolation, stable
textures, texture smoothing, Wi-Fi Connection servers and Wii cutscenes. The runtime still carries some
engine code behind those features; none of it is exposed by `kq9e/`.

## 1. High-level picture

```
               ┌──────────────────────── FourSwordsRecomp.exe ─────────────────────────┐
 user's dump ─► │ setup.cpp: verify KQ9E, keep game/rom.nds, run ntr-recomp             │
               │              ── generated C ─► clang + lld ─► game/kq9e_game.dll      │
               │                                                                      │
               │ app.cpp: SDL3 window, Dear ImGui menus, settings, saves, mods         │
               │        │                                                             │
               │        ▼                                                             │
               │ module_loader.cpp loads the module; ntr-runtime executes guest code   │
               │        │                                                             │
               │        ▼                                                             │
               │ ntr-runtime: guest CPU and fibers · IRQ/timers/DMA · memory · melonDS │
               │             ARM7, GPU, SPU, card, RTC, SPI · native 2D path · savestate│
               │        ▲                                                             │
               │ kq9e_hooks.cpp + netplay/: WM stand-in, lockstep, relay, rollback    │
               └──────────────────────────────────────────────────────────────────────┘
```

## 2. Repository layout

```
.
├── CMakeLists.txt, CMakePresets.json   # release/debug presets (Ninja, clang-cl on Windows)
├── recompiler/        # ntr-recomp: ARM decoder, function discovery, C emitter (library + CLI)
├── runtime/           # game-agnostic DS/DSi runtime; public seam include/ntr/runtime.hpp
│   ├── include/ntr/   # runtime.hpp, recomp.h, nitro.h (rom.hpp lives in common/include/ntr/)
│   └── src/           # guest CPU, fibers, melonDS platform, native2d, savestate paths
├── kq9e/              # the product: app.cpp, headless.cpp, setup.cpp, hooks, mods,
│   │                 #   module_loader.cpp, screen_filter.cpp, online_ui.cpp, paths.cpp
│   ├── config/        # functions.txt, arm7.txt, labels.txt, hooks.txt, regions.txt (addresses only); eu/ = Europe set, addresses only
│   ├── netplay/       # wm_net.cpp, net_client.cpp, protocol.hpp, relay_main.cpp
│   └── shaders/       # GLSL for the screen filters
├── common/src/        # ROM parsing, AES, SHA-1, BLZ/LZ11, NitroFS patching, process
├── tools/             # package.py, check_no_game_data.py, rominfo, mod asset tools,
│   │                 #   netplay-test.ps1
├── tests/             # 22 tests in the full Windows build (21 on Linux), every configured test ROM-free
├── third_party/       # melonDS (vendored snapshot), SDL3, Dear ImGui; patches under kq9e/patches/
└── docs/
```

**Supported dumps.** Four Swords Anniversary Edition (DSiWare), USA (`KQ9E`, 14,496,768 bytes,
identity SHA-1 `8d77ab26c662a587d7cdebeffea4f512539ee0d6`, file SHA-1
`e0a0086df319f4a921111083fbea18a66527a801`) and Europe (`KQ9V`, 14,848,000 bytes, identity SHA-1
`aca4b2fd6fd8b212ab7bc29703b138206dea4600`, file SHA-1 `f151325756b6804d5c27e20ab8e70fe69239cbbf`)
([README.md](../README.md)). A plain dump and one with modcrypt/secure area removed are both
accepted and normalised by setup; `.nds`, `.srl`, `.dsi` and unencrypted `.cia` files are accepted,
as is a `.zip` containing one of those (`.7z` and other archives must be extracted first; an
encrypted `.cia` must be decrypted by the player with their own tools; no keys are handled).
The game language is chosen in setup or Preferences (USA: English, French, Spanish; Europe:
English, French, German, Italian, Spanish), saved in `settings.ini` and applied when the game
next starts; mixed-language rooms are allowed (see [NETPLAY.md](NETPLAY.md)). Per-region
configuration lives in `kq9e/config/` (USA) and `kq9e/config/eu/` (Europe,
addresses only; generated by `tools/make_eu_config.py`, see [kq9e-eu-port.md](research/kq9e-eu-port.md)).

## 3. Recompiler (`ntr-recomp`)

**Input.** The decompressed ARM9 binary, autoload segments, overlays and ARM7 modules, extracted from the
player's own dump. `kq9e/config/functions.txt`, `arm7.txt`, `labels.txt`, `hooks.txt` and `regions.txt`
hold addresses, names and hook points - no game code. They are embedded into the executable for setup and
passed to the recompiler.

**Pipeline.** Function discovery seeded by `functions.txt`; ARM/Thumb decoding; one C function per guest
function operating on a `CPUState`; direct calls for `BL`, indirect calls through the runtime dispatcher;
overlays emitted into their own units; `SWI` to BIOS HLE; memory through the runtime's page tables; and a
hook system (`replace`, `before`, `instead`) for game-specific behaviour. Addresses with no recompiled
function run on melonDS's interpreter (`NTR_ARM7=interp` selects the interpreter for ARM7 comparisons).
A differential test against Unicorn exists at `tests/difftest/difftest.py` (developer-only, not a `ctest`
target).

**Two build modes, same generator.**

- **Dev mode**: `cmake --preset release -DKQ9E_ROM="path/to/plain/dump.nds"` runs `ntr-recomp` at build
  time into `build/release/kq9e_generated/` and builds `kq9e_game.dll` beside the executable. The ROM
  must be the modcrypt-removed form; see the comment in `kq9e/CMakeLists.txt`.
- **Release mode**: setup (`kq9e/setup.cpp`) runs the recompiler in-process from the embedded config,
  compiles the generated C at `-O1` with clang and links the module on the player's PC. The module is
  cached in `game/` and keyed by `game/manifest.ini`; see [PACKAGING.md](PACKAGING.md).

**The game module.** `ntr/recomp.h` defines the ABI (`NTR_ABI_VERSION`, `NTR_GAME_LOAD_SYMBOL`).
`kq9e/module_loader.cpp` loads the shared library and obtains the guest code tables from its one entry
point. The module is freestanding: setup compiles with `-ffreestanding -nostdlibinc -DNTR_GAME_MODULE=1`
and links with `/dll /noentry /nodefaultlib` on Windows. A module built for another ABI is refused. The
generated module also embeds the ROM SHA-1 and config id it was built from (module ABI version 3);
`Runtime::create` checks them against the ROM being booted and a mismatch is reported to the player as a
message, not a crash.

## 4. Runtime (`ntr-runtime`)

The engine is game-agnostic; the public seam is `runtime/include/ntr/runtime.hpp` (`GameCode`, `Host`,
`RuntimeOptions`, `Runtime::create`, `Runtime::save_state` / `load_state`).

| Area | Design as implemented |
|---|---|
| Hardware | A pinned melonDS core models ARM7, GPU (2D + 3D), SPU, cart, timers and Wi-Fi. Event scheduling, the LCD timing, RTC, DMA, SPI and IPC are ours by default (`ntr::Sched`, `ntr::LcdState`, `ntr::Rtc`, `ntr::Dma`, `ntr::Spi`, `ntr::Ipc`); melonDS's own fields remain the storage of record for savestates and each subsystem can be handed back individually. See "Who owns each subsystem by default" in [testing/README.md](testing/README.md). The recompiled ARM9 is the master CPU and drives the scheduler loop (`RuntimeImpl::advance`; melonDS's own `NDS::RunFrame` is never called). |
| Event scheduling | `ntr::Sched` (`runtime/src/sched.hpp`) by default: it owns the event list, the deadline arithmetic, the target computation and the dispatch pass, leaving the event bodies in melonDS. `NTR_SCHED=melonds` hands it back; `NTR_SCHED=compare` runs ours as a shadow and checks every decision. See [testing/README.md](testing/README.md). |
| Memory | Page tables over melonDS's main RAM and TCMs; other accesses go through melonDS's bus. |
| Threads | NitroSDK threads run on host fibers (`runtime/src/fiber.cpp`); context tokens let a saved guest thread resume inside recompiled code. |
| Interpreter fallback | Calls or jumps to addresses without recompiled code run on melonDS's ARMv5 interpreter. |
| Video | `Renderer::Native2D` (`runtime/src/native2d.cpp`) draws the DS 2D layers; melonDS's software renderer is the reference and is selected by `NTR_RENDERER=melonds`. |
| Input | SDL3 keyboard, gamepad and mouse; `runtime/src/input_latch.hpp` makes short taps visible to the game's once-per-tick reads. |
| Audio | Native SPU output through SDL3's audio device. The native SPU classifies each channel when the game starts it — music vs effects by the sound bank, and the low-health beep by the track's live sequence pointer, resolved at runtime so it works on USA and Europe. Preferences → Audio exposes Volume (master), Music (including fanfares and jingles), Sound effects, Low-health warning (the repeating low-health heartbeat beep, scaled on top of Sound effects; default 100, never muted by default) and Mute. Per-group gains are host settings with a short click-free ramp, bit-identical at 100, never part of savestates or the desync hash; unresolved channels fall back to master volume. `settings.ini` keys are `music_volume`, `sfx_volume` and `low_health_volume` (under `[audio]`, beside `volume` and `mute`). The vendored melonDS gained only a notification hook for channel-enable writes; `tools/check_melonds_patch.py` reverse-check is still clean (the patch is zero-context, so the checker uses `--unidiff-zero`). Honest limits: only music, effects and the low-health beep are separable — the other ~279 sound effects cannot be split further without cataloguing each, and there are no separate voice/UI/ambient sliders; about 10% of channel starts are unresolved in the measured scenes and stay at master volume. |
| Savestates | `Runtime::save_state` / `load_state` are used by netplay rollback; `NTR_STATE_TEST=N,M[,R]` in `kq9e/headless.cpp` checks a save/load round trip. |
| Debug hooks | `NTR_SDL_RENDERER=default` forces SDL's plain renderer (no filters); `NTR_FRAME_HASHES=<file>` in headless records per-frame screen hashes. `NTR_TRACE_ENTRY` / `NTR_TRACE_SP` are optional module build flags. |

The emulator core is built without the melonDS ARM JIT. This project does not use upstream
melonDS's CMake: `third_party/CMakeLists.txt` compiles an explicit source list with no ARM
JIT emitter and does not define `ENABLE_JIT`, so the `ENABLE_JIT` default in
`third_party/melonDS/CMakeLists.txt` does not describe this build. The game's ARM9 and ARM7
code runs as recompiled native code; the core provides the hardware model and interpreter
fallback.

`runtime/src/` still contains interpolation and GL between-frame helpers (`gx_stream.cpp`, `gx_match.cpp`,
`gl_between.cpp`) and LAN/local-wireless helpers. They are engine heritage, not Four Swords features, and
there is no UI to enable them.

## 5. Graphics

### 5.0 Native 2D renderer (`runtime/src/native2d.*`)

Four Swords is a 2D-only game and the app selects `Renderer::Native2D` by default
(`kq9e/app.cpp`, `kq9e/headless.cpp`). melonDS still runs the 2D engines' registers and VRAM mapping and
calls the renderer at HBlank; ntr's renderer records the line state and draws at VBlank, or earlier when
the ARM9 or DMA writes palette, VRAM or OAM, so a line sees the memory it would have. Frames replayed by
rollback are not drawn (`Runtime::set_skip_draw`). Supported: BG mode 0 text BGs, regular sprites, affine
(rotated/scaled) sprites, WIN0/WIN1, OBJ windows, bitmap sprites (mode 3), sprite mosaic (X and Y),
colour effects and master brightness. Unsupported cases fall back to melonDS's renderer for the run.

Native2D owns the backbuffer and plugs in through a thin lifecycle adapter; with `NTR_RENDER_CHECK=1`
melonDS's renderer still displays the reference frame and Native2D only logs the comparison. Menus,
Chamber gameplay, and the P1 warp transition now all match melonDS exactly: the full 9000-frame run is a
zero-difference pass. Remaining unsupported features that fall back to melonDS: affine OBJ windows,
affine bitmap sprites, BG mosaic, 3D layer, display capture, VRAM/FIFO display.

**Screen filters** (`kq9e/screen_filter.cpp`, Preferences → Video → Filter): None, Sharp pixels,
Smooth edges (xBR-style), CRT, Scanlines (240p), LCD Grid (DSi Subpixel), Handheld Color (GBA LUT),
LCD Grid + Handheld Color, CRT Plus, Edge Smoothing and DS Colour. They are fragment shaders on
SDL's GPU renderer; `kq9e/shaders/build.sh` compiles the GLSL to headers committed in the tree.
A Vulkan driver is required - `NTR_SDL_RENDERER=default` forces SDL's default renderer without
filters. Scanlines and CRT place the dark band in the lower part of each source row, so they show
at exactly 2x window scale.

### 5.1 GX → GPU renderer

Not implemented in this product. The GX stream and matching helpers in `runtime/src/` belong to the
engine's 3D renderer and are not part of the Four Swords frontend.

### 5.2 Widescreen

Not implemented. No aspect-ratio setting or projection hooks exist in `kq9e/`.

### 5.3 60+ FPS

Not implemented. Four Swords uses the native 2D path; there is no interpolation setting in this frontend.

### 5.3a Stable textures

Not implemented in this product.

### 5.3b Texture smoothing

Not implemented in this product. The available image controls are Smooth scaling and the screen filters
in §5.0.

### 5.4 Screen layouts

`kq9e/app.cpp` (`kq9e::Layout`): **Stacked** (the settings default; with Console UI on — the shipped
default � on a brand-new install with Console UI on, startup promotes Stacked to Single screen and saves it; an existing user's saved Stacked layout is kept), **Side by side**, **Single screen** (only the
focused one) and **Large + small** (focused one big, other in the corner). The focused screen can be
swapped with the other (F3 or right-stick click); F2 cycles layouts. The bottom screen accepts mouse
touches. Window size follows the layout; the menu bar is drawn above the screens.

### 5.5 Fullscreen presentation (Windows)

Fullscreen is the SDL window flag toggled by F11 or Alt+Enter and stored in `settings.ini`. There is no
custom DXGI flip-model presenter in this product.

### 5.6 Wii cutscenes

Not supported. The Wii disc reader, THP decoder and cutscene hooks are not in this tree.

## 6. Input and the "no touch screen" scheme

Keyboard and gamepad bindings are loaded from `settings.ini` (`kq9e/app_settings.cpp`) and changed in
Preferences → Controls. The fixed hotkeys are F1 (Preferences), F2 (next layout), F3 / right-stick click
(swap screens), F11 or Alt+Enter (fullscreen) and Esc (show the menu bar in fullscreen). Mouse on the
bottom screen acts as the touch screen; the DS touch state reaches the game through `input_latch.hpp`.

## 7. UI shell

The frontend is **Dear ImGui** on SDL3's renderer (`kq9e/app.cpp`, `kq9e/CMakeLists.txt`), with a
redesigned Four Swords-era theme (original art only, `kq9e/ui_theme.cpp`) and an embedded PNG
window icon. Fonts are bundled (`assets/fonts/`): Selawik for body text, TeX Gyre Pagella Bold
for headings and Inconsolata for monospace, so the UI does not read Windows fonts; sources are in
`assets/fonts/SOURCES.md` and licences in [NOTICE.md](../NOTICE.md).

- **Menu bar**: File (import/export/delete save, open saves folder, restart game, exit), Multiplayer,
  Mods (manage mods, open the mods folder), Preferences (Settings, screen layout, swap screens,
  fullscreen, mute), Help (controls and hotkeys, About).
- **Preferences** tabs: Video, Audio, Controls, General (`app.cpp`), in a fixed-size window where
  only the tab content scrolls. Video holds the layout, filter, smooth scaling and fullscreen
  controls; Mods is a separate window.
- **Setup screen**: shown when `kq9e::setup::check(base)` says the module or ROM is missing or no longer
  matches; a native file dialog picks the dump (`.nds`, `.srl`, `.dsi`, an unencrypted `.cia`, or a
  `.zip` containing one of those; `.7z` and other archives must be extracted first, and an
  encrypted CIA is reported with a message asking the player to decrypt it with their own tools). A dump
  chosen in the dialog, dropped onto the window, or passed as a ROM path on the command line is verified
  and then held at a **Ready to build** confirmation (the detected dump plus the languages it supports)
  until **Build** is pressed; when the kept ROM copy is still present, an update rebuilds from it once
  without asking again. The setup screen fits the default 514 px window. Unattended setup is
  `--setup-only <rom-or-cia> [--language <id>]` (build and exit) or `--setup-and-run <rom-or-cia>`;
  `--mods-dir` (`--mods` is accepted too) remains the option for mods.
- **Files beside the executable**: `game/kq9e_game.dll`, `game/rom.nds`, `game/manifest.ini`,
  `saves/kq9e.sav`, `saves/backups/`, `settings.ini`, `logs/` (the last 10
  `log-<pid>.log` files, each capped at 2 MiB and the current run's file never
  pruned, plus `ntr-fatal.log`, truncated at start when oversized;
  credential-style values and absolute paths in both logs are redacted), `mods/` (`kq9e/paths.cpp`,
  [README.md](../README.md)).
- **Online play window** (desktop mode): `kq9e/online_ui.cpp` - relay choice, room create/join,
  seats, pings and room chat; details in [NETPLAY.md](NETPLAY.md). Console UI mode has its own
  Online pages (below) and does not use this window.
- **Console UI mode (the default)**: `kq9e/console_ui.cpp` (+ `console_ui_logic.hpp`) drawn from
  `kq9e/app.cpp`; see the subsection below.
- **Update notice**: `kq9e/update_check.cpp`; see the subsection below.
- **RetroAchievements**: `kq9e/ra.cpp` + `third_party/rl-achievements/` provide casual (softcore)
  RetroAchievements support (see [README.md](../README.md) RetroAchievements).

Not present: a start screen with presets, an icon patched into the executable, a crash dialog, a *Report an
issue* button, and TOML settings.

### Console UI mode

When `console_ui` is enabled the desktop menu bar is replaced by a controller-first, full-screen
home screen in the original storybook style: four same-sized cards - PLAY, ONLINE, PREFERENCES,
QUIT (centered play triangle, globe, gear and exit door with arrow tip) - with selection shown only as colour, gold and gem: the
selected card in its Link colour (Play green, Online red, Preferences blue, Quit violet).
Left/right navigate; confirm/back follow the last input device and the controller family
(`SDL_GetGamepadType`: non-Nintendo South confirms / East backs, Nintendo swapped; PlayStation
labels Cross/Circle/Square/Triangle, Xbox/Nintendo A/B/X/Y at their positions), and keyboard/mouse
use shows the bound keys (default `X` select, `Z` back). On the home screen back closes the
Preferences/Online windows. Mouse: click selects, hover (mouse moved) selects, and holding the
mouse button on Quit fills the ring like the confirm hold (~1.2 s). It is the default on every
platform (`KQ9E_CONSOLE_UI_DEFAULT` is `ON`, and `app_settings.hpp` falls back to the same value);
switch it off for the windowed desktop UI with the `console_ui` key in `settings.ini`, the
**Console UI** checkbox in Preferences > General, or `KQ9E_CONSOLE_UI=0` (persisted to
`settings.ini`). Console UI defaults the layout to **Single screen** (top screen, main);
Preferences → Video has a Screen layout choice (Stacked / Side by side / Single screen / Large +
small, applied through `set_layout`) so two-screen parts such as the DS file select can use Stacked
to show both.
The **PREFERENCES** card (and `Start`/`F1` from the Online rooms page or room view, General tab)
opens a full-screen console Preferences screen (tabs Video/Audio/Controls/General; L/R or shoulder
buttons cycle tabs, D-pad selects, Left/Right adjusts, A changes, B backs, mouse click); the
desktop Preferences popup is used only when `console_ui` is off.
In game the pad chords are: `R3` toggles the console Online page, pressing `L2`+`R2` switches between the two screens
(persistent toggle, Single screen layout only), and holding `Start`+`Select` for ~0.5 s returns to the
home screen, leaving any joined online room cleanly (the same leave as Leave room, so peers are
told). `Select`/`Start` alone stay game buttons. When Console UI is on, the launcher (home screen,
and Online pages opened from home) suspends the game and pauses audio - even while joined to a room
and regardless of the desktop 'Pause the game while menus are open' setting. Opening the Online
overlay in game with R3 does not pause, so an active game/group keeps running. (In-game netplay:
opening the launcher while joined holds the other players until you close it.) With `console_ui`
off the desktop app is unchanged (the game boots straight in, menu bar, `F2`/`F3`).

The ONLINE card (or in-game `R3`) opens the console Online page - full-screen, same storybook style -
which replaces the desktop Online play window in console mode only. All console screens share the
home backdrop (gradient, light sweep, gold frame with corner ticks). It shows a relay row (Name
(host:port), Connecting / Connected / Unreachable - Connected only after a room-list reply; relays
are changed only via the Relays dialog (X)) over a parchment rooms list (Room / Host / Players /
Status; up/down select, confirm joins an open room, a locked room opens a password prompt; refresh
on open and every ~2 s; `No rooms yet: create one.` when empty). Rooms refresh with Select
(controller) or R (keyboard). Footer key pills (labelled for the last input device, as on the home
screen): Join / Back / Refresh / Relays / Create / Prefs. Start/F1 opens the console Preferences
screen (General tab). Parchment modal dialogs cover the Relays manager (saved list; Use, Add, Edit, Delete,
Back; add/edit form Name/Address/Port with validation), Create room (Room name, Password - blank
is open), and the locked-room Password prompt. Back/`Esc` cancels a dialog first and only backs
out of the page when no dialog is open; leaving the page clears dialog state; up/down move between
form fields in the pressed direction. Create/join reports `Not connected to a relay.`, the relay
error, or `No response from relay.` after ~3 s, and stays retryable. Text fields use SDL text
input (soft keyboard where supported).

Joined, the room view shows room name plus Host / Waiting / In game status, a SEATS panel (gem in
each player's Link colour, name with You marker, Host marker, ping, link type relay/direct) and a
CHAT panel (wrapped log; player lines are tinted in the speaker's seat Link colour, system lines
dim, `PageUp`/`PageDown` scroll, a hint naming the device's chat button (e.g. `Press Square to chat` on PlayStation, the bound key on keyboard) - the chat button activates the field,
type, `Enter`/confirm sends, back/`Esc` cancels). The room view's text and footer scale with the
window. Footer (device-labelled as above): Launch game, Chat, Leave room, Home, Start/F1 = Prefs
(opens the console Preferences screen, General tab; console input is paused while Preferences is open
and `B`/`Esc` closes it). Launch game closes the console UI and shows the game immediately while
staying in the room (in-game `R3` reopens the view); `B` returns to the home screen keeping the
room joined; `Y` opens a Leave room confirmation. A dim guidance line points to the game's own
multiplayer menu in game for creating or joining a group.

### Update notice

At launch the app makes one background check of the GitHub releases API
(`api.github.com/repos/Shabbypenguin/FSAE-Recomp/releases/latest`): a plain HTTPS GET with a ~4 s
timeout, off the UI thread, once per run, sending nothing from the game or settings. If a newer
stable release exists, a gold notice shows on the right of the desktop menu bar (`Update: vX`) and
at the top right of the console home screen beside the version (`Update available: vX`); clicking
either opens the release page in the browser. Nothing is downloaded, offline/failed checks are
silent, and prereleases/drafts are ignored. Windows uses WinHTTP; Linux uses libcurl when available
at build time, otherwise the check is disabled.

## 8. Networking

Online play replaces the game's wireless layer, not the game itself. Four players at most, each with their
own ROM, save and build; see [NETPLAY.md](NETPLAY.md) and [ROLLBACK.md](ROLLBACK.md).

- **WM stand-in** (`kq9e/netplay/wm_net.cpp`) answers the game's WM commands and provides the lobby and
  DataSharing steps without the emulated Wi-Fi chip (`options.ds_wifi_timer = false` in `app.cpp`).
- **Lockstep**: each 56-byte per-player set for a step is exchanged through the relay; a missing set is
  waited for rather than skipped. Step numbers, roster changes and room membership are decided by the
  host. A desync check hashes RAM regions and warns when four or more regions differ on three checks.
- **Relay** (`kq9e/netplay/relay_main.cpp`, executable `kq9e-relay`): rooms, passwords, pings and packet
  forwarding; it runs no game code and stores no game data. The client is `kq9e/netplay/net_client.cpp`.
- **Rollback** exists in the engine but is disabled in this release: the Preferences
  Auto / Off control has been removed, the desktop app forces rollback off, and an existing
  `settings.ini` value (`rollback = auto`) is ignored. It is group-latched and enabled only
  for headless tests (`KQ9E_NET_ROLLBACK=1`; `tools/netplay-test.ps1 -Rollback`): guesses for
  missing sets are saved and re-run with real data when it arrives. Known open issues: the 3-
  and 4-player warp routes and a 60 s hold when a peer disappears
  ([KNOWN_ISSUES.md](KNOWN_ISSUES.md)).
- **Protocol** `kProtocol = 5` (`kq9e/netplay/protocol.hpp`), including a 64-bit mod-set hash: players
  with different mods cannot join the same group. Rooms are also tagged per game region, so USA
  and Europe players cannot share a room — the game's wireless layer filters by a game ID that
  differs between regions — and cross-region play is impossible for now. Mixed-language rooms
  are allowed; the desync check ignores the language-text blocks and the sprite-attribute (OAM)
  shadow tail.
- **Verification**: `tools/netplay-test.ps1` drives 2-4 headless instances through a relay
  ([testing/netplay.md](testing/netplay.md)). Its `-Warp` mode is **verified for 2 players only**; pads
  move with player count, so 3- and 4-player warp routes are not derived.

There are no friend codes, Wi-Fi Connection servers or local-wireless multiplayer; online play runs
through the relay only.

## 9. Quality-of-life backlog (initial)

Implemented: save import/export/delete and `saves/backups/`; screen layouts and screen filters; mod
loading and the Mods menu; room chat and optional direct connections in the online UI; the engine
rollback implementation (disabled in this release, test-only); the console UI mode (the default) and the
update notice; and the fixed hotkeys above. Open: the 3- and 4-player warp routes and the
"communication error" drop in automated runs.

## 10. Testing strategy

- **Unit tests**: `ctest --test-dir build/release` runs 22 tests in the full Windows
  build (21 on Linux without the Windows-only `ui_smoke`) — `tcc`,
  `common`, `log_redaction`, `cia`, `zip`, `ra`, `aes`, `gx`, `input`, `native2d`, `mods`,
  `kq9e_layout`, `game_language`, `i18n`, `settings`, `protocol`, `console_ui`, `desync_blocks`,
  `update_check`, `relays`, `ui_smoke` (Windows) and the `melonds_patch` guard. Every configured test
  is ROM-free; the reduced `KQ9E_BUILD_GAME=OFF` build runs fewer of them (the
  `tcc`/`native2d`/`mods`/`settings`/`ui_smoke`/`relays` targets depend on game/runtime/SDL builds)
  (`tests/CMakeLists.txt`, [README.md](../README.md)).
- **State and renderer checks**: `NTR_STATE_TEST=1` in `kq9e-headless` prints `0 differ` when a
  savestate round trip matches; `NTR_FRAME_HASHES` compares rendered frames; `NTR_ARM7=interp` and
  `NTR_RENDERER=melonds` provide bisection and renderer parity checks.
- **Netplay**: `tools/netplay-test.ps1` joins 2-4 instances through a relay and reports join, gameplay,
  desync and timings; its `-Warp` mode requires the verified 2-player route.
- **UI smoke test**: `ui_smoke` (Windows only) runs `FourSwordsRecomp` under SDL's dummy video and audio
  drivers, with no ROM and no display, and checks that it starts and completes SDL/ImGui
  initialisation without crashing. It does not verify that the setup screen was reached, and it
  does not exercise gameplay.
- **Guard**: `python tools/check_no_game_data.py` must pass before a commit or package.

## 11. Main risks

| Risk | Status / mitigation |
|---|---|
| 3- and 4-player warp routes | Not derived; pads move with player count, and `-Warp` is 2-player only. |
| Intermittent crash at the purple fairy | Not reproduced since; closed with no root cause found. Netplay logging would capture it if it returns. |
| Game data in a repository or package | Guard script plus package scan; no ROM, save or key is stored here. |
| Module ABI mismatch after a recompiler or config change | `generator_id()` in `kq9e/setup.cpp` and `NTR_ABI_VERSION` force a rebuild; the module's embedded ROM SHA-1 and config id are also checked at startup, and a mismatch is shown as a message instead of crashing. |
