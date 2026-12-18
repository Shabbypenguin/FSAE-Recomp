# Subsystem verification recipes

Eight subsystems are implemented natively and own their hardware by default. Each can be handed back to
melonDS with `NTR_<NAME>=melonds`, or run in a comparator mode that checks the native model against
melonDS's. These are the recipes for verifying each one.

For the overall test strategy, what breaks determinism and how to capture logs, see
[README.md](README.md). For the automated netplay harness see [netplay.md](netplay.md).

## Contents

- [Native SPU shadow (NTR_SPU)](#native-spu-shadow-ntr_spu)
- [Native SPU output stage (NTR_SPU=native)](#native-spu-output-stage-ntr_spunative)
- [LCD timing ledger (NTR_LCD_LEDGER)](#lcd-timing-ledger-ntr_lcd_ledger)
- [LCD state machine shadow comparator (NTR_LCD=shadow)](#lcd-state-machine-shadow-comparator-ntr_lcdshadow)
- [Native LCD body (NTR_LCD=native)](#native-lcd-body-ntr_lcdnative)
- [Native SPI (NTR_SPI=native)](#native-spi-ntr_spinative)
- [Native IPC (NTR_IPC=native)](#native-ipc-ntr_ipcnative)
- [Scheduler event ledger (NTR_SCHED_LEDGER)](#scheduler-event-ledger-ntr_sched_ledger)
- [Native event scheduler (NTR_SCHED)](#native-event-scheduler-ntr_sched)
- [Timer authority and shadow comparator (NTR_TIMERS)](#timer-authority-and-shadow-comparator-ntr_timers)
- [RTC authority and shadow comparator (NTR_RTC)](#rtc-authority-and-shadow-comparator-ntr_rtc)
- [Native memory views (NTR_MEMMAP)](#native-memory-views-ntr_memmap)

## Native SPU shadow (NTR_SPU)

The optional SPU shadow comparator runs in parallel with melonDS and compares its
per-channel (or full-mixer) result against the reference. It is opt-in and does not change gameplay.

- `NTR_SPU=melonds` (default) or `compare`: default is authoritative melonDS with no tap work beyond a
  null check; `compare` enables the shadow and its tap.
- Selector: `NTR_SPU_CHANNEL=0..15`, default `0` (single channel), or `-1` for full-mixer mode. Only one
  channel is shadowed at a time in single mode.
- Scope: read-only, single channel, pre-pan only for the per-channel mode. Supported per-channel formats:
  PCM8 (type 0), PCM16 (type 1), ADPCM (type 2, all channels), pulse/PSG (type 3, channels 8-13) and
  noise (type 3, channels 14-15), mirroring melonDS's `SPUChannel`. Type 3 on channels < 8 returns 0.
  No capture, DSi or resampling parity is provided or claimed.
- Mixer mode: set `NTR_SPU_CHANNEL=-1` (or `NTR_SPU_MIX=1`) to compare the full 16-channel mix
  (sum, per-channel pan, master volume, mixer output select, bias, mute) against melonDS mixed
  L/R output at the same tick. The tap is before `Degrade10Bit`, so 10-bit degrade is not compared.
  Every channel is modeled (PCM8, PCM16, ADPCM, PSG and noise); a sample-memory read failure still
  marks the shadow unsupported.
- Repeat modes: auto-loop (1), one-shot (2) and manual (0) all mirror melonDS. Manual repeat keeps
  emitting the last sample (or reads past the buffer, exactly as melonDS does). Reading sample memory
  outside `[0x02000000,0x03000000)` is unsupported and marks the shadow unsupported.
- Interpolation: only interpolation=None is supported. Enabled interpolation is not detected by
  this gate.
- Rollback must be OFF (`KQ9E_NET_ROLLBACK=0`) for a meaningful comparison: the shadow decoder
  state is not rewound on rollback, so false mismatches may result.
- Shared bugs are invisible: the shadow decoder is a transcription of melonDS, so a bug present in both
  implementations is not caught. Future independent hardware vectors per format are the way to catch
  those.
- Exit status: `RuntimeImpl::run()` propagates a nonzero result when `SpuShadow::finish_compare()` fails
  (a sample-memory read failure, zero coverage, no nonzero reference ticks, or any mismatch), while
  preserving any existing nonzero exit code. The destructor still prints the shadow statistics.

## Native SPU output stage (NTR_SPU=native)

`NTR_SPU=native` makes our mixer, not melonDS's, the source of the host's audio. `melonds` remains
the default until this stage is proven.

**Two observation points, two different oracles.** The mixer tick and the host stream are not the
same claim and are not tested the same way:

| Stage | What it claims | Oracle |
| --- | --- | --- |
| Mixer tick (~32728.5 Hz) | Our per-channel decode and 16-channel mix match the reference exactly | `NTR_SPU=compare`: tick-for-tick identity, 0 mismatches, max abs error 0 |
| Host stream (48 kHz) | The mixer's samples reach the host at the right rate, continuously | Signal-level: `tools/check_audio_joins.py` plus `test_spu_out` |

The output stage is deliberately **not** gated on byte-identity with melonDS. Identity there would
buy no oracle we do not already have one level down, and it would turn an implementation detail of
another project into a specification. More importantly there is no hardware truth for a resampler to
be wrong about: the DS emits a ~32.7 kHz stream to its DAC, and converting that to whatever rate the
host wants is our problem, not the console's. "Shared bugs are invisible" (above) is a real hazard
for the mixer, where melonDS makes claims about DS behaviour that we copy; it does not transfer to
rate conversion, where there is no such claim to be blind to.

What *is* hardware, and is therefore reproduced rather than avoided: the DS/DS-Lite 10-bit output
truncation (`& 0xFFC0`). It is applied to the host stream only. The `compare` tap stays pre-degrade
exactly where it was, so this slice does not move the mixer oracle.

- `SpuOut` (`runtime/src/spu_out.hpp`) converts the mixer tick rate to the host rate using
  **blip-buf** (Shay Green, LGPL-2.1-or-later), vendored as our own dependency at
  `third_party/blip-buf` so it outlives melonDS's removal. Continuity at a callback boundary is
  structural: blip-buf's phase accumulator, integrator and the partial sinc tails of the last few
  input samples all persist between calls, so a join is a point inside one continuous synthesis
  rather than a seam.
- blip-buf is fed the SPU's own clock (the ARM7 clock halved, 16756991 Hz, advanced by
  `MixInterval >> 1` = 512 per mixer tick) rather than the tick rate directly, because it places
  each step at sub-sample resolution derived from that clock and needs a clock finer than the output
  rate to have anything to resolve. melonDS feeds it the same clock; that is the clock the hardware
  runs on, not a transcription.
- `test_spu_out` (built into `test_input`, ROM-free) checks rate, join continuity, step response and
  silence-in/silence-out. Its load-bearing check is that feeding the same input in irregular chunks
  produces **byte-identical** output to feeding it in one piece -- a reset accumulator or a
  dropped/repeated join sample cannot pass it, and it is what establishes that blip-buf's state
  really does carry a stream across callback boundaries.
- The step-response check replaced a "a rising ramp comes out monotonically rising" check that was
  valid only for linear interpolation. A band-limited filter overshoots a step by design, and
  blip-buf high-passes at about 15 Hz (`bass_shift` 9), so a slow ramp legitimately droops; the old
  check would have failed a healthy filter.
- `tools/check_audio_joins.py` checks a captured WAV at the signal level: sample count against
  48 kHz for the emulated frame count, no step at a callback boundary beyond the local signal's own
  slew, and output that is neither silent nor constant.

  ```
  kq9e-headless --rom rom.nds --frames 600 --wav native.wav --audio-buffers native.buf
  python tools/check_audio_joins.py native.wav native.buf --frames 600
  ```

- Note on the artifact the filter exists to suppress: 32728.5 Hz to 48 kHz is *upsampling*, so the
  input's Nyquist (~16.4 kHz) sits below the output's (24 kHz) and no aliasing is possible from the
  rate change itself. What a poor reconstruction filter leaves is **imaging** -- spectral images of
  the input above its Nyquist, landing between ~16.4 and 24 kHz in the output band -- plus droop at
  the top of the passband. (An earlier revision of this document said "aliases above roughly 16 kHz";
  that was the wrong mechanism for this direction of conversion.) blip-buf's windowed sinc suppresses
  those images; the linear interpolation it replaced did not.
- An unmodeled voice (a sample-memory read failure) selects melonDS audio for the whole buffer and
  the rest of the session, avoiding a mid-buffer splice. Native mode counts fallback frames. The
  fallback is non-fatal for normal default playback (exit code 0); it only fails an explicit
  evidence run where `NTR_SPU` is set, unless `NTR_SPU_ALLOW_FALLBACK=1` accepts melonDS audio.
  `NTR_SPU=compare` remains the gate for format support.
- A native audio identity comparison is meaningful only when the reported fallback-frame counter is zero; otherwise melonDS samples may have supplied the output.
- The 47 kHz SPU setting (`MixInterval` 704) is not handled; like interpolation and capture it is
  outside the native SPU's scope.

## LCD timing ledger (NTR_LCD_LEDGER)

`NTR_LCD_LEDGER=<file>` records cycle-stamped LCD timing events from melonDS's existing `StartScanline`,
`StartHBlank`, `SetDispStatIRQ`, `SetDispStat`, and `FinishFrame` handlers via the
read-only `melonDS::NtrLcd` tap. `NTR_STATE_HASHES=<file>` (in `kq9e-headless`) writes one
`<frame> <state_hash>` line per frame (including `cpu.cycles`) and automatically enables
`options.frame_hash`. Both are off by default.

- **No replay / rollback.** Only valid for a non-replaying run (no `NTR_STATE_TEST`,
  `KQ9E_NET_ROLLBACK=0`). Replayed frames are recorded twice and double-counted in the summary; because
  the duplication is deterministic, a two-run byte-identity check will not catch it. The stage-2 shadow
  comparator must not be run with rollback enabled.
- **Frame numbering.** Ledger frame numbers are 1-based (`F 1`, `F 2`, ...) and match headless
  `on_frame()` frame numbers; the tap is installed before `nds->Start()` so frame 1's initial
  `StartScanline(0)` is captured.
- **DMA scope.** Only LCD-synced DMA modes (`0x01, 0x02, 0x03, 0x04, 0x11`) are recorded, and one
  event is emitted per mode check (`DMAsInMode`) rather than per channel. A zero summary does **not**
  prove the game performs no DMA.
- **DISPSTAT masks & VMatch.** Per-frame `d0`/`d1` masks are sampled at `FinishFrame`, so a mask
  toggled twice within a single frame is invisible on the `F` line except via the summary's
  first-appearance map (`masks=[...]`). Written `VMatch` values are likewise recorded in each CPU's
  summary (`vmatch=[val@fN,...]`), including programmed-but-never-reached match lines.
- **Test coverage.** There is currently no unit test for `LcdLedger`; it is verified by two-run
  byte-identical headless runs.

## LCD state machine shadow comparator (NTR_LCD=shadow)

`NTR_LCD=shadow` runs the pure `ntr::LcdState` decision module (`runtime/src/lcd_state.{hpp,cpp}`)
in parallel with melonDS via `ntr::LcdShadow` (`runtime/src/lcd_shadow.{hpp,cpp}`), comparing
`DispStat[0]`, `DispStat[1]`, `VCount`, `VMatch[0..1]`, the exact sequence of `SetIRQ(cpu, num)`
raises (with `SysTimestamp` at each tap, never `SchedList` event times), and the exact sequence
of `CheckDMAs`/`StopDMAs` sites in both directions. Default is off (no tap work beyond null
checks). `NTR_LCD=native` is the default and takes over the LCD event; it needs `NTR_SCHED=native`
and says so loudly when it cannot have it (see "Native LCD body" below).

- **No replay / rollback.** Runtime refuses to start `NTR_LCD=shadow` when `NTR_STATE_TEST` is set
  or `KQ9E_NET_ROLLBACK != "0"`: shadow state is not rewound on rollback or state load, so replayed
  frames guarantee false mismatches.
- **Exit status.** `finish_compare()` exits nonzero on any mismatch or if zero scanlines/frames
  were compared. The first mismatch logs frame, line, field, shadow value, and melonDS value.
  The destructor only detaches and does not log a spurious failure if `run()` never ran.
- **What remains unexercised on KQ9E.** The 9,000-frame warp run confirms zero HBlank IRQs and
  zero active LCD DMA transfers (`dma_active=0` across `0x01, 0x02, 0x03, 0x04, 0x11`), so while
  the `CheckDMAs`/`StopDMAs` call sites themselves are compared bidirectionally, active DMA
  transfer behaviour is vacuous on this game and those paths are covered only by the ROM-free
  `test_lcd_state` unit test (inside `test_input`).

## Native LCD body (NTR_LCD=native)

`NTR_LCD` selects who owns the LCD timing: `native` (the default), `melonds` or `shadow`.
`ntr::LcdState` owns the decisions in all three; `native` adds `ntr::LcdNative`
(`runtime/src/lcd_native.cpp`), the body that executes them.

- **What moved.** The three `Event_LCD` bodies, by substituting them in `ntr::Sched`'s mirrored
  function table, so melonDS's `GPU::StartScanline` / `StartHBlank` / `FinishFrame` become dead
  code rather than being half-intercepted, and the funcid contract (0 = StartHBlank,
  1 = StartScanline, 2 = FinishFrame) is preserved so the ledger stays comparable.
- **What did not.** Rendering. Every renderer, GPU2D and capture call goes through the narrow
  `GPU::Ntr*` entry points, each lifted verbatim from the body it came out of. `Event_DisplayFIFO`
  is also still melonDS's: it is dead in this game (0 dispatches in 9,000 frames) and taking it
  over would ship an untested path.
- **Needs `NTR_SCHED=native`, and what happens when it cannot have it.** The substitution lands in
  `ntr::Sched`'s table, which melonDS's own scheduler does not read, so `NTR_SCHED=melonds` or
  `=compare` would silently ignore a native LCD. Which way that is resolved depends on whether
  `NTR_LCD` was *set*: asking for `NTR_LCD=native` against another scheduler is a contradiction and
  stays a hard error, while arriving at native by default is not, because pinning
  `NTR_SCHED=melonds` is how the scheduler gets bisected and a change to the LCD default must not
  break that. In the defaulted case the LCD falls back to `melonds` and logs the reason. This is
  the only thing in the runtime that behaves differently depending on whether a flag is set or
  merely defaulted.
- **Registers.** DISPSTAT, VCOUNT and VMATCH are `LcdState`'s; `GPU::DispStat` / `VCount` /
  `VMatch` are a one-way mirror written only by `publish()`. The mirror is published before any
  render call, because `GPU_Soft.cpp` reads `GPU.VCount` inside `DrawScanline` and `GPU2D` latches
  it for the mosaic registers. Each publish first checks that nothing wrote those registers since
  the last one; that check is five `u16` compares and stays in Release, and the run exits non-zero
  if it ever fires.
- **There are two VCounts in a scanline.** Every branch in the body tests VCount as it stood
  before a delayed VCOUNT write was applied (`LcdState::step_vcount()`); only the VMatch check and
  the final tap see the applied value. `GPU::NtrHBlankDraw` takes `line` and `vcount` separately
  for the same reason: the branch tests one and the renderer is indexed by the other.
- **Boot state.** There is no copy out of melonDS. `LcdState::reset()` is the power-on state and
  `set_lcd_init_flag()` is the DSi's DISPSTAT bit 6, called from `DSi::Reset` and `DSi::SoftReset`
  through `GPU::NtrLcdInitFlag` so a one-way mirror cannot clear it. Before taking ownership the
  body asserts that this reproduces melonDS's post-boot registers exactly; a mismatch is fatal.
- **Savestate.** Through the mirror: melonDS's GPU savestate already carries all five registers
  plus the delayed write, so the body publishes before a save and pulls after a load, restoring
  `next_vcount`/`vcount_override` as well.
- **The arming is the fragile line.** The next event is armed with `periodic=true`, so its deadline
  is measured from the previous deadline. A one-shot would drift by however late each dispatch was
  and the ledger diverges by frame 2 — which is what the injected-violation check exercises.

## Native SPI (NTR_SPI=native)

`NTR_SPI` selects who owns the ARM7 SPI bus: `native` (the default), `melonds`, or `shadow`.
`native` makes `ntr::Spi` (`runtime/src/spi.{hpp,cpp}`) the authority and `ntr::SpiNative`
(`runtime/src/spi_shadow.cpp`) the glue.

- **The seam is the RTC's.** melonDS's own register fields stay the storage of record, so
  `SPIHost::DoSavestate` and the three device `DoSavestate`s are untouched. `ntr::Spi` makes every
  decision; `SpiNative::write_through()` pushes the result into melonDS's fields through
  `SPIHost::NtrStoreNativeState`, and a savestate load is adopted by pulling them back
  (`NtrLoadNativeState` → `Spi::load_state`).
- **Proof melonDS is not driving it.** `NtrSpi` carries four counters incremented whenever
  melonDS's own `WriteCnt` / `WriteData` / `ReadData` / `TransferDone` bodies execute. In native
  mode all four must read zero; both `shadow` and `native` print them, so the A/B is on identical
  numbers. Measured on the green route: melonDS `write_cnt=74 write_data=936 read_data=856
  transfer_done=936` against native `0 0 0 0`.
- **Inputs stay melonDS's.** Touch coordinates are fed raw from the runtime's touch path, *not*
  pulled out of melonDS's TSC: `TSC::SetTouchCoords` and `Spi::set_touch_coords` both apply the
  `<<4` ADC scaling, so taking the transformed value would shift twice. melonDS's own
  `SetTouchCoords` still runs for its `KeyInput` pen-down side effect. A mic conversion reads
  melonDS's `Mic` at exactly the point melonDS's TSC would, so the sample stream advances
  identically — untested on this game, which performs no mic conversions.
- **What the replay gate cannot reach.** All 936 of this game's transfers complete before frame
  20, so no `NTR_STATE_TEST` window can straddle live SPI traffic: the mirror's pull path runs on
  every load, but the behavioural round-trip across a half-finished command stream is covered only
  by `test_load_state_mid_transfer` in `runtime/tests/test_spi.cpp`, which saves and restores
  mid-address-phase with CS held and checks the restored model continues byte for byte.
- **Coverage on this game.** 890 firmware transfers, 46 touch, 0 PowerMan, 0 IRQs (the IRQ enable
  bit is never set), no 16-bit transfers, and 936/936 busy transitions in each direction. The busy
  bit is polled 30,145 times, 96.8% of `SPICNT` reads returning busy, so completion timing is the
  thing the guest actually watches.

## Native IPC (NTR_IPC=native)

`NTR_IPC` selects who owns the ARM9/ARM7 IPC (PXI) interface: `native` (the default), `melonds`,
or `shadow`. `native` makes `ntr::Ipc` (`runtime/src/ipc.{hpp,cpp}`) the authority and
`ntr::IpcNative` (`runtime/src/ipc_shadow.cpp`) the glue.

- **The seam.** melonDS's `IPCSync9/7`, `IPCFIFOCnt9/7` and both `IPCFIFO`s stay the storage of
  record, so `DoSavestate` is unchanged. `ntr::Ipc` decides; `IpcNative::write_through()` pushes
  the result back after every access; a savestate load is adopted by pulling those fields
  (`sync_from_nds`). The mirror also keeps `RecompNDS::arm7_ipc_send` correct — it is the only
  place outside the handlers that reads `IPCFIFOCnt7`/`IPCFIFO7` directly.
- **Where it is intercepted, and why not per case.** melonDS has no IPC helper functions: the
  logic is inline across 20 switch cases in the six ARM9 and six ARM7 IO handlers. Rather than
  edit 20 cases, `NDS::NtrIpcNativeRead` / `NtrIpcNativeWrite` are called once at the entry of
  each of the 12 handlers and accept exactly the (address, width) pairs melonDS implements inline.
  The cases that merely *delegate* to a narrower handler — a 32-bit read of IPCFIFOCNT, a 32-bit
  write of IPCSYNC or IPCFIFOCNT — are deliberately absent from that table, so they still fall
  through and get handled when they re-enter the 16-bit path.
- **Timestamps are per-site, not per-CPU.** Anything that can raise an IRQ on the far side is
  stamped with *that* CPU's clock, which is what melonDS's own taps do; only a FIFOCNT write uses
  the writing CPU's. The dispatchers select it so the module never has to guess.
- **Exact FIFO mirroring.** `FIFO::NtrGetState`/`NtrSetState` copy the entries *and* the read and
  write positions. Rebuilding the FIFO with `Clear()` plus `Write()` would reproduce the contents
  but compact them, changing the positions and therefore the savestate bytes.
- **Proof melonDS is not driving it.** `NtrIpc` carries two counters incremented whenever melonDS's
  own IPC logic runs. Measured on the green route: melonDS `reads=74983 writes=10551` in `shadow`
  mode against native `0 0`, with native's own counts matching that workload exactly.
- **Coverage on this game.** 9,447 words ARM9→ARM7, 467 back, 9,912 receive IRQs (all of them
  IPCRecv — no IPCSync or IPCSendDone IRQ is ever enabled), peak FIFO depth 2, zero FIFO errors.
  The boot path depends on it: the ARM7 boot wait yields so the ARM9 can change `IPCSYNC` before
  timing out, which is why a wrong takeover shows up as a game that never reaches the lobby rather
  than as a subtle drift.

## Scheduler event ledger (NTR_SCHED_LEDGER)

`NTR_SCHED_LEDGER=<file>` records every melonDS `SchedList` dispatch (`SysTimestamp`, event id,
`funcid`, `param`, and `lateness = dispatch_timestamp - deadline`) plus per-id `schedule`, `cancel`,
`dispatch`, and dropped-second-schedule counts, a rolling FNV-1a hash over dispatches, and a per-id
lateness histogram (`0`, `1-7`, `8-31`, `32-127`, `128-511`, `512-2047`, `2048-8191`, `8192+`).
Attached via `melonDS::NtrSched` (read-only, null-checked, off by default).

- **No replay / rollback.** Only valid for a non-replaying run (no `NTR_STATE_TEST`,
  `KQ9E_NET_ROLLBACK=0`). Replayed frames are recorded twice and double-counted in the summary.
- **Deterministic identifier.** Dispatches record `funcid` (not raw host function pointers) so
  independent runs are byte-identical under ASLR.
- **Read the `disp=` column, not `sched=`.** The per-id line prints `sched=` first, and for most
  ids the two are equal, so the difference is easy to miss. For `Div` and `Sqrt` they differ by
  about 6x and 3x: `NDS::StartDiv` and `StartSqrt` cancel and immediately re-arm on every
  `DIVCNT`/`SQRTCNT` write, and the ARM9 usually writes again inside the 18/34-cycle (Div) or
  13-cycle (Sqrt) delay, so most arms never dispatch. A sanity check for any quoted figures: the
  `disp=` columns must sum to `total_dispatches`.
- **What the figures depend on.** Only the ROM, the script and the frame count. Measured on
  `bb57f4a`, a 9,000-frame run is bit-identical across `NTR_NO_LOCAL_WIRELESS`, `KQ9E_NET_ROLLBACK`,
  `--wav`/`--audio-buffers` and three different `kq9e_game.dll` builds; it differs between
  `warp2p-red` (`overall_hash=b114884ae2fff191`) and `warp2p-green` / `warp4p-p1`
  (`693b8cd484cb4fff`), and one extra frame adds about 1,633 dispatches. Quote `overall_hash`
  alongside any counts so the run can be identified later.

## Native event scheduler (NTR_SCHED)

`NTR_SCHED` selects who owns event scheduling: `native` (the default), `compare` or `melonds`.
`ntr::Sched` (`runtime/src/sched.hpp`) owns the event list, the deadline arithmetic, the target
computation and the dispatch pass; the event bodies stay in melonDS, which also keeps
`RegisterEventFuncs` (mirrored into `ntr::Sched`, which needs the bodies to call them).

- **`compare`** leaves melonDS authoritative and checks `ntr::Sched` against it on every decision:
  the deadline each request produces, whether a second request for an armed id is dropped, the
  armed mask at both ends of a dispatch pass, the id/funcid/param/deadline/lateness and the order
  of every dispatch, the pull-in CPU, and the next target. The run exits non-zero on any mismatch
  **or** if nothing was compared, and prints the comparison count either way. Observation hooks
  already on `melonDS::NtrSched` (a ledger) are chained, so `NTR_SCHED=compare` and
  `NTR_SCHED_LEDGER` can be used together.
- **`native`** makes `ntr::Sched` authoritative. melonDS's `SchedList`/`SchedListMask` become a
  mirror that the runtime pushes before a savestate is written and pulls after one is read, because
  melonDS's savestate layout is still the state of record. Moving that storage is a later slice; so
  is sleep mode, which `NDS::RunSystemSleep` still services from the mirror and which this build
  never reaches (`NDS::RunFrame` is dead code here).
- **No replay / rollback in `compare`.** Shadow state is not rewound, so a replayed frame would be
  compared against a scheduler that has moved on. Combining `compare` with `NTR_STATE_TEST` or an
  enabled `KQ9E_NET_ROLLBACK` is a hard error, as it is for `NTR_LCD=shadow`, rather than a caveat in
  this file. `native` has no such restriction and is covered by `NTR_STATE_TEST`.
- **The contract.** Eight rules, lettered (a)-(h) in `runtime/src/sched.hpp`, are what a
  replacement has to keep and what a tidier design breaks: the one-shot base clock, the periodic
  phase lock, cancel preserving the deadline, the dropped second schedule, the ascending-id
  single-pass dispatch over a mask snapshot, the pull-in CPU, the 64-cycle iteration clamp and its
  8-cycle margin, and the savestate layout. `runtime/tests/test_sched.cpp` has one ROM-free test
  per rule, and `runtime/tests/test_sched_shadow.cpp` checks that the comparator actually fails on
  an out-of-order dispatch, a wrong deadline, a wrong target and an empty run.
- **The clamp is load-bearing.** `kMaxIterationCycles = 64` is not an optimisation: timers, the 3D
  engine and the ARM7 catch-up learn about elapsed cycles only when the loop comes round, so
  widening it lengthens timer IRQ latency without failing anything in the scheduler's own tests.

## Timer authority and shadow comparator (NTR_TIMERS)

`NTR_TIMERS=melonds|compare|native` controls both CPUs' four timers. Default is `native`, since the
timer savestate seam gave `TimerNative` the write-through and load-time re-sync the other seven
already had (see "Who owns each subsystem by default"). `shadow` is accepted as an alias for
`compare`.

- **`compare` / `shadow`:** Runs the pure `ntr::Timers` model (`runtime/src/timers.{hpp,cpp}`) in
  parallel with melonDS's `NDS::RunTimers` via `ntr::TimerShadow`
  (`runtime/src/timer_shadow.{hpp,cpp}`), comparing each timer's full 32-bit fixed-point `Counter`,
  16-bit `Reload`, 16-bit `Cnt`, and the exact sequence of timer IRQ raises with their timestamps.
  Runtime refuses to start `compare`/`shadow` when `NTR_STATE_TEST` is set or
  `KQ9E_NET_ROLLBACK != "0"`. `finish_compare()` exits nonzero on any mismatch or zero `RunTimers`
  calls. The destructor only detaches and does not log a spurious failure if `run()` never happened.
- **`native`:** Routes all `TMxCNT_L`/`TMxCNT_H` reads and writes and `RunTimers` directly to
  `ntr::Timers` via `melonDS::NtrTimer` (`TimerNative`). melonDS's `RunTimers`/`HandleTimerOverflow`
  body is skipped (`melonds_run_timer_calls=0`) and `TimerNative` raises IRQs directly via
  `nds->SetIRQ(cpu, irq)`.
- **What remains unexercised on KQ9E.** Over the 9,000-frame warp run, only ARM7 `TM0` and `TM1`
  are ever enabled (both prescaler 64, no cascade, IRQ enabled). All four ARM9 timers, ARM7
  `TM2`/`TM3`, prescalers 1/256/1024, and cascade chaining are covered only by the ROM-free
  `test_timers` unit test (inside `test_input`).

## RTC authority and shadow comparator (NTR_RTC)

`NTR_RTC` selects who owns the real-time clock: `native` (the default), `melonds`, `compare`,
or `shadow`. `compare` is an alias for `shadow`: in `shadow`/`compare` melonDS is
authoritative and our model is compared against it; in `native` our model is authoritative and
melonDS's RTC logic is bypassed.

- **No replay / rollback.** `shadow`/`compare` and `native` are mutually exclusive with replay:
  the shadow refuses to start when `NTR_STATE_TEST` is set or `KQ9E_NET_ROLLBACK` is enabled, the
  same contract as the other comparators.
- **`shadow` / `compare`:** Compares the serial register protocol state machine
  (command/parameter/result bytes, IO/CS/SCK/SIO, byte counters), the full
  date/time/status/alarm/DSi register state, the 32 kHz tick and `TimerError`, and the delivered
  IRQ sequence with timestamps. It fails loud on the first mismatch, and zero comparisons is a
  failure.
- **`native`:** Our model owns the decisions and writes through into melonDS's `RTC` fields, so
  `DoSavestate` is unchanged and a load re-syncs the model from the restored fields
  (`sync_from_nds()`). The proof counters `melonds_write_calls` and `melonds_clock_timer_calls`
  must both be 0 in native mode.
- **Coverage on KQ9E.** This game reads the RTC over the serial register (7,089 writes in a
  9,000-frame run) and advances the clock, but delivers zero RTC IRQs, so the IRQ/alarm path is
  covered only by ROM-free unit tests, not by gameplay.
- **No host clock.** The RTC is host-clock-free in this build (`Platform::WriteDateTime` is a
  no-op), so a load continues from the restored counters rather than jumping to the host clock.

## Native memory views (NTR_MEMMAP)

`NTR_MEMMAP=compare` builds `ntr::MemMap` (`runtime/src/mem_map.{hpp,cpp}`) alongside melonDS and
checks it. Default off; nothing consumes the map yet, so no mode changes behaviour. This is bus
Stage B: the views, not the decoder.

- **What it derives.** Both CPUs' 4 KiB page maps, from the raw mapping registers only — WRAMCNT,
  the DSi MBK bank and window registers, SCFG_EXT bit 25, and the ARM9's `CP15Control`,
  `DTCMSetting` and `ITCMSetting`. A page names a **bank and a byte offset**, never a host pointer,
  which is what makes two derivations comparable and a wrong page printable. The backing storage
  stays melonDS's: `PhysicalStore` only records how big each bank is.
- **What is compared, at every rebuild.** First the derived intermediates — the shared-WRAM
  assignment, the NWRAM part table and windows, the TCM base and size — against melonDS's own
  `SWRAM_ARM9/7`, `NWRAMMap_*`, `NWRAMStart/End/Mask` and `ARM9.DTCMBase/DTCMMask/ITCMSize`. Then
  every one of the 2 × 1,048,576 pages, with the live side reducing melonDS's pointers to the same
  (bank, offset) pair. Then that every offset lands inside its bank. A mismatch names the CPU, the
  page, the address and both descriptors, and `finish_compare()` exits nonzero; **zero comparisons
  is also a failure**, as for every other comparator here.
- **What it does not prove.** The address-decode rules — which region wins at which address — are
  written the same way on both sides, because melonDS's read functions are the specification. What
  is independently derived is the content of the mapping tables and their expansion into pages.
- **When it rebuilds.** Taps fire *after* melonDS has finished updating its own structures, which
  is the only moment the two can be compared: `NDS::MapSharedWRAM`, `DSi::MapNWRAM_A/B/C`,
  `DSi::MapNWRAMRange`, the SCFG_EXT writers, and the CP15 paths. The CP15 taps sit at the *call
  sites* of `UpdateDTCMSetting`/`UpdateITCMSetting`, not inside them: a control-register write
  recomputes DTCM and only then ITCM, so a tap inside the first would compare against melonDS's own
  stale `ITCMSize`. On top of that a per-frame `poll()` compares a register snapshot and counts an
  **untapped** change if a mapping register moved with no tap — that is how the tap set is shown to
  be complete, not assumed to be.
- **Empty windows.** An NWRAM window covers nothing wherever its degenerate start sits, and melonDS
  leaves `NWRAMStart/End` at 0 until `MapNWRAMRange` runs at least once, while the same register
  value read as a window puts both ends at `0x03000000`. The comparison treats both as empty rather
  than comparing the encoding of emptiness.
- **Measured on this game** (green and red routes, 9,000 frames each, identical results):
  23,069,387 comparisons, 0 mismatches, **11 rebuilds — all between frame 0 and frame 7** and none
  afterwards, 0 untapped changes. That is the census's "mapping is static for the life of a
  session" turned into a check rather than an observation. The map itself: `WRAMCNT=3` all session,
  so the **ARM9 has no shared WRAM at all** and the ARM7 has all 32 KiB; the ARM9 sees NWRAM B
  (0x03740000-0x037C0000, 8 parts) and C (0x03700000-0x03740000, 8 parts), the ARM7 sees NWRAM A
  (0x037C0000-0x03800000, 4 parts); ITCM covers 0x00000000-0x01FFFFFF mirroring 32 KiB, DTCM is
  16 KiB at 0x02FE0000.
- **Unexercised in-game:** no page has more than one NWRAM write target, so the multi-part write
  fan-out (`nwram fan-out pages=0`) is covered only by the ROM-free test, as are the other three
  shared-WRAM configurations and main-RAM mirroring (this is a DSi title with 16 MiB, so main RAM
  does not mirror).

