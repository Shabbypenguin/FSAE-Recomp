# ARM9 ITCM Interpreter Fallback (`0x01ff8000..0x01ff8038`)

Investigation of the **209,456** ARM9 interpreted instructions recorded by `NTR_INTERP_CENSUS` over 9,000 frames. **Read-only finding** — no changes were made to the interpreter, recompiler, or `kq9e/config/functions.txt`.

**Update (superseding the recommendation below):** master now handles these CRT0 boot stubs natively, using return-address guards — the guards work around exactly the address-reuse hazard identified below. Measured over 9,000 frames, ARM9 interpreted execution is now zero (`cpu=ARM9 execute_calls=0 total_instructions=0`), and ARM7 is down to 327 instructions of power-on trampoline. The reasoning that recompiling by address is unsafe still stands; the interpreter remains only as a safety net for unseeded paths.

## Summary

| Question | Finding |
|---|---|
| **What is at `0x01ff8000`?** | Temporary NitroSDK **CRT0 ARM9↔ARM7 boot-handshake stubs** copied into ITCM by `Entry` (`0x02004800..0x02004a27`) **before** the autoloader populates ITCM. |
| **Why does it run through the interpreter?** | `Entry` calls `0x01ff8000` (twice) and `0x01ff801c` (once) via `blx r2`. Neither address is in `kq9e/config/functions.txt`, so `RuntimeImpl::call()` falls through to `RuntimeImpl::interpret()`. |
| **What about the `0x01ff8020..0x01ff8038` overlap?** | `0x01ff8020` in `functions.txt` (`d0 a`) is the **post-autoload** ITCM function. During boot, `Entry` temporarily overwrites `0x01ff801c..0x01ff804f` (52 bytes) with a different handshake stub, enters at `0x01ff801c`, and executes straight through `0x01ff8020..0x01ff8038` inside the interpreter. |
| **Is it fixed across routes?** | **Yes.** `warp2p-green.txt` and `warp2p-red.txt` produce the exact same 15 PCs, call counts, and total (**`209,456`**). |
| **Recommendation** | **(c) Keep interpreted as a boot-only, bounded shim** (do **not** seed `0x01ff8000` or `0x01ff801c` in `functions.txt`) — **superseded by later work:** master now handles the stubs natively using return-address guards, with ARM9 interpreted execution measured at zero over 9,000 frames; the interpreter remains only as a safety net for unseeded paths. |

## 1. What is actually at `0x01ff8000..0x01ff8038` when it executes

The NitroSDK autoload descriptor at `0x021275c0` defines an ITCM section at `0x01ff8000` of size `0x2c0` bytes (`0x01ff8000..0x01ff82bf`). In that static autoload image, however, **`0x01ff8000..0x01ff801f` is all zeros**, and `0x01ff8020` holds the start of the real seeded ITCM function (`01ff8020 d0 a`).

Before invoking the autoloader, `Entry` (`0x02004800..0x02004a27`) executes two runtime copies into ITCM:

1. **First stub (`0x02004890..0x020048a8`):** Copies 28 bytes (7 instructions) from `0x02004fc8` to `0x01ff8000..0x01ff801b`. This is a poll-and-delay loop that reads a shared boot-sync halfword (`0x02fffc28`), compares it against the target state in `r1`, returns if equal, and otherwise burns a 16-iteration countdown loop before re-polling:
   - Called at `0x02004884` (returns to `0x02004888`), and
   - Called at `0x020048b8` (returns to `0x020048bc`, waiting for sync value `4`).
2. **Second stub (`0x020048c4..0x020048e0`):** Copies 52 bytes (`0x34`, 13 instructions) from a literal source pointer (`[0x02004ffc]`) into `0x01ff801c..0x01ff804f` — **temporarily overwriting the start of the `0x01ff8020` region**:
   - Called at `0x020048ec` (returns to `0x020048f0`, waiting for sync value `8`).

Once `Entry` completes the boot handshake, the autoloader copies the final ITCM image over `0x01ff8000..0x01ff82bf`, replacing both temporary stubs with the real functions configured in `kq9e/config/functions.txt` (`01ff8020`, `01ff80f0`, `01ff8148`).

*(Note: `runtime/src/runtime.cpp:1839` mentions "overlay 24" in a generic comment on `can_interpret()`. For the actual observed entries in KQ9E, both return addresses — `0x02004888` and `0x020048f0` — are inside `Entry`, not overlay 24.)*

## 2. Why it runs through the interpreter (and why seeding it is unsafe)

In `kq9e/config/functions.txt:5677-5680`:
```text
[itcm]
01ff8020 d0 a
01ff80f0 58 a
01ff8148 160 a
```

