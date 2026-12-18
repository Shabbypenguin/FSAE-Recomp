# Starting another DS or DSi recompilation

Start with the two-CPU runtime and the comparison tools, not the Four Swords
defaults. Get one reproducible route through your own game on the reference
hardware model. Then change one thing at a time. If you take only one piece
of this port, look at how it runs **recompiled ARM7 code alongside ARM9**.

This is a Windows-tested work in progress, not a general DS compatibility
claim. The observations below describe KQ9E (US Four Swords Anniversary
Edition) and the routes we exercised. Follow symbols rather than line numbers;
the implementation has already superseded several of the investigation notes.

## Where this tree came from

The starting point was [FFCCEOT-Recomp](https://github.com/JonathanDC64/FFCCEOT-Recomp),
the *Final Fantasy Crystal Chronicles: Echoes of Time* port. We reused its
recompiler, runtime and melonDS integration. We chose to ship one title:
keeping a second frontend, game configs and packaging paths would imply
support we were not testing. The predecessor is engine ancestry, not a
second game selectable in this application. See [NOTICE](../NOTICE.md).

The handoff order was Claude's working ARM7 port, then Gemini's changes on
top (including Windows ARM7 integration fixes, mods and asset tools), then
the work in this repository: isolating Four Swords, testing netplay and
rollback, measuring hardware use and moving individual devices to native
code. The first two stages predate the imported baseline; don't expect
`git blame` to separate them.

The player supplies the dump and generates the game module locally. Keep
your own title's data, generated code and secrets out of the tree and
packages. Review [LEGAL](LEGAL.md) and the licenses of the code you keep;
adapt `tools/check_no_game_data.py` to recognize your own artifacts.

## First boot of a fork

1. **Separate the title from the engine.** `common/` has ROM, NitroFS and
   compression utilities. `recompiler/` decodes instructions, discovers
   control flow and emits C. `runtime/include/ntr/runtime.hpp` is the
   `GameCode` / `Host` / `RuntimeOptions` boundary. Replace the title checks,
   module layout, address lists and hooks in `kq9e/`. Changing the accepted
   game code alone cannot produce a valid module.
2. **Establish the reference configuration first.** In a clean PowerShell
   session, before starting your adapted runner:

   ```powershell
   $env:NTR_LEGACY = '1'
   $env:NTR_RENDERER = 'melonds'
   $env:NTR_ARM7 = 'interp'
   ```

   `NTR_LEGACY=1` selects melonDS for scheduler, SPU, LCD, timers, RTC, DMA,
   SPI and IPC unless explicitly overridden. The renderer and ARM7 execution
   are separate switches. Leave `NTR_AES` unset for the reference path.
   This is still a recompiled ARM9 with a modified melonDS backend, **not**
   stock melonDS. Legacy mode cannot restore removed device code or bypass
   hard-coded boot handlers. Audit `RuntimeImpl::call`, `Arm7Core::swi`,
   the DSiWare handoff and `third_party/CMakeLists.txt` before trusting it.
   Check a known-good boot independently if the reference itself fails.
3. **Record your own inputs and outputs.** Cover boot, menus, a busy scene,
   audio, save/load and any wireless path. Pin the dump revision, generated
   module, executable, initial save, script, frame count and instance slot.
   Capture `NTR_STATE_HASHES`, `NTR_SCHED_LEDGER` and `NTR_LCD_LEDGER` to
   separate files. Repeat unchanged before comparing builds. The Four Swords
   warp scripts are examples of the input format, not tests of your title.
4. **Change one owner.** For example, set `$env:NTR_DMA = 'compare'` with
   legacy mode still on. Fix the first divergence, prove the comparator
   catches a fault, then try `'native'` on the same inputs. Remove that
   override before testing another device in isolation. Check each mode's
   actual spelling and replay restrictions in [TESTING](testing/README.md).

## Recompile the ARM7 without losing synchronization

Leaving ARM7 interpreted is a useful baseline, not a requirement. ARM7 runs
guest software: sound drivers, IPC, interrupt handlers and often SDK threads.
Recompiling ARM9 while replacing those services with guesses throws away a
second implementation you already have in the player's image.

### Find code where it runs, not just where it is stored

Read [ARM7](research/ARM7.md), `recompiler/src/program.cpp` and
`kq9e/tools/arm7_seeds.py` together. KQ9E has startup code at `0x02380000`,
an autoload at `0x037C0000`, and two ARM7i blocks at `0x03040000` and
`0x02F88000`. Recover your own load and run addresses. A DS cartridge need
not have either TWL block. On this title the recompiler needs the readable
modcrypt-removed copy; runtime boot expects modcrypt on. Mixing them up can
produce `unknown module arm7i0` or unexpected interpreter traffic.

Use ARMv4T semantics for ARM7, not ARM9's ARMv5 interworking rules. For
example, loading PC on ARM7 does not switch instruction set as `BX` does.
Preserve ARM/Thumb state, discover callees from seeds, and keep the CPU
indexes separate (`functions7_` versus `functions_`). Equal virtual
addresses need not name the same bytes. A seed list is not a complete
inventory of emitted functions.

### Hand over a running machine

Once ARM7 functions exist, remove the `NTR_ARM7=interp` override. In
`runtime/src/arm7core.cpp`, `Arm7Core::start` imports the post-boot registers
and flags, backs the pipeline offset out of R15 (2 bytes Thumb, 4 ARM),
preserves the instruction set in the start PC and starts a fiber at the
existing ARM7 timestamp. Look for `ARM7: recompiled code takes over at ...`;
here it was `02380000`. A successful menu boot alone does not establish
that the recompiled core ran.

`RuntimeImpl::advance` drives time from ARM9. `run_until` gives ARM7 a
deadline; polling yields back to the scheduler. Preserve the ARM7 view of
memory, IRQ entry, banked state and guest thread switches across that
boundary. Test the startup handshake before debugging sound. For a
regression, switch back to `NTR_ARM7=interp` or bisect a range with
`NTR_ARM7_INTERP=lo-hi` rather than disabling unrelated devices.

Two ARM7 boot fallback addresses remained here: `0x03800000` and
`0x0380FB78`. These are **not** the ARM7 entry point or missing sound-driver
functions. Keep an interpreter escape path while identifying yours.
`NTR_INTERP_CENSUS=<file>` counts instructions inside interpreter loops,
grouped by the PC at `Execute` entry. A single fallback call can account
for many PCs. Check the caller and the live mapping before adding a seed.

### Treat a BIOS call as a timed operation

The 9,000-frame ARM7 count went from **9,414,597 interpreted instructions
to 327** after handling two software interrupts (SWIs). The remainder was
boot code on that route. The hot PCs were in FreeBIOS, not missing game
functions. Inspect `Arm7Core::bios_swi` and `arm7_hle_swi` before deciding
that a large interpreter count calls for more recompilation.

| TWL FreeBIOS service | Measured ARM7 cost here | What a result-only test misses |
|---|---:|---|
| `0x1C` GetVolumeTable | 49 cycles | 22 interpreted instructions are not 22 cycles. Repeated calls move the next scheduling boundary. |
| `0x0E` GetCRC16 | `55 + 50 × halfwords` for nonempty input | `halfwords = byte_count >> 1`. The observed 56-halfword call took 2,855 cycles. Six words written below the stack pointers also had to match. |

Measure the full dispatch, handler and return against the BIOS you load.
A wrong constant can pass return-value checks, boot and short comparisons,
then shift an IRQ or IPC exchange and diverge hundreds of frames later.
Compare the first differing event timestamp, not just the eventual bad
frame. The CRC formula is for the observed nonempty path, not a hardware
specification or a claim about zero-length calls.

The two high-level replacements check the loaded BIOS dispatcher and
handler signatures at startup (`arm7_swi_hle_check_bios`). A mismatch
disables the affected replacement and leaves the interpreter available.
`NTR_SWI_VERIFY=1` adds an optional first-call differential check against
the interpreter, including cycles and relevant register/stack effects;
failure disables the replacement. Signature checks are not proof that
every BIOS revision or argument combination behaves identically.

## The comparison method worth keeping

The reusable parts are the device models, not KQ9E's coverage assumptions.
Start in `runtime/src/` with `sched`, `lcd_state`, `timers`, `rtc`, `dma`,
`spi`, `ipc` and `mem_map`. The corresponding shadow and integration code
shows how to compare a model while another implementation still owns the
machine. Keep game addresses and title-specific policy out of the model.

1. Write a small deterministic model with explicit inputs: register writes,
   timestamps, mapping changes and events. Test it without a ROM.
2. Let melonDS remain authoritative. Feed the model the same inputs and
   compare decisions, deadlines, reads, IRQs and side effects. Count actual
   comparisons separately from internal assertions. **Fail the run on a
   mismatch or zero comparisons.** A counter showing zero mismatches can
   mean the callback was never installed.
3. **Deliberately inject a fault.** Change an expected bank or dispatch
   order in a throwaway test build. Require a nonzero exit and the expected
   first mismatch. Our wrong-bank test failed in both the live comparator
   and ROM-free test; the scheduler caught an ordering fault on dispatch 10.
   Remove the fault and repeat. Also verify that disabling observation
   leaves the reference artifacts unchanged.
4. Transfer authority and count calls to the old implementation. DMA can
   copy the right bytes while stalling the CPU at the wrong time. Check
   the scheduler ledger as well as hashes, pixels and audio. Prove the old
   handler stopped running on the path you claim to own.
5. Write through to the state the serializer actually saves, then rebuild
   derived state on load. Test replay and rollback under native ownership.
   Some shadows do not rewind and deliberately reject these modes. Run
   those comparisons forward-only, then test replay separately. Do not
   promote a default on forward execution alone.

## Four Swords observations, not DS rules

These are measurements or title-specific design choices, **not a deletion
list for a fork**. Start a new census on your own routes. The historical
[bus census](research/BUS_CENSUS.md) counted 119,089,475 events over 9,000 frames;
DMA, interpreter and audio fetches bypassed a CPU-only view. Its counts
predate subsequent BIOS replacements.

| Area | What happened here | What to check in another title |
|---|---|---|
| Scheduler | 17 of 25 event IDs did not dispatch: Wi-Fi, display FIFO, both CPUs' ROM and SPI transfers on each of two cart slots (8), SDIO, DSi NWifi, camera transfer, DSP, DSP HLE and both cart-power events. Camera **IRQ** and SD/MMC transfer were live. | Count synchronous register paths as well. Some unused handlers were removed here; check the vendor changes before assuming the legacy switch restores them. |
| Memory | `WRAMCNT=3`: ARM7 held all 32 KiB shared WRAM, ARM9 none. ARM9 saw NWRAM B/C; ARM7 saw A and its private 64 KiB. All 11 measured map rebuilds were in frames 0–7. | Re-derive MBK windows, mirrors, CP15 mappings and remaps after load. A different title can switch banks during play. |
| Graphics | Four Swords uses the 2D path, not a 3D scene renderer. | Use the reference renderer first. Test GX, 3D composition, capture, FIFO and mid-scanline writes where your game uses them. |
| DMA and timers | Ordinary DMA used immediate copies; ARM9 DMA3 accounted for 40,513 of 40,517 starts. No observed repeat, timed starts or DMA IRQs. Only ARM7 TM0/TM1 were enabled. | Exercise display, sound, cart, repeat, cascade and IRQ paths. DSi NDMA is separate. |
| SPI | 890 firmware and 46 touch transfers, no PowerMan or SPI IRQ. Busy was polled 30,145 times. | Device selection, completion time, transfer width and interrupts may all matter. |
| Wireless | 19 synchronous `FireTX` calls and 18 power transitions, no observed radio reply. Our multiplayer replaces WM above the radio with a relay. | [Wi-Fi](research/WIFI.md) explains why the radio was not load-bearing **here**. A title using the real radio protocol cannot inherit that conclusion. |
| Boot and storage | DSiWare reads the title and `public.sav` on virtual NAND. Zero cart transfers did not eliminate direct cart reads, secure-area handling, slot state or savestate identity. | Read [CART_BOOT](research/CART_BOOT.md) and [STORAGE](research/STORAGE.md). A retail DS cartridge may depend on the very transfers and backup chip this title bypasses. |

Also replace `kq9e/config/`, title-specific startup and IRQ hooks, WM
addresses, desync masks, input scripts, mod archive formats and save layout.
Do not port a desync exclusion by address: first prove which bytes are
per-console presentation and which change the simulation.

## Symptoms that sent us in the wrong direction

| Symptom | Check before changing the emulator |
|---|---|
| Both peers become parents, link frame stays at zero, joiner never scans. | An advanced save shifted the scripted menu presses. Copy the pristine seed for **each** run and log its hash. A scan retry cannot fix a scan that never started. See [testing/netplay.md](testing/netplay.md). |
| State hashes, scheduler ledger and WAV differ but the LCD ledger agrees. | The wireless instance slot affects the MAC. Compare serially on the same slot with other instances closed. Don't kill another worktree's test by process name. |
| Tests pass immediately after a linker `permission denied`. | The executable was locked and the tests ran yesterday's binary. Require a successful build before testing, check the executable and generated module paths, and use an isolated build directory. |
| A clean Git merge leaves the vendor patch guard failing. | Two branches regenerated `third_party/melonds-local.patch`. Merge the vendor source, regenerate the patch from the pinned clean baseline, then run `melonds_patch`. Text-merging a generated diff can silently corrupt its hunks. |
| An ARM9 PC inside a known function executes different code at startup. | Temporary CRT0 code at `0x01FF8000` and `0x01FF801C` overlaps later ITCM code at `0x01FF8020`. Never seed these from the final image. [ITCM_FALLBACK](research/ITCM_FALLBACK.md) records 209,456 interpreted instructions before native handling. Current `RuntimeImpl::call` distinguishes three calls by target **and return address**. Remove or gate those KQ9E cases in a fork. |
| A BIOS update brings back interpreter traffic, or a correct SWI result still desyncs. | Check the fallback log, BIOS signatures, timing and stack effects. `NTR_INTERP_CENSUS` once reported a false ARM9 zero because a call site bypassed the observer. Check coverage before celebrating a zero. |
| Forward hashes agree but many frames differ after loading state. | Timers produced 98/119 differing frames in replay testing before write-through and load-time resynchronization. Inspect which copy the serializer reads, not just the live device. |

## What is still unproven

The remaining ARM7 boot fallback is not a general solution for arbitrary
guest code. Native audio still has unsupported-voice fallbacks; renderer
write ordering and unexercised hardware modes need independent tests.
Matching a model derived from melonDS to melonDS cannot catch a shared
mistake. Use independent hardware vectors where available. Neither a
successful four-player join nor a run with zero rollbacks proves that the
warp route or correction path works.

Use [STATUS](../STATUS.md) for the dated record, [ARM7](research/ARM7.md) for the
original handover and [INTERP_ATTRIBUTION](research/INTERP_ATTRIBUTION.md) for what
the counters mean. For each finding you carry into a fork, record the
revision, route, reference, nonzero coverage and first failure under fault
injection. If you don't have those for your title, mark it unverified.
