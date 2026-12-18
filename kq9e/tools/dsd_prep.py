#!/usr/bin/env python3
"""Make a scratch copy of the decrypted KQ9E ROM that ds-decomp (dsd) can read, then fix up the extract.

dsd assumes a retail DS (NitroSDK) layout. Four Swords AE is a TWL SDK DSiWare title, so:
  1. secure area: dsd only accepts the E7FFDEFF filler as "decrypted", not the "encryObj" marker;
  2. ARM9 footer: TWL builds don't append the 12-byte nitrocode footer after ARM9, so we add one
     pointing at the build info (ARM9 + 0xFE4);
  3. autoload table: TWL entries are 16 bytes (addr, size, sinit, bss); dsd wants 12 (addr, size, bss);
  4. after `dsd rom extract`: there is no DTCM autoload, so add an empty one, and renumber the
     0x02FE0000 autoload to index 2.

Usage:
  dsd_prep.py rom DECRYPTED.nds OUT.nds        # steps 1-3, then: dsd rom extract -r OUT.nds -o EXTRACT
  dsd_prep.py extract EXTRACT_DIR              # step 4, then:
  DSD_CTOR_RANGE=0x020df54c,0x020df580 dsd init -r EXTRACT/config.yaml -o CONFIG -b BUILD

The original ROM is never modified. DSD_CTOR_RANGE needs the patched dsd (kq9e/patches/dsd-twl.diff).
"""
from __future__ import annotations

import struct
import sys
from pathlib import Path

ARM9_ROM_OFF = 0x4000
ARM9_BASE = 0x02004000
BUILD_INFO_OFF = 0xFE4            # offset of build info within ARM9
NITROCODE = 0xDEC00621


def prep_rom(src: Path, dst: Path) -> None:
    d = bytearray(src.read_bytes())
    arm9_off, _, arm9_load, arm9_size = struct.unpack_from("<4I", d, 0x20)
    assert arm9_off == ARM9_ROM_OFF and arm9_load == ARM9_BASE, "unexpected ARM9 header"

    # 1. secure area marker
    if d[arm9_off:arm9_off + 8] == b"encryObj":
        d[arm9_off:arm9_off + 8] = bytes.fromhex("ffdeffe7ffdeffe7")
    elif d[arm9_off:arm9_off + 8] != bytes.fromhex("ffdeffe7ffdeffe7"):
        sys.exit("secure area is still encrypted; decrypt it first")

    # 2. ARM9 footer in the padding after ARM9
    foot = arm9_off + arm9_size
    if struct.unpack_from("<I", d, foot)[0] != NITROCODE:
        assert d[foot:foot + 12] == b"\xff" * 12, "no room for ARM9 footer"
        d[foot:foot + 12] = struct.pack("<3I", NITROCODE, BUILD_INFO_OFF, 0)

    # 3. autoload table: 16-byte TWL entries -> 12-byte NitroSDK entries
    bi = arm9_off + BUILD_INFO_OFF
    start, end = struct.unpack_from("<2I", d, bi)
    s, e = start - ARM9_BASE + arm9_off, end - ARM9_BASE + arm9_off
    if (e - s) % 16 == 0 and (e - s) % 12 != 0:
        entries = [struct.unpack_from("<4I", d, s + 16 * i) for i in range((e - s) // 16)]
        packed = b"".join(struct.pack("<3I", a, size, bss) for a, size, _sinit, bss in entries)
        d[s:e] = packed + b"\0" * ((e - s) - len(packed))
        struct.pack_into("<I", d, bi + 4, start + len(packed))

    dst.write_bytes(d)


def prep_extract(ex: Path) -> None:
    arm9 = ex / "arm9"
    if not (arm9 / "dtcm.bin").exists():
        (arm9 / "dtcm.bin").write_bytes(b"")
        (arm9 / "dtcm.yaml").write_text("base_address: 41811968\ncode_size: 0\nbss_size: 0\nkind: Dtcm\n")
    cfg = ex / "config.yaml"
    cfg.write_text(cfg.read_text().replace("  - index: 1\n", "  - index: 2\n"))
    unk = arm9 / "unk_autoload_1.yaml"
    if unk.exists():
        unk.write_text(unk.read_text().replace("Unknown: 1", "Unknown: 2"))


if __name__ == "__main__":
    if len(sys.argv) == 4 and sys.argv[1] == "rom":
        prep_rom(Path(sys.argv[2]), Path(sys.argv[3]))
    elif len(sys.argv) == 3 and sys.argv[1] == "extract":
        prep_extract(Path(sys.argv[2]))
    else:
        sys.exit(__doc__)