- `Entry` branches indirectly (`blx r2`) to **`0x01ff8000`** and **`0x01ff801c`**.
- Neither address exists in `functions.txt`, so `RuntimeImpl::call()` (`runtime/src/runtime.cpp:1781-1792`) falls back to `RuntimeImpl::interpret(target, cpu.r[14])`.
- **Seeding `0x01ff8000` or `0x01ff801c` from the ROM's autoload image would be actively wrong:**
  - `0x01ff8000..0x01ff801f` is zero-filled in the autoload image, not the 7-instruction poll loop copied from `0x02004fc8`.
  - `0x01ff8020..0x01ff804f` contains **different code** before the autoloader runs than after. A static recompile keyed purely by address cannot represent two different functions occupying the same ITCM addresses at different phases of boot.

## 3. Why `0x01ff8020..0x01ff8038` executes only 1–2 instructions per PC

`RuntimeImpl::interpret(target, stop)` loops `arm.Execute<Interpreter>()` until `pc == stop` (`0x020048f0`). It does **not** jump back into recompiled code if execution walks across a seeded address mid-interpreter.

When `Entry` calls `0x01ff801c` (unseeded), the interpreter executes the runtime-copied 52-byte boot stub starting at `0x01ff801c`, flows sequentially through `0x01ff8020..0x01ff8038`, and returns cleanly to `0x020048f0`. That produces the observed 1–2 instructions at each overlapping PC — it is **not** a mis-seeded `0x01ff8020` entry point; it is simply the interpreter executing the temporary pre-autoload stub that lives at those same addresses during boot.

## 4. Census comparison: `warp2p-green.txt` vs `warp2p-red.txt`

Both 9,000-frame runs report the **exact same** ARM9 interpreter census byte-for-byte:

| PC | Calls (`green`) | Calls (`red`) | Role |
|---|---:|---:|---|
| `01ff8010` | `90,564` | `90,564` | Delay loop decrement (inner loop) |
| `01ff8014` | `90,564` | `90,564` | Delay loop branch (inner loop) |
| `01ff8008` | `5,665` | `5,665` | Exit check (`bxeq lr`) |
| `01ff800c` | `5,664` | `5,664` | Delay counter reload (`16`) |
| `01ff8018` | `5,664` | `5,664` | Outer loop branch back to `01ff8000` |
| `01ff8000` | `5,662` | `5,662` | Shared boot-sync halfword load |
| `01ff8004` | `5,662` | `5,662` | Compare against target sync value |
| `01ff801c` | `2` | `2` | Second stub entry (overwrites `01ff801c..01ff804f`) |
| `01ff8020` | `2` | `2` | Second stub body (overlaps seeded `01ff8020`) |
| `01ff8024` | `2` | `2` | Second stub body |
| `01ff8028` | `1` | `1` | Second stub body |
| `01ff802c` | `1` | `1` | Second stub body |
| `01ff8030` | `1` | `1` | Second stub body |
| `01ff8034` | `1` | `1` | Second stub body |
| `01ff8038` | `1` | `1` | Second stub body |
| **Total** | **`209,456`** | **`209,456`** | **15 distinct PCs, 3 interpreter entries** |

The runtime log confirms the 3 entries happen once at boot:
- `01ff8000` (2 calls, `209,448` instructions, first return `02004888`)
- `01ff801c` (1 call, `8` instructions, return `020048f0`)

## 5. Verdict

**Recommendation at the time: (c) Keep interpreted as a boot-only, bounded shim — superseded by later work (see Update at the top).**

- **(a) Seed/recompile by address: No.** Unsafe. `0x01ff8000..0x01ff801f` is zeros in the autoload image, and `0x01ff8020..0x01ff804f` is overwritten with different code before the autoloader runs. Address-only seeding cannot safely distinguish the temporary CRT0 stub from the permanent ITCM function.
- **(b) HLE: Possible later, low priority.** One could hook the three call sites in `Entry` (`0x02004884`, `0x020048b8`, `0x020048ec`) to bypass ITCM execution entirely, but exact boot-cycle timing matters (as seen with ARM7 SWIs `0x1C` and `0x0E`).
- **(c) Leave as-is (recommended at the time):** This is a **strictly boot-only, bounded, deterministic 209,456-instruction handshake** (~0.2% of total boot/gameplay cost, 0 instructions after `Entry` finishes). Combined with ARM7's 327-instruction boot trampoline (`0x03800000`, `0x0380fb78`), the interpreter is **zero game code** across 9,000 frames on both routes. **Superseded:** master now handles the stubs natively via return-address guards, so this is no longer the mechanism in use — ARM9 interpreted execution measures zero (`cpu=ARM9 execute_calls=0 total_instructions=0`) and the interpreter remains only as a safety net for unseeded paths.
