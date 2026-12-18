# NTR_BUS_CENSUS is a summary-only diagnostic, inert when unset; this is its
# shipped-behavior specification and the oracle for diffing memory-takeover
# Stages C/D/E.
# Source citations refer to 299e840; re-locate every site by symbol against current HEAD, never by line number.

# Bus Census Design

## Intent

Measure which callers use the melonDS general bus, plus which pages the
recompiler's ARM9/ARM7 slow paths access. The output is a deterministic
summary to guide the order of remaining hardware-model work.

## Scope

- Add optional `NTR_BUS_CENSUS=<file>` instrumentation, disabled by default.
- Record slow-path CPU accesses by CPU, width, direction, and 4 KiB page.
- Record general-bus accesses by one of the twelve specified origins, with
  read/write access and byte totals. Keep `OTHER` as a distinct row.
- Count DSi-to-NDS base delegations separately as
  `base_forward_delegations`; they do not create a second bus event or origin.
- Split all counters into boot and running phases. Boot starts when the census
  tap is installed after console construction and includes `Reset()` and direct
  boot; running starts after `nds->Start()`.
- Emit only a summary at exit: top 32 slow-path pages, deterministically sorted,
  and the complete origin inventory. Output is LF-only and contains no host
  timestamps, pointers, or paths.
- Add a ROM-free unit test for counters, nested origin scopes, reconciliation,
  and sink-write failure.

## Interface and implementation

Use the existing melonDS `NDS.h` tap pattern. Attach the optional tap after
console construction and before `Reset()`. With the environment variable
unset, allocate no census object and leave all taps null. Use nestable RAII
origin scopes at the actual CPU, DMA/NDMA, SPU, interpreter, CP15, HLE, DSP,
and boot call sites; untagged entries remain `OTHER`.

Count each DSi bus override once. When it delegates to the NDS base method,
record one `base_forward_delegations` diagnostic and suppress the base
method's second event, preserving the caller's origin.

Aggregate pages sparsely and origins in fixed buckets. Validate nonzero
gameplay-route records, scope balance, origin-count reconciliation, and every
sink write; any failure is fatal rather than silently producing an incomplete
census. Do not record per-event data or timestamps.

## Approaches considered

1. **Central tap plus call-site scopes (chosen):** observes accesses at bus
   entrypoints and attributes them through one shared, nestable scope. This
   covers direct bus users and makes deduplication and reconciliation local.
2. **Counters at each caller:** avoids a central tap but duplicates accounting,
   risks missed callers, and makes forwarding/deduplication harder to validate.
3. **Per-event logging:** rejected because it creates excessive output and is
   explicitly outside this summary-only slice.

## Non-goals

No mapping-mutation, IRQ, halt, or input instrumentation. Do not change device
behavior, guest timing, `WifiAP`, or netplay. If census instrumentation changes
emulated timing in a way that cannot be avoided, stop rather than ship it.

## Verification

Compare unset-census scheduler ledger, state hashes, LCD ledger, WAV, and audio
buffers byte-for-byte against unmodified master `32521bc`, including boot.
With census enabled, run the same 9,000-frame gameplay script twice and require
byte-identical census files. Require 14/14 release tests, 10/10 ROM-free tests,
the game-data guard, and the census unit test.

## Measured acceptance (2026-12-13)

Two serial 9,000-frame runs of `tools/netplay-scripts/warp2p-green.txt`, each
starting from a fresh copy of `build/release/netplay-seed/save_P1.sav`, produced
identical 9,562-byte census files. Each recorded 119,089,475 bus events and
63,649,473 base-forward delegations. The route exercised the scripted
menu-to-Chambers gameplay path.

Origin totals are events / bytes; the second table gives per-CPU read/write
events/bytes in the order ARM9 read, ARM9 write; ARM7 read, ARM7 write.

| Origin | Boot events / bytes | Running events / bytes |
|---|---:|---:|
| CPU_SLOW | 0 / 0 | 34,671,264 / 110,724,979 |
| DMA | 0 / 0 | 45,308,450 / 113,267,604 |
| NDMA | 0 / 0 | 6,150,656 / 24,602,624 |
| SPU_FETCH | 0 / 0 | 13,115,980 / 52,463,920 |
| SPU_CAPTURE | 0 / 0 | 0 / 0 |
| INTERP9 | 2 / 8 | 5,673 / 11,346 |
| INTERP7 | 6 / 24 | 19,254,686 / 72,738,840 |
| CP15_FILL | 0 / 0 | 0 / 0 |
| HLE7 | 0 / 0 | 72 / 72 |
| BOOT | 582,686 / 2,330,711 | 0 / 0 |
| DSP | 0 / 0 | 0 / 0 |
| OTHER | 0 / 0 | 0 / 0 |

