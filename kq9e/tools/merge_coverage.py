#!/usr/bin/env python3
"""Add call targets seen in ndsrecomp coverage manifests that dsd missed to functions.txt.

Usage: merge_coverage.py functions.txt [--rom DECRYPTED.nds] MANIFEST.json [MANIFEST.json ...]

Indirect targets (function pointers) count too, except return points (an address right after a call instruction,
where a thread resumes after a context switch); telling those apart needs the decrypted ROM (--rom).

Only [main] is touched (0x02004000..MAIN_END). A coverage-only function's size runs up to the
next known function start; a dsd function that contains the new start is
truncated at it, since a call target is a stronger fact than dsd's guessed end.
"""
from __future__ import annotations

import json
import struct
import sys
from pathlib import Path

# Module ranges coverage call targets are sorted into (run addresses). arm9i: the TWL-only binary, which the
# startup code copies to the end of main's BSS (see recompiler/src/program.cpp).
MODULES = {"main": (0x02004000, 0x02127260), "arm9i": (0x021870A0, 0x021870A0 + 0x4780)}
MAX_SIZE = 0x10000  # a coverage-only function runs to the next known start (only a sanity cap)
# Indirect "entries" from these are threads resuming wherever they were interrupted (any instruction), not functions:
# OS_LoadContext's return and OS_IrqHandler_ThreadSwitch's (KQ9E addresses).
RESUME_CALLERS = [(0x02017F04, 0x02017F60), (0x01FF8148, 0x01FF82A8)]
# dsd false positives: literal pool / rodata that it took for functions (checked by hand).
EXCLUDE = {
    0x0208409C,  # literal pool (pointer 0x020CE520), "called" via a misread Thumb branch
    0x020C8D00,  # rodata just past the end of .text (0x020C8CDC)
}

# Starts no coverage run recorded, found as interpreter fallbacks on ntr (checked by hand): hand-written Thumb state
# handlers placed right after another handler's "bx rX" (merge treats those as return points) or after a literal pool,
# and an arm9i leaf with no prologue.
EXTRA = {
    0x02088998: "t", 0x020889A4: "t",  # state dispatch stubs in front of 0x020889A4's handler
    0x02087C54: "t", 0x02087C58: "t",  # "push {lr}" stub and the entry after its padding halfword
    0x020850B0: "t",                   # after the literal pool that ends 0x02085004
    0x0218A5B4: "a",                   # arm9i leaf (no push, so the prologue scan misses it)
}

HEADER = """\
# Function list for Four Swords Anniversary Edition (KQ9E, DSiWare).
# Facts only: start address, size, instruction set (a = ARM, t = Thumb) and an optional name.
# Imported from a local disassembly analysis, then merged with
# ndsrecomp coverage call targets (tools/merge_coverage.py, tagged !cov).
"""


def code_reader(rom_path):
    """Reads ARM9 main and arm9i code at their run addresses from the decrypted ROM."""
    d = Path(rom_path).read_bytes()
    off, _, ram, size = struct.unpack_from("<4I", d, 0x20)
    segs = [(ram, d[off:off + size])]
    off, _, _, size = struct.unpack_from("<4I", d, 0x1C0)
    if size >= 0x14:
        run, run_size = struct.unpack_from("<2I", d, off + size - 16)
        segs.append((run, d[off + 4:off + 4 + run_size]))

    def read(a, n):
        for base, data in segs:
            if base <= a and a + n <= base + len(data):
                return data[a - base:a - base + n]
        return None
    return read


def after_call(read, a, mode):
    if mode == "a":
        b = read(a - 4, 4)
        if not b:
            return False
        w = struct.unpack("<I", b)[0]
        return (w & 0x0F000000) == 0x0B000000 or (w & 0xFE000000) == 0xFA000000 or (w & 0x0FFFFFF0) == 0x012FFF30
    b = read(a - 4, 4)
    if not b:
        return False
    h1, h2 = struct.unpack("<2H", b)
    return ((h1 & 0xF800) == 0xF000 and (h2 & 0xE800) == 0xE800) or (h2 & 0xFF87) == 0x4780


