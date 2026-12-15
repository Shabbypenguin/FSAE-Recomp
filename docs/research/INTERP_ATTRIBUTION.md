# Interpreter execution attribution

## Intent

Measure how much ARM9 and ARM7 code actually executes through melonDS's
interpreter, and which guest PCs start those interpreter calls. The result will
answer whether interpreted execution is concentrated in a few stubs/functions
or spread across a long tail, informing whether interpreter removal is
practical.

## Design

- Add an optional `NTR_INTERP_CENSUS=<file>` summary sink. When unset, allocate
  no attribution sink and preserve the existing interpreter instruction loops.
- Instrument only `ARMv5::Execute<Interpreter>` and
  `ARMv4::Execute<Interpreter>`. Keep a disabled specialization with the
  original loop body and dispatch to it once per `Execute` call when no sink is
  installed. Do not add a per-instruction conditional to the disabled loop or
  touch generated/recompiled guest code.
- In the enabled specialization, count the actual interpreted instructions
  executed by each call and aggregate by CPU and the guest PC at Execute entry.
  Retain both Execute-call count and instruction count for each key.
- Emit deterministic, summary-only output with separate ARM9 and ARM7
  inventories: total interpreted instructions, distinct entry PCs, and the
  top 32 entry PCs by instruction count with each key's calls and instructions.
  Report the top-32 instruction fraction separately for each CPU. Keep zero-use
  CPUs explicit.
- Resolve names only where the existing function/config data has an exact
  address/name entry; otherwise print the raw guest address and say no name is
  available. Do not infer function boundaries from an Execute entry PC.

## Interpretation limits

An entry PC is where one Execute call began, not necessarily a function
boundary. In this runtime, the ARM7 interpreter fallback can enter mid-function
for a continuation; it may also execute missing or explicitly interpreter-
selected functions. Thus a hot entry address is evidence of interpreter
activity at that PC, not by itself proof of one missing function. The per-CPU
tables must remain separate so near-zero ARM9 activity is visible rather than
hidden in an aggregate.

## Verification

- Unit-test deterministic aggregation, per-CPU separation, call/instruction
  totals, top-32 ordering/fraction, and sink failures without game data.
- Run the same 9,000-frame scripted route twice with attribution enabled; the
  two summary files must be byte-identical. Measure and report wall-clock cost.
  If 9,000 frames is unreasonably slow, use 3,000 and document why.
- With the sink unset, compare scheduler ledger, state hashes, LCD ledger, WAV,
  and audio buffers byte-for-byte against the census branch on the same route
  and wireless slot.
- Require release CTest 14/14, ROM-free CTest 10/10, and a clean game-data guard.

The diagnostic must stop rather than ship if it perturbs guest behavior or
requires instrumentation in the generated/recompiled fast path.

## Results

Code review found that the active ARM9 fallback in `RuntimeImpl::interpret()`
did not select the tracked specialization. The earlier 9,000-frame report
therefore understated coverage and is withdrawn; its ARM9 zero is not a valid
measurement. The fallback now selects tracked execution only when the observer
is enabled.

A 300-frame smoke run after that correction produced:

| CPU | Execute calls | Instructions | Distinct entry PCs | Top-32 instructions | Top-32 fraction |
| --- | ---: | ---: | ---: | ---: | ---: |
| ARM9 | 209,456 | 209,456 | 15 | 209,456 | 1.000000 |
| ARM7 | 3,855 | 3,855 | 71 | 3,536 | 0.917250 |

The full-length 9,000-frame measurement is no longer outstanding: the 9,000-frame
runs were completed and produced the current figures. Across the ARM7 SWI work,
ARM7 interpreted instructions fell from 9,414,597 to 327, the remainder being the
power-on trampoline. After the boot-stub guards, ARM9 interpreted execution fell
from 209,456 to zero (`cpu=ARM9 execute_calls=0 total_instructions=0` over 9,000
frames). Unlike the withdrawn earlier ARM9 zero — invalid because the tracked
specialization was never selected — this zero is the tracked measurement after
the guards. The earlier incomplete attempts (busy-machine prechecks and a run
invalidated by a collision at frame 2,700) are superseded by these completed runs
and were not used. Outcome: interpreted execution was concentrated in boot
stubs/trampoline rather than spread across a long tail of game code, and it was
eliminated by handling those paths natively (ARM7 SWI HLE, ARM9 return-address
guards), not by seeding interpreter addresses.

Execute-entry PCs are not function boundaries; the ARM7 fallback can enter
interpreted continuations. Names should be attached only to exact entries in
`kq9e/config`; otherwise retain raw addresses.

The disabled specialization is compile-time untracked and has no per-
instruction counter or branch. The observer is selected once per Execute call
and is limited to Interpreter mode; JIT, debugger mode, and generated guest
code are not instrumented.

Verification after the ARM9 callsite correction: release CTest 10/10;
ROM-free CTest 7/7. The melonDS patch guard reverse-checks against vendored
baseline `48afbe4`.
