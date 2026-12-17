# Mods and Asset Tools (`[MODS]`)

All modding, archive-tooling, and netplay compatibility changes are tagged with `[MODS]` comments so they are easy to review alongside `[ARM7-WIN]`.

## Stage A: `mods/` Folder & Runtime NitroFS Overrides

Place mod folders under `mods/` next to `FourSwordsRecomp.exe` (or override the path via `--mods-dir <path>` or `KQ9E_MODS_DIR=<path>`):

```
mods/
  01_my_mod/
    mod.ini              # optional: name=..., version=..., author=..., priority=0, enabled=true
    rom/
      us.kmsg            # whole-file NitroFS replacement
      m2dres_narc.blz
    entries/             # Stage C per-entry patches (merged across mods in priority order)
      us.kmsg/
        patch.json
      m2dres_narc.blz/
        data/obj/change_color_00.NCLR
      subtask_us_en.cmp/
        0000.ncgr
      zeldat_us_en.bin/
        0001.bin
```

- Folders starting with `.` or `_`, or ending with `.disabled`, or with `enabled=false` in `mod.ini`, are skipped.
- Enabled mods load in ascending `(priority, folder_name)` order; later mods win on conflicts.
- Use the in-app **Mods** menu (`Manage mods...` / `Open mods folder`) in `FourSwordsRecomp.exe` to view active hashes, toggle `enabled` in `mod.ini`, or open the `mods/` directory.
- `ntr::patch_nitrofs()` (`common/src/rom_patch.cpp`) patches the in-memory DSiWare ROM copy before virtual NAND startup (never altering `game/rom.nds` on disk). Files larger than their original FAT slots are relocated below the NTR area, TWL digest tables (`sec_table`, `blk_table`, header `0x328` master HMAC) and `arm9i`/`arm7i`/modcrypt offsets are updated, using the 64-byte TWL HMAC key derived from the player's own ROM at runtime (no key bytes embedded in code).

## Multiplayer Mod-Hash Verification

- After applying active mods, `kq9e::mods::apply_mods()` hashes the effective sorted NitroFS overrides (`hash = 0` when vanilla).
- `kq9e_netplay` (`protocol.hpp`, `wm_net.cpp`, `online_ui.cpp`) broadcasts this 64-bit hash in `kPaths`, `kParentState`, and `kChildState` (as a backward-compatible trailing field: a reader that does not know it ignores the extra bytes; the current protocol is 5).
- Mismatched players can still chat in the relay room (flagged `[mod mismatch]` in the Online panel with a warning banner), while `scan_tick()` and `on_child_state()` prevent mismatched players from joining the same in-game wireless group and silently desyncing.

## Stage B: Asset Unpack/Repack Tools (`tools/`)

- `tools/modkit.py`: One-stop CLI (`extract-rom <rom.nds> <out_dir> [--unpack-all]` extracts all 25 NitroFS files and optionally unpacks every supported archive into JSON/PNG/WAV; `new-mod <mod_dir>` scaffolds a mod template). Native `rominfo.exe <rom.nds> --extract <dir>` also extracts NitroFS directly.
- `tools/kmsg_tool.py`: `all.kmsg` / `us.kmsg` <-> UTF-8 JSON (`unpack`, `repack`, `verify`). Handles UTF-16LE slot 0 (with `{ruby:...}`/`{/ruby}`) and UTF-8 slots 1..8 (including `0x7F` even/odd alignment).
- `tools/archive_tool.py`: `m2dres_narc.blz`, `manpages_narc_us.blz`, `subtask*.cmp` (`unpack`, `repack`, `verify`, `blz-compress/decompress`, `lz11-compress/decompress`). Preserves NARC `BTNF` paths and alignment automatically via `_manifest.json`.
- `tools/zeldat_tool.py`: `zeldat.bin`, `zeldat_us_*.bin`, `zelmap.bin` (`unpack`, `repack`, `verify`). Decompresses `0x80000000`-flagged LZ11 entries on unpack and recompresses on repack.
- `tools/ntr_gfx_tool.py`: Zero-dependency Nintendo DS `NCGR`/`RGCN` + `NCLR`/`RLCN` (or raw 4bpp/8bpp tiles/palettes) <-> PNG (`to-png`, `from-png`, plus `batch-export` / `batch-import` for unpacked NARC/subtask directories).
- `tools/nftr_tool.py`: `font_ltn.nftr` <-> editable PNG glyph sheet + `_metrics.json` (`unpack`, `repack`, `verify`).
- `tools/wave_tool.py`: Streaming BGM `*.wave` (`zelda_*.wave` / `yum_*.wave` 16384 Hz PCM8 and `tri_*.wave` 23802 Hz DS 4-bit IMA-ADPCM) <-> `.wav` (`to-wav`, `from-wav` with stereo mix + resampling).

## Stage C: Per-Entry Archive Merging (`kq9e/archive_patch.cpp`)

Instead of replacing whole archives, place per-entry files under `mods/<mod>/entries/<archive_name>/`:
- `.kmsg`: `*.json` patches matching `{ "entries": [ { "id": N, "strings": { "en_us": "..." } } ] }` or `{ "<id>": { "en_us": "..." } }`.
- `.blz` / `.narc`: files matched by `BTNF` path (e.g. `data/obj/change_color_00.NCLR`) or leading numeric index (`0000.bin`).
- `.cmp` (LZ11 offset-table) & `zeldat*.bin` / `zelmap.bin`: entries matched by leading numeric index (`0003.ncgr`, `0001.bin`). Untouched slots keep their original compressed bytes intact.

## Stage E: Custom campaigns (research finding)

The roadmap's open question — whether levels and events live in `zelmap.bin` or in code — was
answered by unpacking the archives of a USA dump with `zelmap.bin` / `zeldat_tool.py`:

- `zelmap.bin` unpacks to 779 chunks: 434 grids of 28×28 and 281 grids of 63×63 16-bit
  **metatile IDs** (the room and area tile maps), plus per-theme tileset/attribute grids
  (27×16 KiB, 9×32 KiB, 18×4 KiB, 6×2 KiB) and a few sorted lookup tables. There are no strings,
  no script or bytecode blobs and no per-actor record tables in it — every chunk is a uniform
  grid or a lookup table.
- The companion `zeldat.bin` (659 graphics-sized chunks) holds the tileset/meta graphics the maps
  reference; dialogue and story text live in the `.kmsg` files and `subtask*.cmp` holds UI
  graphics.
- **Conclusion:** level layout and terrain are data-driven and editable today with
  `zeldat_tool.py` and Stage C per-entry patches. Events (triggers, object/NPC placement, story
  progression, transitions) are not in `zelmap.bin` and are defined in the ARM9 game code, so a
  custom campaign needs code-level hooks for its events; an art/geometry-only custom level does
  not.
