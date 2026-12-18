# Testing

How to verify the build, run the ROM-free tests, and reproduce a netplay or determinism problem with your
own dump and save. Nothing in `tests/` needs game data; the headless and netplay harnesses do, and their
inputs and logs are never committed. The guard is `python tools/check_no_game_data.py`.

## The idea

Two levels of testing, deliberately kept apart:

- **ROM-free tests** run under `ctest` on any machine. They cover the common library, AES, GX stream
  helpers, input latching, native 2D rendering, mods/codecs, the on-disk layout and the relay protocol.
- **Game-data harnesses** run on the developer's machine with their own USA (`KQ9E`) or Europe
  (`KQ9V`) dump and save.
  `kq9e-headless` runs a scripted session without a window; `tools/netplay-test.ps1` runs 2-4 instances
  against a relay. Neither is part of `ctest`, because `ctest` must pass on a machine with no ROM.

The emulated machine is deterministic enough for these checks: the same ROM, save, build and input
produce the same steps, which is what the savestate round-trip and netplay desync checks rely on. Where
that fails, the failure is a bug to investigate, not a test to relax.

## Who owns each subsystem by default

Several subsystems have been reimplemented as pure `ntr::` modules and proven byte-identical to
melonDS's own behaviour. These now own their subsystem **unless told otherwise**:

| Variable | Default | Also accepts |
|---|---|---|
| `NTR_SCHED` | `native` | `melonds`, `compare` |
| `NTR_LCD` | `native` | `melonds`, `shadow` |
| `NTR_RTC` | `native` | `melonds`, `compare` |
| `NTR_DMA` | `native` | `melonds`, `compare` |
| `NTR_SPI` | `native` | `melonds`, `shadow` |
| `NTR_IPC` | `native` | `melonds`, `shadow` |
| `NTR_TIMERS` | `native` | `melonds`, `compare` |

Setting any of them to `melonds` hands that one subsystem back, which is how a suspected native
regression is bisected; the comparator modes are unchanged. The claim behind the defaults is
narrow and mechanical: a run with nothing set is byte-identical to a run with all of them pinned to
`melonds` — state hashes, scheduler ledger, LCD ledger, WAV and audio buffers, on both warp routes.

`NTR_TIMERS` was the one exception for a while, and is no longer. `TimerNative` originally touched
melonDS only to deliver IRQs, so `Timers[]`, `TimerCheckMask` and `TimerTimestamp` went stale the
moment it took over and a savestate taken in that mode carried stale timer state -- which showed up
as `NTR_STATE_TEST=3600,120,2 --frames 4200` failing with 98 then 119 differing frames, first at
3601, with `NTR_TIMERS=native` alone. The timer savestate seam closed that: `TimerNative` now writes
through to those fields and re-syncs from them on load, the same shape as the other seven, and the
default moved to `native` with the state test clean.

## A scenario

A scenario is a `kq9e-headless` invocation plus an input script and a scratch folder that you create
yourself. Keep ROMs, saves and logs outside the repository, and never commit them.

```
kq9e-headless --rom <your ROM> --module <kq9e_game.dll> --frames N \
              --script <input.txt> --save <copy of your save> --out <scratch dir>
```

`--script` lines are `<frame> <keys>`; `keys` is `-` for no input or buttons joined with `+`
(`A B SELECT START RIGHT LEFT UP DOWN R L X Y TOUCH:x,y`), held until the next line. `--shot-every K`
writes PPM screenshots (top screen above bottom) into the output directory. The known-good 2-player
netplay scripts live in `tools/netplay-scripts/`; start from those rather than regenerating menu timings.

### Record

Recording by a human is done with the game itself: build with `cmake --preset release` /
`cmake --build --preset release`, run `FourSwordsRecomp.exe`, reach the state you want, and note the save
and the steps that got there. Copy the save before experimenting; `saves/backups/` keeps the last ten
versions for you.

### Replay and measure

```
powershell -ExecutionPolicy Bypass -File tools\netplay-test.ps1 `
  -Relay <host:port> -Room <room> -Password <password> -Players 2 -Save <your save>
