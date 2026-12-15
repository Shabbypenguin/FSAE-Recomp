#!/usr/bin/env python3
"""Generate KQ9V (EU) recompiler config from KQ9E (USA) config and both ROM dumps.

Stdlib only; run with `python -I`.
Never writes ROM bytes — only addresses, sizes, ISA tags, and comments.
"""

from __future__ import annotations

import argparse
import hashlib
import os
import re
import struct
import sys
from collections import defaultdict
from pathlib import Path

ARM9_SECURE_END = 0x800


def read_rom_sections(path: Path) -> dict:
    data = path.read_bytes()
    arm9_off, arm9_entry, arm9_load, arm9_size = struct.unpack_from("<IIII", data, 0x20)
    arm7_off, arm7_entry, arm7_load, arm7_size = struct.unpack_from("<IIII", data, 0x30)
    gamecode = data[0x0C:0x10].decode("ascii", "replace")
    return {
        "gamecode": gamecode,
        "size": len(data),
        "arm9": data[arm9_off : arm9_off + arm9_size],
        "arm9_load": arm9_load,
        "arm9_entry": arm9_entry,
        "arm7": data[arm7_off : arm7_off + arm7_size],
        "arm7_load": arm7_load,
        "arm7_entry": arm7_entry,
    }


def find_shift_bounds(usa: bytes, eu: bytes, arm9_load: int) -> tuple[int, int, int]:
    """Find the single insertion/expansion in ARM9 and verify +0 below / +delta above.

    Returns (pre_end_off, post_start_off, delta).
    """
    delta = len(eu) - len(usa)
    if delta <= 0:
        raise RuntimeError(f"Expected EU ARM9 to be larger than USA ARM9, got delta={delta:+#x}")

    # Find last 256-byte window matching at shift=0 and first matching at shift=+delta.
    w = 256
    last_0 = None
    first_d = None
    limit = min(len(usa), len(eu) - delta) - w
    for off in range(ARM9_SECURE_END, limit, 0x100):
        m0 = sum(1 for k in range(0, w, 4) if usa[off + k : off + k + 4] == eu[off + k : off + k + 4])
        md = sum(1 for k in range(0, w, 4) if usa[off + k : off + k + 4] == eu[off + delta + k : off + delta + k + 4])
        if m0 > 40 and md < 20:
            last_0 = off
        if md > 40 and m0 < 20 and first_d is None:
            first_d = off

    if last_0 is None or first_d is None or last_0 >= first_d:
        raise RuntimeError(
            f"Could not find unique shift transition: last_0={last_0}, first_d={first_d}, delta={delta:+#x}"
        )

    # Tighten exact transition boundaries by scanning byte-by-byte with 8-byte anchors.
    lo = max(ARM9_SECURE_END, last_0 - 0x400)
    hi = min(len(usa), first_d + 0x400)
    # Find last offset inside [lo, hi) where a 16-byte chunk matches at shift 0.
    pre_end = last_0
    for off in range(lo, hi):
        if usa[off : off + 16] == eu[off : off + 16]:
            pre_end = off + 16
    # Find first offset inside [lo, hi) where a 16-byte chunk matches at shift +delta.
    post_start = first_d
    for off in range(pre_end, hi):
        if usa[off : off + 16] == eu[off + delta : off + delta + 16]:
            post_start = off
            break

    # Verify global alignment holds across all 4 KB blocks outside transition.
    for off in range(ARM9_SECURE_END, pre_end - 0x1000, 0x1000):
        matches = sum(1 for k in range(0x1000) if usa[off + k] == eu[off + k])
        if matches / 0x1000 < 0.80:
            raise RuntimeError(f"Pre-shift check failed at 0x{arm9_load + off:08x}: {matches}/4096")
    for off in range(post_start, len(usa) - 0x1000, 0x1000):
        matches = sum(1 for k in range(0x1000) if usa[off + k] == eu[off + delta + k])
        if matches / 0x1000 < 0.80:
            raise RuntimeError(f"Post-shift check failed at 0x{arm9_load + off:08x}: {matches}/4096")

    return pre_end, post_start, delta


def arm_branch_target(va: int, w: int) -> tuple[int | None, str | None]:
    if (w & 0x0E000000) == 0x0A000000 and (w >> 28) != 0xF:
        imm = w & 0x00FFFFFF
        if imm & 0x00800000:
            imm -= 0x01000000
        return va + 8 + (imm << 2), "arm"
    if (w & 0xFE000000) == 0xFA000000:
        imm = w & 0x00FFFFFF
        if imm & 0x00800000:
            imm -= 0x01000000
        h = (w >> 24) & 1
        return va + 8 + (imm << 2) + (h << 1), "thumb"
    return None, None