| Origin | Boot ARM9 R / W; ARM7 R / W | Running ARM9 R / W; ARM7 R / W |
|---|---|---|
| CPU_SLOW | 0/0, 0/0; 0/0, 0/0 | 4,407,594/10,122,409, 7,035,594/25,024,056; 3,693,936/9,214,662, 19,534,140/66,363,852 |
| DMA | 0/0, 0/0; 0/0, 0/0 | 22,654,224/56,633,800, 22,654,224/56,633,800; 1/2, 1/2 |
| NDMA | 0/0, 0/0; 0/0, 0/0 | 0/0, 0/0; 3,075,328/12,301,312, 3,075,328/12,301,312 |
| SPU_FETCH | 0/0, 0/0; 0/0, 0/0 | 0/0, 0/0; 13,115,980/52,463,920, 0/0 |
| SPU_CAPTURE | 0/0, 0/0; 0/0, 0/0 | 0/0, 0/0; 0/0, 0/0 |
| INTERP9 | 2/8, 0/0; 0/0, 0/0 | 5,668/11,336, 5/10; 0/0, 0/0 |
| INTERP7 | 0/0, 0/0; 6/24, 0/0 | 0/0, 0/0; 17,115,803/64,183,440, 2,138,883/8,555,400 |
| CP15_FILL | 0/0, 0/0; 0/0, 0/0 | 0/0, 0/0; 0/0, 0/0 |
| HLE7 | 0/0, 0/0; 0/0, 0/0 | 0/0, 0/0; 32/32, 40/40 |
| BOOT | 79,788/319,152, 385,165/1,540,637; 0/0, 117,733/470,922 | 0/0, 0/0; 0/0, 0/0 |
| DSP | 0/0, 0/0; 0/0, 0/0 | 0/0, 0/0; 0/0, 0/0 |
| OTHER | 0/0, 0/0; 0/0, 0/0 | 0/0, 0/0; 0/0, 0/0 |

Base-forward delegations were 582,690 during boot and 63,066,783 while
running. `OTHER` had zero callers in both boot and running phases: all observed
accesses at the instrumented bus entrypoints received a named origin on this
route. Zero DSP, CP15_FILL, and SPU_CAPTURE totals mean those paths were not
exercised on this route; they are not evidence those paths are dead.
Boot had zero CPU slow-path accesses: its bus traffic was attributed to BOOT
and the two interpreter origins.

The large `INTERP7` total is genuine ARM7 interpreter traffic, not a recompiled
ARM7 accessor mislabeled as interpreted. `third_party/melonDS/src/ARM.cpp:1316-1349`
sets that origin only in `ARMv4::BusRead*`/`BusWrite*`, which call the
corresponding `NDS.ARM7Read*`/`ARM7Write*` accessors. In the normal ARM7
recompiler path, `runtime/src/runtime.cpp:639-644` creates `Arm7Core` when
ARM7 functions are available, and `runtime/src/runtime.cpp:943-945` dispatches
to `arm7_->run_until`. Its recompiled-code slow-path helpers are instead
tagged `CPU_SLOW` in `runtime/src/arm7core.cpp:109-147`. Unavailable or
explicitly interpreter-selected functions fall back through
`runtime/src/arm7core.cpp:420-428` to `Arm7Core::interpret`; that loop executes
one instruction at a time with `ARMv4::Execute<Interpreter>` at
`runtime/src/arm7core.cpp:524-530`. Therefore the 19,254,686 running `INTERP7`
accesses represent memory accesses made during interpreted ARM7 execution,
not just the two expected boot addresses. The census attributes accesses, not
guest PCs, so this establishes substantial interpreter-path activity but
does not identify which functions contributed it or imply that the whole ARM7
core ran interpreted.

The running slow-path CPU/width/direction access totals were:

| CPU | Width | Read | Write |
|---|---:|---:|---:|
| ARM9 | 1 | 25 | 52,022 |
| ARM9 | 2 | 3,753,946 | 1,481,127 |
| ARM9 | 4 | 653,623 | 5,502,445 |
| ARM7 | 1 | 945,744 | 1,145,290 |
| ARM7 | 2 | 1,361,925 | 4,168,419 |
| ARM7 | 4 | 1,386,267 | 14,220,431 |