def prologue(read, a, mode):
    """push {..., lr} (ARM stmdb sp!) or Thumb push {..., lr} / push {...}."""
    if mode == "a":
        b = read(a, 4)
        return bool(b) and (struct.unpack("<I", b)[0] & 0xFFFF4000) == 0xE92D4000
    b = read(a, 2)
    return bool(b) and (struct.unpack("<H", b)[0] & 0xFE00) == 0xB400


def main() -> int:
    out_path = Path(sys.argv[1])
    args = sys.argv[2:]
    read = None
    if args[:1] == ["--rom"]:
        read = code_reader(args[1])
        args = args[2:]
    lines = out_path.read_text().splitlines()
    sections: dict[str, list[list]] = {}
    order: list[str] = []
    cur = None
    for line in lines:
        s = line.split("#", 1)[0].strip()
        if not s:
            continue
        if s.startswith("["):
            cur = s.strip("[]")
            order.append(cur)
            sections[cur] = []
            continue
        parts = s.split()
        sections[cur].append([int(parts[0], 16), int(parts[1], 16), parts[2], *parts[3:]])

    cov: dict[str, dict[int, str]] = {m: {} for m in MODULES}
    indirect: dict[int, str] = {}
    indirect_caller: dict[int, int] = {}
    for f in args:
        try:
            j = json.loads(Path(f).read_text())
        except (OSError, ValueError):
            continue
        for e in j.get("entry_points_arm9", []):
            if e.get("kind") not in ("call", "indirect"):  # direct calls and function-pointer targets
                continue
            a = int(e["addr"], 16)
            mode = "t" if e["mode"] == "thumb" else "a"
            if e["kind"] == "indirect":
                caller = int(e.get("caller", "0"), 16)
                if any(lo <= caller < hi for lo, hi in RESUME_CALLERS):
                    continue
                # Function pointers, but also jump-table cases and thread resume points: decided below.
                if read is not None and not after_call(read, a, mode):
                    indirect[a] = mode
                    indirect_caller[a] = caller
                continue
            for mod, (lo, hi) in MODULES.items():
                if lo <= a < hi:
                    cov[mod][a] = mode

    for a, mode in EXTRA.items():
        for mod, (lo, hi) in MODULES.items():
            if lo <= a < hi:
                cov[mod][a] = mode

    # arm9i is small and has no dsd analysis: every ARM "push {..., lr}" in it starts a function.
    if read is not None:
        lo, hi = MODULES["arm9i"]
        for a in range(lo, hi - 3, 4):
            if prologue(read, a, "a"):
                cov["arm9i"].setdefault(a, "a")

    # Function pointers into arm9i (words anywhere in the code that point at a prologue there).
    if read is not None:
        lo, hi = MODULES["arm9i"]
        for blob_lo, blob_hi in (MODULES["main"], MODULES["arm9i"]):
            for a in range(blob_lo, blob_hi - 3, 4):
                b = read(a, 4)
                if not b:
                    continue
                w = struct.unpack("<I", b)[0]
                t = w & 1
                if lo <= (w & ~1) < hi and prologue(read, w & ~1, "t" if t else "a"):
                    cov["arm9i"].setdefault(w & ~1, "t" if t else "a")

    # BL/BLX targets inside a listed function, right after an instruction that ends control flow (a return or an
    # unconditional branch): separate functions dsd merged (hand-written Thumb returns with "push {lr}; pop {pc}").
    if read is not None:
        def ends_flow(a, thumb):
            # Skip alignment padding (zero halfwords/words) back to the previous instruction.
            step = 2 if thumb else 4
            while read(a - step, step) == b"\0" * step:
                a -= step
            if thumb:
                b = read(a - 2, 2)
                if not b:
                    return False
                h = struct.unpack("<H", b)[0]
                return (h & 0xFF00) == 0xBD00 or h == 0x4770 or (h & 0xF800) == 0xE000
            b = read(a - 4, 4)
            if not b:
                return False
            w = struct.unpack("<I", b)[0]
            return w == 0xE12FFF1E or (w & 0xFFFF8000) == 0xE8BD8000 or (w & 0xFF000000) == 0xEA000000
        targets = {}
        pointer_labels = set()

        def after_computed_jump(t):
            """Thumb: a "bx rX" (not lr) shortly before t, with only straight-line code and branches in between."""
            a = t
            while a - 2 >= t - 0x40:
                a -= 2
                b = read(a, 2)
                if not b:
                    return False
                h = struct.unpack("<H", b)[0]
                if (h & 0xFF87) == 0x4700 and ((h >> 3) & 0xF) != 14:
                    return True
                if (h & 0xFF00) == 0xBD00 or h == 0x4770 or h == 0:
                    return False
            return False
        for mod, (lo, hi) in MODULES.items():
            for a in range(lo, hi - 3, 2):
                b = read(a, 4)
                if not b:
                    continue
                h1, h2 = struct.unpack("<2H", b)
                if (h1 & 0xF800) == 0xF000 and (h2 & 0xE800) == 0xE800:  # Thumb BL / BLX pair
                    off = ((h1 & 0x7FF) << 12) | ((h2 & 0x7FF) << 1)
                    if off & 0x400000:
                        off -= 0x800000
                    t = a + 4 + off
                    if (h2 & 0xF800) == 0xE800:
                        targets.setdefault(t & ~3, "a")
                    else:
                        targets.setdefault(t, "t")
                if a % 4 == 0:
                    w = struct.unpack("<I", b)[0]
                    if (w & 0x0F000000) == 0x0B000000 and (w >> 28) != 0xF:  # ARM BL
                        off = (w & 0xFFFFFF) << 2
                        if off & 0x2000000:
                            off -= 0x4000000
                        targets.setdefault(a + 8 + off, "a")
        # Function pointers into main: Thumb (odd) pointers to code that follows a return, or any pointer to a prologue.
        mlo, mhi = MODULES["main"]
        for blob_lo, blob_hi in (MODULES["main"], MODULES["arm9i"]):
            for a in range(blob_lo, blob_hi - 3, 4):
                b = read(a, 4)
                if not b:
                    continue
                w = struct.unpack("<I", b)[0]
                t, thumb = w & ~1, bool(w & 1)
                if not (mlo <= t < mhi) or t in cov["main"]:
                    continue
                if prologue(read, t, "t" if thumb else "a"):
                    targets.setdefault(t, "t" if thumb else "a")
                elif thumb and ends_flow(t, True):
                    if after_computed_jump(t):
                        pointer_labels.add(t)
                    else:
                        targets.setdefault(t, "t")
        for t, mode in targets.items():
            for mod, (lo, hi) in MODULES.items():
                if not (lo <= t < hi) or t in cov[mod]:
                    continue
                if any(f[0] < t < f[0] + f[1] and f[2] == mode for f in sections.get(mod, [])) and ends_flow(t, mode == "t"):
                    cov[mod][t] = mode

    # Indirect targets reached from just before them, with no function start in between, are case labels of a
    # computed jump inside one routine ("bx rX" through a table of its own labels): labels.txt, not functions.
    local_labels: dict[str, set] = {m: set() for m in MODULES}
    for a, caller in indirect_caller.items():
        if not (0 < a - caller <= 0x400):
            continue
        for mod, (lo, hi) in MODULES.items():
            if not (lo <= a < hi):
                continue
            starts = [f[0] for f in sections.get(mod, [])] + list(cov[mod])
            if not any(caller < st <= a for st in starts if st != a):
                local_labels[mod].add(a)
    if read is not None:
        for a in pointer_labels:
            local_labels["main"].add(a)
            cov["main"].pop(a, None)
    for mod in MODULES:
        for a in local_labels[mod]:
            indirect.pop(a, None)

    # An indirect target is a function if it starts like one, or if nothing known covers it (a jump-table case
    # sits inside the function that owns the table).
    for a, mode in indirect.items():
        for mod, (lo, hi) in MODULES.items():
            if not (lo <= a < hi) or a in cov[mod]:
                continue
            inside = any(f[0] < a < f[0] + f[1] for f in sections.get(mod, [])) or \
                any(c < a < c + 0x40 for c in cov[mod])
            if prologue(read, a, mode) or not inside:
                cov[mod][a] = mode

    # dsd Thumb "functions" nothing calls or points to that are only reached by falling through from the previous
    # instruction (e.g. the "b" ending a hand-written routine): not functions. Dropping them lets that code be part of
    # whatever flows into it. The secure area (hooked BIOS wrappers) is left alone.
    if read is not None:
        ref = set()
        for mod, (lo, hi) in MODULES.items():
            ref.update(cov[mod])
            for a in range(lo, hi - 3, 2):
                b = read(a, 4)
                if not b:
                    continue
                h1, h2 = struct.unpack("<2H", b)
                if (h1 & 0xF800) == 0xF000 and (h2 & 0xE800) == 0xE800:
                    off = ((h1 & 0x7FF) << 12) | ((h2 & 0x7FF) << 1)
                    if off & 0x400000:
                        off -= 0x800000
                    ref.add((a + 4 + off) & (~3 if (h2 & 0xF800) == 0xE800 else ~1))
                if a % 4 == 0:
                    w = struct.unpack("<I", b)[0]
                    if (w & 0x0E000000) == 0x0A000000 and ((w >> 28) == 0xF or (w & 0x01000000)):  # BL / BLX imm
                        off = (w & 0xFFFFFF) << 2
                        if off & 0x2000000:
                            off -= 0x4000000
                        t = a + 8 + off + (((w >> 24) & 1) << 1 if (w >> 28) == 0xF else 0)
                        ref.add(t)
                    if (w & 1) and lo <= (w & ~1) < hi:
                        ref.add(w & ~1)
        dropped = 0
        for mod in [m for m in MODULES if m in sections]:
            keep = []
            for f in sections.get(mod, []):
                a = f[0]
                if f[2] == "t" and "!cov" not in f and a not in ref and not (0x02004000 <= a < 0x02004800):
                    b = read(a - 2, 2)
                    p = struct.unpack("<H", b)[0] if b else 0
                    if not ((p & 0xFF00) == 0xBD00 or p == 0x4770 or (p & 0xF800) == 0xE000 or p == 0):
                        dropped += 1
                        continue
                keep.append(f)
            sections[mod] = keep
        print(f"dropped {dropped} unreferenced fall-through dsd functions")

    added = truncated = 0
    for mod, (lo, hi) in MODULES.items():
        if mod not in sections:
            sections[mod] = []
            order.append(mod)
        funcs = [f for f in sections[mod] if f[0] not in EXCLUDE]
        have = {f[0] for f in funcs}
        for a, mode in sorted(cov[mod].items()):
            if a not in have:
                funcs.append([a, 0, mode, "-", "!cov"])
                added += 1
        funcs.sort(key=lambda f: f[0])
        for i, f in enumerate(funcs):
            nxt = funcs[i + 1][0] if i + 1 < len(funcs) else hi
            if f[1] == 0:
                f[1] = min(nxt - f[0], MAX_SIZE)
            elif f[0] + f[1] > nxt:
                f[1] = nxt - f[0]
                truncated += 1
        sections[mod] = funcs

    with out_path.open("w", newline="\n") as fh:
        fh.write(HEADER)
        for sec in order:
            fh.write(f"\n[{sec}]\n")
            for f in sections[sec]:
                fh.write(" ".join([f"{f[0]:08x}", f"{f[1]:x}", f[2], *f[3:]]).rstrip() + "\n")
    labels_path = out_path.with_name("labels.txt")
    with labels_path.open("w", newline="\n") as fh:
        fh.write("# Targets of computed jumps inside a function (case labels reached with bx through a table of the\n"
                 "# routine's own addresses), from coverage: <module> <address>. Facts only.\n")
        for mod in MODULES:
            for a in sorted(local_labels[mod]):
                fh.write(f"{mod} {a:08x}\n")
    print(f"added {added} coverage-only functions, truncated {truncated} overlapping dsd functions, "
          f"{sum(len(v) for v in local_labels.values())} computed-jump labels")
    return 0


if __name__ == "__main__":
    sys.exit(main())