def is_thumb_bl_pair(h1: int, h2: int) -> bool:
    return (h1 & 0xF800) == 0xF000 and (h2 & 0xE800) == 0xE800


def thumb_bl_target(va: int, h1: int, h2: int) -> tuple[int, str]:
    off = ((h1 & 0x7FF) << 12) | ((h2 & 0x7FF) << 1)
    if off & 0x00400000:
        off -= 0x00800000
    is_blx = (h2 & 0x1000) == 0
    tgt = va + 4 + off
    if is_blx:
        tgt &= ~3
    return tgt, ("arm" if is_blx else "thumb")


def derive_secure_svc_map(
    usa: bytes, eu: bytes, arm9_load: int, pre_end: int, post_start: int, delta: int
) -> dict[int, int]:
    """Derive USA->EU secure-area SVC wrapper addresses from direct callers outside [0, 0x800)."""
    sec_end = arm9_load + ARM9_SECURE_END

    def scan_callers(blob: bytes) -> dict[int, int]:
        out: dict[int, int] = {}
        n = len(blob)
        for off in range(ARM9_SECURE_END, n - 4, 4):
            va = arm9_load + off
            w, = struct.unpack_from("<I", blob, off)
            tgt, _ = arm_branch_target(va, w)
            if tgt is not None and arm9_load <= tgt < sec_end:
                out[va] = tgt
        for off in range(ARM9_SECURE_END, n - 4, 2):
            h1, h2 = struct.unpack_from("<HH", blob, off)
            if is_thumb_bl_pair(h1, h2):
                tgt, _ = thumb_bl_target(arm9_load + off, h1, h2)
                if arm9_load <= tgt < sec_end:
                    out[arm9_load + off] = tgt
        return out

    u_callers = scan_callers(usa)
    e_callers = scan_callers(eu)

    votes: dict[int, set[int]] = defaultdict(set)
    for uva, utgt in u_callers.items():
        uoff = uva - arm9_load
        if uoff < pre_end:
            eva = uva
        elif uoff >= post_start:
            eva = uva + delta
        else:
            continue
        if eva in e_callers:
            votes[utgt].add(e_callers[eva])

    svc_map: dict[int, int] = {}
    for utgt, targets in votes.items():
        if len(targets) != 1:
            raise RuntimeError(f"Ambiguous secure-area target for 0x{utgt:08x}: {[hex(t) for t in targets]}")
        svc_map[utgt] = next(iter(targets))
    return svc_map


def verify_prologue(
    usa: bytes,
    eu: bytes,
    u_va: int,
    e_va: int,
    size: int,
    isa: str,
    arm9_load: int,
    delta: int,
    svc_map: dict[int, int],
) -> tuple[bool, str]:
    """Verify first min(64, size) bytes match modulo relocated pointers, branches, and known SVC remaps."""
    u_off = u_va - arm9_load
    e_off = e_va - arm9_load
    cmp_len = min(64, max(2, size))
    if u_off + cmp_len > len(usa) or e_off + cmp_len > len(eu):
        return False, "out_of_bounds"

    bu = usa[u_off : u_off + cmp_len]
    be = eu[e_off : e_off + cmp_len]
    if bu == be:
        return True, "exact"

    i = 0
    while i < cmp_len:
        if bu[i] == be[i]:
            i += 1
            continue
        # 1. Check 4-byte aligned word (absolute alignment; pointer fixup, ARM branch fixup, or known SVC BLX)
        abs_w_off = (u_off + i) & ~3
        w_off = abs_w_off - u_off
        if 0 <= w_off and w_off + 4 <= len(usa) - u_off and w_off + 4 <= len(eu) - e_off:
            uw, = struct.unpack_from("<I", usa, u_off + w_off)
            ew, = struct.unpack_from("<I", eu, e_off + w_off)
            if 0x02000000 <= uw < 0x02400000 and 0x02000000 <= ew < 0x02400000 and (ew - uw) == delta:
                i = max(i + 1, w_off + 4)
                continue
            ut, um = arm_branch_target(u_va + w_off, uw)
            et, em = arm_branch_target(e_va + w_off, ew)
            if ut is not None and et is not None and um == em:
                if (et - ut) in (0, delta) or svc_map.get(ut) == et:
                    i = max(i + 1, w_off + 4)
                    continue
        # 2. Check Thumb BL/BLX pair (2-byte aligned, may start at i-2..i)
        if isa == "t" or cmp_len >= 4:
            h_off = i & ~1
            matched_tbl = False
            for d in (0, -2):
                po = h_off + d
                if 0 <= po and u_off + po + 4 <= len(usa) and e_off + po + 4 <= len(eu):
                    uh1, uh2 = struct.unpack_from("<HH", usa, u_off + po)
                    eh1, eh2 = struct.unpack_from("<HH", eu, e_off + po)
                    if is_thumb_bl_pair(uh1, uh2) and is_thumb_bl_pair(eh1, eh2):
                        ut, um = thumb_bl_target(u_va + po, uh1, uh2)
                        et, em = thumb_bl_target(e_va + po, eh1, eh2)
                        if um == em and ((et - ut) in (0, delta) or svc_map.get(ut) == et):
                            i = max(i + 1, po + 4)
                            matched_tbl = True
                            break
            if matched_tbl:
                continue
        # 3. Check 32-bit pointer across word boundary inside literal check
        return False, f"diff_at_+0x{i:x}"

    return True, "reloc"