Boot slow-path totals were zero for both CPUs, all widths, and directions.
The top 32 running pages below are in census output order (accesses descending
with deterministic tie ordering); no boot page had accesses.

| # | CPU | Width | Direction | 4 KiB page | Accesses |
|---:|---|---:|---|---:|---:|
| 1 | ARM7 | 4 | write | `037FC000` | 12,704,418 |
| 2 | ARM9 | 2 | read | `04000000` | 3,554,369 |
| 3 | ARM9 | 4 | write | `07000000` | 2,227,452 |
| 4 | ARM9 | 4 | write | `06896000` | 2,219,264 |
| 5 | ARM7 | 2 | write | `037FD000` | 1,918,475 |
| 6 | ARM7 | 2 | write | `04000000` | 1,424,092 |
| 7 | ARM9 | 2 | write | `04000000` | 1,299,905 |
| 8 | ARM7 | 2 | read | `04000000` | 1,267,707 |
| 9 | ARM7 | 4 | read | `04000000` | 1,082,154 |
| 10 | ARM7 | 1 | read | `04000000` | 945,689 |
| 11 | ARM7 | 2 | write | `037FC000` | 762,308 |
| 12 | ARM9 | 4 | read | `04000000` | 611,669 |
| 13 | ARM7 | 1 | write | `037FD000` | 566,833 |
| 14 | ARM9 | 4 | write | `04000000` | 543,535 |
| 15 | ARM7 | 1 | write | `037FC000` | 525,373 |
| 16 | ARM7 | 4 | write | `04000000` | 468,045 |
| 17 | ARM7 | 4 | write | `037FD000` | 385,276 |
| 18 | ARM7 | 4 | write | `037E5000` | 354,392 |
| 19 | ARM7 | 4 | read | `04004000` | 294,665 |
| 20 | ARM9 | 4 | write | `05000000` | 236,816 |
| 21 | ARM7 | 4 | write | `04004000` | 104,797 |
| 22 | ARM7 | 4 | write | `037FE000` | 76,489 |
| 23 | ARM9 | 2 | write | `05000000` | 53,746 |
| 24 | ARM9 | 1 | write | `04000000` | 52,022 |
| 25 | ARM7 | 2 | read | `04004000` | 48,868 |
| 26 | ARM9 | 4 | write | `04001000` | 46,011 |
| 27 | ARM7 | 2 | read | `04808000` | 33,000 |
| 28 | ARM9 | 4 | read | `04004000` | 31,557 |
| 29 | ARM7 | 4 | write | `037E4000` | 30,842 |
| 30 | ARM7 | 2 | write | `037E5000` | 29,570 |
| 31 | ARM9 | 2 | read | `04001000` | 23,700 |
| 32 | ARM7 | 4 | write | `00000000` | 14,882 |

The feature-unset run and an isolated build/run from unmodified commit
`32521bc55743cf20eb861c384e48ef72cae7194f` used the same script, wireless
slot, and fresh seed save. Scheduler ledger (322,612,866 bytes), state hashes
(205,893), LCD ledger (1,504,946), WAV (28,885,232), and audio buffers
(36,000) were byte-identical, including boot. The enabled runs' scheduler,
state, LCD, WAV, and audio-buffer artifacts were also byte-identical.

Mapping changes, IRQs, halt/wake, and input remain deliberate instrumentation
gaps; these counts describe only the observed bus and slow-path entrypoints.

## What the mapping census led to (Stage B, 2026-12-13)

The three mapping censuses (`map_write` for WRAMCNT, `map_write_mbk` for the DSi MBK registers,
`tcm_write` for CP15) all reported the same shape: every write happens during boot and the
configuration never moves afterwards. That is what made a cached page table the cheap design rather
than a gamble, and `NTR_MEMMAP=compare` (`docs/testing/README.md`) now turns the observation into a
standing check: 11 rebuilds, all between frame 0 and frame 7, 0 untapped changes, and 23,069,387
page and table comparisons with 0 mismatches over 9,000 frames on both warp routes.

`NTR_MEMMAP` also closes part of the gap named above. Mapping *mutation* is still not counted as
bus traffic, but it is no longer uninstrumented: every surface that can move a page is tapped, and
a surface that moved without a tap is reported as `untapped` rather than silently tolerated.