powershell -ExecutionPolicy Bypass -File tools\netplay-test.ps1 -Warp -Players 2 -LocalRelay -Rollback
```

The harness reports join, gameplay reached, engine desync verdict and timings. `-Warp` uses the two
shipped 2-player scripts and passes only when the host log shows a room change; it is **verified for 2
players only**. Use a fresh copy of the known-good saves for each run. Do not run two harnesses at once -
they collide on the relay port - and never rebuild while a manual test session is running.
See [NETPLAY_TESTING.md](netplay.md).

## What the logs contain

The sources of evidence are:

- `kq9e-headless` stderr: state-test rounds (`NTR_STATE_TEST=N,M[,R]`) print `0 differ, 0 render differ` on a
  successful save/load replay; `NTR_FRAME_HASHES=<file>` writes a per-frame hash of both screens for
  renderer comparisons. Note: under `NTR_RENDERER=melonds` (or `NTR_RENDER_CHECK=1`, whose `GetFramebuffers()`
  exposes `SoftRenderer`'s buffers), `SoftRenderer::PostSavestate()` does not re-take line 0 sprites, so line 0
  of the first replayed frame after a load can differ; `Native2D::PostSavestate()` re-takes `DrawSprites(0)`.
- Netplay logs: `rollback: N steps on a guess, M rollbacks` (only when a headless test enables
  rollback; it is disabled in the desktop app), desync checks and their region counts,
  `hold frame ... away Pn`, and the harness's PASS/FAIL summary. Diagnostic switches
  (`KQ9E_NET_HASH_EVERY`, `KQ9E_NET_RBDBG`, `KQ9E_NET_WRTRACE`, `KQ9E_NET_LAG_MS`) are listed in
  [NETPLAY_TESTING.md](netplay.md) and in the netplay sources.
- `logs/log-<pid>.log` beside the executable (in the `logs/` folder, which keeps the
  last 10 `log-<pid>.log` files - each capped at 2 MiB, the current run's file never
  pruned - and `ntr-fatal.log`, truncated at start when oversized; credential-style
  values and absolute paths in both logs are redacted to `<redacted>` / `<path>`):
  the current run's application log (one file per running instance, truncated at
  start), including netplay diagnostics. Setup writes `[setup]` progress to the
  console instead.

## What breaks determinism

- **Different ROM, save, build or settings.** The game code is generated from the dump; a module built
  from another dump or an older generator is not the same program. The generated module embeds its ROM
  SHA-1 and config id (module ABI version 3) and the runtime checks them at startup, so a mismatched
  module is rejected with a message rather than booting.
- **Mods.** The active mod set changes the ROM contents and its hash; netplay refuses a group whose
  players have different mod hashes. Two runs must use the same `mods/` folder.
- **A different renderer.** `NTR_RENDERER=melonds` changes the picture path; compare like with like.
- **Rollback.** A single differing region in a desync check is console-local memory, not a new bug (the
  engine warns at four regions on three checks).
- **Netplay peers that start at different times.** Frame numbers are per instance and cannot be compared
  across the two logs.

## By hand

The useful commands are in [README.md](../../README.md) and [ARCHITECTURE.md](../ARCHITECTURE.md):

```
cmake --preset release && cmake --build --preset release
ctest --test-dir build/release --output-on-failure
python tools/check_no_game_data.py
python tools/package.py windows
```

`FourSwordsRecomp.exe` takes a ROM path (verified, then held at the setup screen's **Ready to
build** confirmation until **Build** is pressed), the unattended setup forms
`--setup-only <rom-or-cia> [--language <id>]` and `--setup-and-run <rom-or-cia>`, and its own
option `--mods-dir` (`--mods` is accepted as an alias).

## Local wireless coordination on one PC

Instances on the same PC coordinate through a shared-memory registry with 16 slots. Each instance
claims the first free slot at startup, and its slot determines the emulated console's identity —
the MAC is derived from it, which is why state hashes, the scheduler ledger and WAV files differ
between slots, while the LCD ledger and audio buffers do not. Any byte-comparison of hashes must
therefore run both sides on the same slot, back-to-back with nothing else running.

- **Slot release and recycled PIDs.** Slots are released when an instance exits, and reclaimed
  when its owner is gone. A slot whose owning PID was recycled by an unrelated process used to
  look live forever, leaving a phantom claim: a lone instance then logged `others running: 0001`
  and could take slot 1. That is fixed by recording each owner's process creation time alongside
  the PID, so a recycled PID is recognised as stale.
- **Versioned registry name.** The registry object's name carries a version suffix (`-wireless-2`).
  A build from before that change maps a different object, so an old and a new binary on the same
  machine will not see each other's local wireless at all — a mixed-build two-instance test
  silently fails to group, each side behaving as if alone. Local wireless is same-build testing
  only.
- **Diagnostic.** The line to read is `wireless: instance N on this PC (others running: XXXX)`;
  a lone instance should report `others running: 0000`.

## Legacy switch (NTR_LEGACY)

`NTR_LEGACY=1` puts every subsystem back on melonDS (`NTR_<X>=melonds` for sched, spu, lcd, timers, rtc, dma, spi, ipc, aes), **and** the ARM7 execution path back on melonDS's interpreter (`NTR_ARM7=interp`) and the renderer back on melonDS's software renderer (`NTR_RENDERER=melonds`), so a fork or a regression bisect can start from melonDS's battle-tested behaviour with one variable. An explicit `NTR_<X>=...` for a specific subsystem overrides the switch for that subsystem, so `NTR_LEGACY=1 NTR_DMA=compare` gives a melonDS baseline with one comparator active, and `NTR_LEGACY=1 NTR_RENDERER=native` gives melonDS everything except our renderer. `NTR_LEGACY=0` or unset leaves today's defaults unchanged. Unknown values fail loudly. No caveat: the ARM7 interpreter path and the software renderer coexist with every melonDS subsystem.

## Checks that run without a ROM

`ctest --test-dir build/release` runs the configured tests, every one of which is ROM-free: eighteen
in the full Windows build (counted on Windows; the Linux build configures 17, without the
Windows-only `ui_smoke`) — `tcc`, `common`, `log_redaction`, `cia`, `aes`, `gx`, `input`, `native2d`, `mods`,
`kq9e_layout`, `game_language`, `settings`, `protocol`, `console_ui`, `desync_blocks`, `update_check`,
`ui_smoke` (Windows) and the `melonds_patch` guard (`tests/CMakeLists.txt`). The reduced `KQ9E_BUILD_GAME=OFF`
build configures thirteen of them (the `tcc`/`native2d`/`mods`/`settings`/`ui_smoke` targets depend on game/runtime/SDL builds). `mods` uses
synthetic fixtures for the BLZ/LZ11 codecs and NitroFS patching; `cia` validates synthetic CIA
container metadata only; `desync_blocks` uses synthetic table data only; `protocol` checks the relay wire format
and mod hash; `console_ui` checks card selection, the in-game chords, the console Online
pages/dialogs and the room-view controls; `update_check` checks
semver/version comparison and GitHub release JSON parsing (no network); `kq9e_layout` pins the on-disk paths. `python tools/check_no_game_data.py` must report
clean before a commit. `input` also carries the per-module unit tests (`lcd_state`, `sched`, `timers`,
`ipc`, `dma`, `spi`, `rtc`, `mem_map`). Configure the ROM-free build **with the release preset**
(`cmake --preset release -B build/nogame -DKQ9E_BUILD_GAME=OFF`): without it the default generator is
multi-config and the tests report `Not Run ... Missing configuration`, which looks like a total
failure and is not. The `ui_smoke` test (Windows only) runs `FourSwordsRecomp` under SDL's dummy
video and audio drivers, with no ROM and no display, and checks that it starts and completes
SDL/ImGui initialisation without crashing. It does not verify that the setup screen was reached,
and it does not exercise gameplay.