def main() -> int:
    ap = argparse.ArgumentParser(description="Generate KQ9V (EU) config from KQ9E (USA) config.")
    ap.add_argument("--usa-rom", required=True, type=Path)
    ap.add_argument("--eu-rom", required=True, type=Path)
    ap.add_argument("--usa-config", type=Path, default=Path("kq9e/config"))
    ap.add_argument("--out", type=Path, default=Path("kq9e/config/eu"))
    args = ap.parse_args()

    usa = read_rom_sections(args.usa_rom)
    eu = read_rom_sections(args.eu_rom)

    if usa["arm9_load"] != eu["arm9_load"]:
        print(f"ERROR: arm9_load mismatch: {usa['arm9_load']:#x} vs {eu['arm9_load']:#x}", file=sys.stderr)
        return 2

    arm9_load = usa["arm9_load"]
    sec_end = arm9_load + ARM9_SECURE_END

    # Verify ARM7 is byte-identical.
    h7_u = hashlib.sha256(usa["arm7"]).hexdigest()
    h7_e = hashlib.sha256(eu["arm7"]).hexdigest()
    if h7_u != h7_e:
        print(f"ERROR: ARM7 differs! USA sha256={h7_u} EU sha256={h7_e}", file=sys.stderr)
        return 2

    pre_end, post_start, delta = find_shift_bounds(usa["arm9"], eu["arm9"], arm9_load)
    # Find the exact transition function start (GetLanguage = 0x02082838)
    trans_start_va = arm9_load + pre_end
    trans_end_va = arm9_load + post_start
    svc_map = derive_secure_svc_map(usa["arm9"], eu["arm9"], arm9_load, pre_end, post_start, delta)

    # Known behavioral changes that do not alter function entry/size
    known_body_diff_vas = {
        0x020A73F0,  # 1-byte immediate 0x11->0x21 (and 0x91->0xa1) -> EU 0x020A7410
    }

    print(
        f"Alignment: ARM9 load=0x{arm9_load:08x}, delta={delta:+#x}, "
        f"pre_shift_end=0x{trans_start_va:08x}, post_shift_start=0x{trans_end_va:08x}"
    )
    print(f"ARM7 SHA-256 verified identical: {h7_u}")
    print(f"Proven secure-area SVC remaps ({len(svc_map)}):")
    for u_s, e_s in sorted(svc_map.items()):
        print(f"  0x{u_s:08x} -> 0x{e_s:08x} ({e_s - u_s:+#x})")

    args.out.mkdir(parents=True, exist_ok=True)

    def map_va(u_va: int) -> tuple[int | None, str]:
        if arm9_load <= u_va < sec_end:
            if u_va in svc_map:
                return svc_map[u_va], "secure_mapped"
            return None, "secure_unmapped"
        if arm9_load + ARM9_SECURE_END <= u_va < arm9_load + len(usa["arm9"]):
            u_off = u_va - arm9_load
            if u_off < pre_end:
                return u_va, "pre"
            if u_off >= post_start:
                return u_va + delta, "post"
            return u_va, "transition"
        # Outside ARM9 (ITCM, ARM7, ARM9i)
        return u_va, "outside"

    stats: dict[str, dict[str, int]] = {}
    unmapped_report: list[str] = []

    # 1. arm7.txt — copy unchanged (verified identical by SHA-256 above)
    arm7_src = args.usa_config / "arm7.txt"
    (args.out / "arm7.txt").write_text(arm7_src.read_text(encoding="utf-8"), encoding="utf-8")
    arm7_lines = sum(
        1 for ln in arm7_src.read_text(encoding="utf-8").splitlines()
        if ln.strip() and not ln.strip().startswith("#") and not ln.strip().startswith("[")
    )
    stats["arm7.txt"] = {"mapped": arm7_lines, "unmapped": 0}

    # 2. regions.txt — copy preserving comments/format (no main-ARM9 entries currently)
    reg_src = args.usa_config / "regions.txt"
    reg_out: list[str] = []
    reg_mapped = reg_unmapped = 0
    for line in reg_src.read_text(encoding="utf-8").splitlines():
        s = line.strip()
        if not s or s.startswith("#"):
            reg_out.append(line)
            continue
        parts = s.split()
        # <name> <carrying module> <source address> <size> <run address> [interpret]
        if len(parts) >= 5 and parts[1] == "main":
            u_va = int(parts[2], 16)
            e_va, kind = map_va(u_va)
            if e_va is None:
                reg_out.append(f"# UNMAPPED: {line}")
                reg_unmapped += 1
                unmapped_report.append(f"regions.txt: {line}")
                continue
            parts[2] = f"{e_va:08x}"
            reg_out.append(" ".join(parts))
            reg_mapped += 1
        else:
            reg_out.append(line)
            reg_mapped += 1
    (args.out / "regions.txt").write_text("\n".join(reg_out) + "\n", encoding="utf-8")
    stats["regions.txt"] = {"mapped": reg_mapped, "unmapped": reg_unmapped}

    # 3. functions.txt
    fn_src = args.usa_config / "functions.txt"
    fn_out: list[str] = []
    fn_mapped = fn_unmapped = 0
    section = ""
    for line in fn_src.read_text(encoding="utf-8").splitlines():
        s = line.strip()
        if not s or s.startswith("#"):
            if s.startswith("# Function list for Four Swords"):
                fn_out.append("# Function list for Four Swords Anniversary Edition (KQ9V, EU, DSiWare).")
                fn_out.append("# Generated mechanically from kq9e/config/functions.txt by tools/make_eu_config.py.")
            else:
                fn_out.append(line)
            continue
        if s.startswith("[") and s.endswith("]"):
            section = s[1:-1]
            fn_out.append(line)
            continue

        parts = s.split()
        u_va = int(parts[0], 16)
        u_size = int(parts[1], 16)
        isa = parts[2]
        rest = parts[3:]

        if section == "arm9i":
            parts[0] = f"{u_va + delta:08x}"
            fn_out.append(" ".join(parts) + f"  # EU ARM9i address +{delta:#x}")
            fn_mapped += 1
            continue
        if section != "main":
            fn_out.append(line)
            fn_mapped += 1
            continue

        e_va, kind = map_va(u_va)
        if kind == "secure_unmapped":
            fn_out.append(f"# UNMAPPED (encrypted secure area): {line}")
            fn_unmapped += 1
            unmapped_report.append(f"functions.txt: 0x{u_va:08x} {' '.join(rest)} (secure area, no direct caller)")
            continue
        if kind == "secure_mapped":
            assert e_va is not None
            parts[0] = f"{e_va:08x}"
            fn_out.append(" ".join(parts) + f"  # remapped from USA 0x{u_va:08x}")
            fn_mapped += 1
            continue
        if kind == "transition" or (kind == "pre" and u_va <= trans_start_va < u_va + u_size):
            assert e_va is not None
            # Handle the GetLanguage expansion (starts at trans_start_va, ends before trans_end_va + delta)
            if u_va <= trans_start_va < u_va + u_size:
                e_size = u_size + delta
                parts[0] = f"{u_va:08x}"
                parts[1] = f"{e_size:x}"
                fn_out.append(" ".join(parts) + f"  # EU body differs (GetLanguage, size +{delta:#x})")
                fn_mapped += 1
                continue
            # Functions strictly after trans_start_va inside the transition band shift by +delta
            e_va = u_va + delta
            ok, reason = verify_prologue(usa["arm9"], eu["arm9"], u_va, e_va, u_size, isa, arm9_load, delta, svc_map)
            if ok:
                parts[0] = f"{e_va:08x}"
                fn_out.append(" ".join(parts))
                fn_mapped += 1
            else:
                fn_out.append(f"# UNMAPPED ({reason}): {line}")
                fn_unmapped += 1
                unmapped_report.append(f"functions.txt: 0x{u_va:08x} -> 0x{e_va:08x} ({reason})")
            continue

        assert e_va is not None
        ok, reason = verify_prologue(usa["arm9"], eu["arm9"], u_va, e_va, u_size, isa, arm9_load, delta, svc_map)
        if not ok and u_va in known_body_diff_vas:
            parts[0] = f"{e_va:08x}"
            fn_out.append(" ".join(parts) + f"  # EU body differs ({reason}; USA 0x{u_va:08x})")
            fn_mapped += 1
            continue
        if not ok:
            fn_out.append(f"# UNMAPPED ({reason}): {line}")
            fn_unmapped += 1
            unmapped_report.append(f"functions.txt: 0x{u_va:08x} -> 0x{e_va:08x} ({reason})")
            continue
        parts[0] = f"{e_va:08x}"
        fn_out.append(" ".join(parts))
        fn_mapped += 1

    (args.out / "functions.txt").write_text("\n".join(fn_out) + "\n", encoding="utf-8")
    stats["functions.txt"] = {"mapped": fn_mapped, "unmapped": fn_unmapped}

    # 4. labels.txt
    lb_src = args.usa_config / "labels.txt"
    lb_out: list[str] = []
    lb_mapped = lb_unmapped = 0
    for line in lb_src.read_text(encoding="utf-8").splitlines():
        s = line.strip()
        if not s or s.startswith("#"):
            lb_out.append(line)
            continue
        parts = s.split()
        mod, u_va = parts[0], int(parts[1], 16)
        if mod == "arm9i":
            lb_out.append(f"{mod} {u_va + delta:08x}")
            lb_mapped += 1
            continue
        if mod != "main":
            lb_out.append(line)
            lb_mapped += 1
            continue
        e_va, kind = map_va(u_va)
        if e_va is None:
            lb_out.append(f"# UNMAPPED: {line}")
            lb_unmapped += 1
            unmapped_report.append(f"labels.txt: {line}")
            continue
        if kind == "transition":
            e_va = u_va + delta
        lb_out.append(f"{mod} {e_va:08x}")
        lb_mapped += 1
    (args.out / "labels.txt").write_text("\n".join(lb_out) + "\n", encoding="utf-8")
    stats["labels.txt"] = {"mapped": lb_mapped, "unmapped": lb_unmapped}

    # 5. hooks.txt
    hk_src = args.usa_config / "hooks.txt"
    hk_out: list[str] = []
    hk_mapped = hk_unmapped = 0
    for line in hk_src.read_text(encoding="utf-8").splitlines():
        s = line.strip()
        if not s or s.startswith("#"):
            if s.startswith("# Recompiler hooks for KQ9E"):
                hk_out.append("# Recompiler hooks for KQ9V (Four Swords Anniversary Edition, EU).")
                hk_out.append("# Generated mechanically from kq9e/config/hooks.txt by tools/make_eu_config.py.")
            else:
                hk_out.append(line)
            continue
        code_part, *comment_parts = line.split("#", 1)
        comment = ("#" + comment_parts[0]) if comment_parts else ""
        parts = code_part.split()
        mod, u_va, kind_op, cfn = parts[0], int(parts[1], 16), parts[2], parts[3]
        if mod != "main":
            hk_out.append(line)
            hk_mapped += 1
            continue
        e_va, kind = map_va(u_va)
        if kind == "secure_unmapped":
            hk_out.append(f"# UNMAPPED (encrypted secure area): {line}")
            hk_unmapped += 1
            unmapped_report.append(f"hooks.txt: 0x{u_va:08x} {cfn} (secure area, no direct caller)")
            continue
        if kind == "secure_mapped":
            assert e_va is not None
            suffix = f"  {comment} [remapped from USA 0x{u_va:08x}]" if comment else f"  # remapped from USA 0x{u_va:08x}"
            hk_out.append(f"{mod} {e_va:08x} {kind_op} {cfn}{suffix}")
            hk_mapped += 1
            continue
        assert e_va is not None
        ok, reason = verify_prologue(usa["arm9"], eu["arm9"], u_va, e_va, 64, "a", arm9_load, delta, svc_map)
        if not ok:
            hk_out.append(f"# UNMAPPED ({reason}): {line}")
            hk_unmapped += 1
            unmapped_report.append(f"hooks.txt: 0x{u_va:08x} {cfn} ({reason})")
            continue
        pad = "  " + comment if comment else ""
        hk_out.append(f"{mod} {e_va:08x} {kind_op} {cfn}{pad}")
        hk_mapped += 1
    (args.out / "hooks.txt").write_text("\n".join(hk_out) + "\n", encoding="utf-8")
    stats["hooks.txt"] = {"mapped": hk_mapped, "unmapped": hk_unmapped}

    print("\n=== SUMMARY ===")
    for name, st in stats.items():
        print(f"  {name:<15} mapped={st['mapped']:5d}  unmapped={st['unmapped']:3d}")

    if unmapped_report:
        print(f"\nUNMAPPED ENTRIES ({len(unmapped_report)}):", file=sys.stderr)
        for item in unmapped_report:
            print(f"  {item}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
