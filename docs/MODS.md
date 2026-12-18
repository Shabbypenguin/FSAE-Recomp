# Mods and Asset Tools (`[MODS]`)

Mods change the game's NitroFS files — whole files, or individual entries inside the large
archives — while the game itself is unchanged. A mod is just a folder of replacement files; the
recompilation applies it in memory at startup. No game data ships with this project: you supply
your own dump, extract its files with the tools below, edit copies of them, and the game loads
your copies instead of the originals.

All modding, archive-tooling, and netplay compatibility changes are tagged with `[MODS]`
comments so they are easy to review alongside `[ARM7-WIN]`.

## Mod folder layout

Place mod folders under `mods/` next to `FourSwordsRecomp.exe` (or override the path via
`--mods-dir <path>` or `KQ9E_MODS_DIR=<path>` — see Stage A below):

```
mods/
  01_my_mod/
    mod.ini              # optional: name=..., version=..., author=..., priority=0, enabled=true
    README.txt           # written by modkit.py new-mod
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

- `mod.ini` fields: `name=` (display name), `version=`, `author=`, `priority=0` (load
  order) and `enabled=true`. Scaffold a folder with `modkit.py new-mod` instead of writing
  this by hand (see below).
- `rom/` holds whole-file replacements: a file here replaces the NitroFS file of the same
  name (e.g. `rom/m2dres_narc.blz` replaces the game's `m2dres_narc.blz`).
- `entries/<archive file name>/` holds per-entry patches inside an archive (Stage C below):
  only the changed entries live there, and the rest of the archive keeps its original bytes.
  Several mods can edit the same archive this way.

## Quick path: the modkit workspace (extract, edit, build)

The fastest way to make a mod is to let `modkit` unpack your own dump into an editable
workspace, edit only the files you want, and build a per-entry mod folder from the diff.

**GUI (start here).** Double-click `FourSwordsModkit.exe` in the Windows release package
(next to `FourSwordsRecomp.exe`; PyInstaller build, pinned version in `tools/package.py`, no
Python needed) — or, from a source tree, run `python tools/modkit.py gui`. The window
("Four Swords Recomp – Modkit") calls the same `dump`/`build` pipeline as the CLI:

1. **Step 1 – Extract your ROM into an editable workspace:** choose "ROM file (.nds)" and a
   "Workspace folder" (defaults to `<rom folder>/<rom stem>_modkit`), then **Extract ROM to
   workspace** ("This takes about 3 minutes"; "Your own legal dump is required. The ROM file
   is never modified."). A missing/invalid ROM or empty workspace gets an error dialog, and
   an existing `manifest.json` prompts "Re-extract?" before overwriting.
2. **Step 2 – Edit your files:** **Open edit folder** / **Open workspace folder** open the
   folders in Explorer (both disabled until they exist). Edit under `<workspace>/edit/`.
3. **Step 3 – Build a mod from your edits:** set "Mod name:" (default `My Mod`) and
   "Author:" (default `Modder`); "Mod folder:" defaults to `<workspace parent>/mods/<name>`
   (sanitised) and follows the name/workspace until you edit or browse to your own. **Build
   mod** validates the workspace, its `manifest.json`, the name and the mod folder first.
   Copy the resulting folder into the game's `mods/` folder (or use the in-game Mods menu →
   Open mods folder).

While a step runs, the status bar reads "Working...", the buttons are disabled, and output
streams into the **Log** panel at the bottom. Success shows "Finished successfully." and
"Done"; a failed step shows "Error", puts its message in the Log, and pops an error dialog.

**Command line (same steps).** The CLI form is unchanged and stays available for scripting.
From a source tree, use `python tools/modkit.py` (or build the exe with
`tools/build_modkit_exe.ps1`).

```
FourSwordsModkit.exe dump <rom.nds> <workspace>
# edit files under <workspace>/edit/
FourSwordsModkit.exe build <workspace> mods/<name> [--name N] [--author A]
```

"Extract" (also called "dump") only copies and converts your ROM's files into the
workspace; it never modifies the ROM file on disk. Keep your original dump untouched.

Workspace tree:

```
<workspace>/
  rom/        # the 25 raw NitroFS files (baseline; do not edit)
  baseline/   # native unpacked templates (NARC/BLZ/CMP, zeldat, zelmap, NFTR, ...)
  edit/       # the only place you edit
  manifest.json
```

What gets converted for editing:

| Source | Editable file(s) |
|---|---|
| `.kmsg` | `edit/text/<file>.json` |
| NCGR/RGCN entries in unpacked archives (`m2dres_narc.blz`, `subtask*.cmp`, `manpages_narc_us.blz`, and anything else that unpacks to NCGRs) | `edit/gfx/<archive>/<entry>.png` (indexed PNG; original palette paired or a synthetic ramp) |
| `font_ltn.nftr` | `edit/fonts/font_ltn.nftr/` (glyph sheet PNG + `_metrics.json`) |
| `*.wave` | `edit/audio/<file>.wav` |
| `knife_sound.sdat` | `edit/sfx/knife_sound.sdat/*.wav` (IMA-ADPCM samples; repacked to `rom/knife_sound.sdat`, whole-file override) |
| `zelmap.bin` room-map uint16 grids (715: 434 x 28x28 + 281 x 63x63) | `edit/terrain/<entry>.json` plus a read-only `edit/terrain/<entry>.png` preview |
| `zeldat.bin` palette chunks (entries `0000..0145`, BGR555) | `edit/palettes/zeldat.bin/<entry>.json` (`#rrggbb` colour lists) |
| `zeldat.bin` tile chunks (entries `0146..0658` except `0638`/`0639`) and `zeldat_us_*.bin` (all entries) | `edit/tilesheets/<file>/<entry>.png` (4bpp, 16 tiles/row, indexed PNG whose palette index == colour index) |
| Top-level NitroFS files with no converter (`knife_sound.bin`, `pat.bin`, ...) | `edit/raw/<file>` |

### Editing dialogue and text

Each `.kmsg` file becomes `edit/text/<file>.json`: a `format`/`version`/`unk`
header plus `entries`, one per message slot. Each entry is
`{"id": <slot>, "strings": {...}}`, where `strings` maps a language slot to
that message's text. Slot keys are `jp` (slot 0, UTF-16LE), `en_us`, `en_eu`,
`de`, `fr_eu`, `fr_us`, `es_eu`, `es_us`, `it` and `unused9`; only slots
present in your dump appear. Edit the string values, keep every `id` and the
header fields as they are — adding, removing or duplicating an `id` aborts
the build — and save as UTF-8.

Strings carry inline tags the game understands; keep them where they are:

- `{nl}` line break, `{page}` page break, `{end}` end marker
- `{wait:N}` pause, `{pause:N}` delay/speed, `{color:N}` text colour
- `{choice}` … `{/choice}` choice block
- `{ruby:...}` … `{/ruby}` ruby text (slot 0 `jp` only)
- `{cmd:N[:a,b,...]}` any other raw command, passed through verbatim

A literal brace is written doubled: `{{` or `}}`.

`build` diffs the JSON against the original and writes only the changed
strings to `entries/<kmsg>/patch.json`, one `{"id": ..., "strings": {...}}`
per changed message. At startup the runtime re-encodes those strings and
rebuilds the whole `.kmsg` table with fresh offsets, so a string may be
longer or shorter than the original — the patcher has no length cap (whether
the text box fits it is a rendering question, not a file-format one), and
clearing a string to empty drops that language's text. GUI and CLI builds
produce the same `patch.json`.

The terrain preview PNG is now the composed room art: a 16 px/metatile render built
from the ARM9-derived map metadata (cfg -> tileset group + 2x2 metatile tables +
`zeldat.bin` palette bank). 711 of the 715 room grids bind directly to an ARM9 config;
the remaining 4 (`0307`, `0308`, `0759`, `0760`) use a documented nearest/area fallback
and are marked `"source": "fallback"` in `edit/terrain/maps.json`. Per-room metadata
(cfg, group, palette entry, source, m_idx, area) lives in `edit/terrain/maps.json`
(sorted by entry) and is also carried compactly on each `terrain_grid_json` manifest
item (`room`). Previews are static: they are rendered once at dump time and do **not**
auto-update when you edit grids, tilesheets or palettes. `zeldat` palette chunks and 4bpp
tile chunks are editable (see table above); `zelmap` terrain tile chunks are not
converted yet (tilesheets cover `zeldat` for now) and stay in `baseline/` as untouched
native templates. Tilesheets use a fixed 16-colour index ramp where the palette index
equals the 4bpp colour index - the ramp is a display aid, not the game's palette, so edit
in indexed mode to preserve indices. The ARM9 metadata is derived from your ROM at dump
time; nothing game-specific beyond the table structure/addresses is hard-coded in the
repo.

`manifest.json` maps every editable file to its exact game slot (`slot.file`, plus
`slot.entry` for archive-contained slots), records format/template metadata (palette,
dimensions, bpp, WAV format/rate), and stores a baseline hash. Preview PNGs are listed
separately in `previews[]` and are never imported. `build` hashes `edit/`, converts
only changed files, and writes `mod.ini` plus:
- `entries/<archive>/<entry>` for NCGR and terrain-grid overrides,
- `entries/<kmsg>/patch.json` for changed KMSG strings (per-entry, per-string),
- `rom/<file>` for WAV, NFTR and raw whole-file overrides.

If nothing changed, `build` prints `no changes` and writes nothing. A bad edit (for
example a PNG with the wrong dimensions) aborts before any file is written.

Why it composes: every mod ships only the slots it changed. Two mods that edit different
entries of the same archive merge automatically (a sprite pack and a UI pack, for
example); only the same slot conflicts, with the later `(priority, folder name)` winning.
Never ship a whole repacked archive for an entry-level edit.

## Stage A: `mods/` Folder & Runtime NitroFS Overrides

- Scaffold a mod folder with:

  ```
  python tools/modkit.py new-mod mods/01_my_mod --name "My Mod" --author "Me"
  ```

  Without `--name`/`--author` the folder name and `Modder` are used. This writes `mod.ini`
  (`name=`, `version=`, `author=`, `priority=0`, `enabled=true`), a `README.txt`, and empty
  `rom/` / `entries/` starter folders.
- Folders starting with `.` or `_`, or ending with `.disabled`, or with `enabled=false` in
  `mod.ini`, are skipped.
- Enabled mods load in ascending `(priority, folder_name)` order; later mods win on
  conflicts.
- Use the in-app **Mods** menu (`Manage mods...` / `Open mods folder`) in
  `FourSwordsRecomp.exe` to view active hashes, toggle `enabled` in `mod.ini`, or open the
  `mods/` directory. The mods folder itself can be moved with `--mods-dir <path>` or
  `KQ9E_MODS_DIR=<path>`.
- `ntr::patch_nitrofs()` (`common/src/rom_patch.cpp`) patches the in-memory DSiWare ROM copy
  before virtual NAND startup (never altering `game/rom.nds` on disk). Files larger than
  their original FAT slots are relocated below the NTR area, TWL digest tables (`sec_table`,
  `blk_table`, header `0x328` master HMAC) and `arm9i`/`arm7i`/modcrypt offsets are updated,
  using the 64-byte TWL HMAC key derived from the player's own ROM at runtime (no key bytes
  embedded in code).

## Editing images and getting them to load (manual single-asset route)

The workspace quick path above is the easier route for most changes. This section keeps the
manual single-file workflow as a reference for one-off edits. Most images live inside a
handful of NitroFS archives. Start by extracting your own dump and unpacking everything:

```
python tools/modkit.py extract-rom path\to\rom.nds work --unpack-all
```

This extracts the 25 NitroFS files and, with `--unpack-all`, also unpacks the supported
archives under `work/unpacked/`. Create the mod folder you will fill:

```
python tools/modkit.py new-mod mods/01_my_mod --name "My Mod" --author "Me"
```

### Which files hold images

| File | What it holds |
|---|---|
| `m2dres_narc.blz` | BLZ-compressed NARC with the game's 2D graphics; entries are NCGR tile data, NCLR palettes and NSCR screens named by their BTNF path (e.g. `data/obj/change_color_00.NCLR`). |
| `subtask*.cmp` | UI tilesets and screens (NCGR/NCLR/NSCR entries). |
| `manpages_narc_us.blz` | Manual-page graphics. |
| `zeldat.bin` / `zeldat_us_<lang>.bin` | Tileset/sprite graphics chunks (LZ11-compressed, numeric entry names). |
| `font_ltn.nftr` | The font atlas — use `tools/nftr_tool.py`, not the PNG tool. |

(`zelmap.bin` is level tile-map/metatile data, not images — see the Stage E section below.)

### Export, edit, re-import (batch)

`batch-export` turns every NCGR/RGCN under an unpacked archive directory into a PNG that
mirrors the relative path, pairing a same-stem NCLR/RLCN palette (else a sibling/first
palette). Edit the PNGs, then `batch-import` writes the modified NCGR files back out under a
new directory with the same relative paths (PNGs with no matching RGCN are skipped):

```
python tools/ntr_gfx_tool.py batch-export work/unpacked/m2dres_narc.blz work/png
:: edit work/png/data/obj/change_color_00.png in your image editor
python tools/ntr_gfx_tool.py batch-import work/png work/unpacked/m2dres_narc.blz work/modified
```

### Export, edit, re-import (single file)

For one image, `to-png` exports a single NCGR (or raw tile chunk) and `from-png` imports it
back using the original NCGR (or raw tile file) for size/format. Without `--pal`, `to-png`
uses a synthetic grayscale ramp palette; pass the matching NCLR for real colours:

```
python tools/ntr_gfx_tool.py to-png work/unpacked/m2dres_narc.blz/data/obj/change_color_00.NCGR work/change_color_00.png --pal work/unpacked/m2dres_narc.blz/data/obj/change_color_00.NCLR
:: edit work/change_color_00.png
python tools/ntr_gfx_tool.py from-png work/change_color_00.png work/unpacked/m2dres_narc.blz/data/obj/change_color_00.NCGR work/change_color_00.NCGR --pal work/unpacked/m2dres_narc.blz/data/obj/change_color_00.NCLR
```

For a raw tile chunk instead of an NCGR, add `--bpp 4|8` and `--width N` (plus `--linear` on
`to-png` for linear instead of 8x8-tiled data):

```
python tools/ntr_gfx_tool.py to-png work/unpacked/zeldat_us_en.bin/0003.ncgr work/0003.png --pal <palette-file> --bpp 8 --width 256
python tools/ntr_gfx_tool.py from-png work/0003.png work/unpacked/zeldat_us_en.bin/0003.ncgr work/0003.ncgr --pal <palette-file> --bpp 8 --width 256
```

### PNG import rules

- The PNG must have **exactly** the original pixel dimensions, or the import errors.
- Indexed-palette PNGs keep their palette indices directly, clamped to the bpp's
  16-colour (4bpp) / 256-colour (8bpp) range.
- RGB/RGBA PNGs have each colour mapped to the nearest colour of the **original** palette;
  RGBA alpha < 128 becomes colour index 0 (transparent).
- The tools rewrite **pixel data only**. Changing actual palette colours means editing the
  NCLR/RLCN palette file too (16-bit BGR555 entries); see "Limitations / tips".

### Get the edit to load

There are two ways, both described in detail under Stage A and Stage C:

**Whole-file override.** Copy the modified entries from `work/modified` back over the
matching files in the unpacked archive directory, repack the archive, and put the result in
the mod's `rom/` folder under the archive's file name:

```
python tools/archive_tool.py repack work/unpacked/m2dres_narc.blz work/m2dres_narc.blz
:: place work/m2dres_narc.blz at mods/01_my_mod/rom/m2dres_narc.blz
```

**Per-entry patch (preferred; several mods can edit one archive).** Place only the changed
entry files under `entries/<archive file name>/`, keeping the entry's path:

- NARC archives: the entry's BTNF relative path —
  `mods/01_my_mod/entries/m2dres_narc.blz/data/obj/change_color_00.NCGR`
- `.cmp`, `zeldat*.bin` and `zelmap.bin`: the numeric entry name — `0003.ncgr`, `0001.bin`

Untouched entries keep the original bytes and compression. Enabled mods apply in ascending
`(priority, folder name)` order and later mods win on conflicts.

Then enable the mod — edit its `mod.ini` (`enabled=true`) or use the desktop app's Mods menu
(**Manage mods...**, toggle, **Open mods folder**) — and run the game. A mod set's 64-bit hash
is announced online, and players with different sets cannot join the same wireless group.

## Other asset types and tools

All tools live in `tools/` and take the subcommands shown. `unpack`/`repack`/`verify` tools
round-trip through a directory containing `_manifest.json` (repack preserves each entry's
compression).

- `tools/modkit.py`: One-stop CLI.
  - `python tools/modkit.py extract-rom <rom.nds> <out_dir> [--unpack-all]` extracts all 25
    NitroFS files and optionally unpacks every supported archive into JSON/PNG/WAV under
    `<out_dir>/unpacked/`.
  - `python tools/modkit.py new-mod <mod_dir> [--name N] [--author A]` scaffolds a mod
    template. Native `rominfo.exe <rom.nds> --extract <dir>` also extracts NitroFS directly.
- `tools/kmsg_tool.py`: `all.kmsg` / `us.kmsg` <-> UTF-8 JSON. Handles UTF-16LE slot 0
  (with `{ruby:...}`/`{/ruby}`) and UTF-8 slots 1..8 (including `0x7F` even/odd alignment).
  - `python tools/kmsg_tool.py unpack <input> <output>`
  - `python tools/kmsg_tool.py repack <input> <output>`
  - `python tools/kmsg_tool.py verify <input>`
- `tools/archive_tool.py`: `m2dres_narc.blz`, `manpages_narc_us.blz`, `subtask*.cmp`.
  Preserves NARC `BTNF` paths and alignment automatically via `_manifest.json`.
  - `python tools/archive_tool.py unpack <input> <output>`
  - `python tools/archive_tool.py repack <input> <output>` (repack takes an unpacked dir
    with its `_manifest.json`; preserves each entry's compression)
  - `python tools/archive_tool.py verify <input>`
  - `python tools/archive_tool.py blz-compress <input> <output>` /
    `blz-decompress <input> <output>`
  - `python tools/archive_tool.py lz11-compress <input> <output>` /
    `lz11-decompress <input> <output>`
- `tools/zeldat_tool.py`: `zeldat.bin`, `zeldat_us_*.bin`, `zelmap.bin`. Decompresses
  `0x80000000`-flagged LZ11 entries on unpack and recompresses on repack.
  - `python tools/zeldat_tool.py unpack <input> <output>`
  - `python tools/zeldat_tool.py repack <input> <output>` (repack takes the unpacked dir
    with `_manifest.json`)
  - `python tools/zeldat_tool.py verify <input>`
- `tools/ntr_gfx_tool.py`: Zero-dependency Nintendo DS `NCGR`/`RGCN` + `NCLR`/`RLCN` (or raw
  4bpp/8bpp tiles/palettes) <-> PNG.
  - `python tools/ntr_gfx_tool.py to-png <gfx> <out.png> [--pal <nclr>] [--bpp 4|8] [--width N] [--linear]`
  - `python tools/ntr_gfx_tool.py from-png <in.png> <template_gfx> <out_gfx> [--pal <nclr>] [--bpp 4|8] [--width N]`
  - `python tools/ntr_gfx_tool.py batch-export <in_dir> <out_png_dir>`
  - `python tools/ntr_gfx_tool.py batch-import <png_dir> <orig_dir> <out_dir>`
- `tools/nftr_tool.py`: `font_ltn.nftr` <-> editable PNG glyph sheet + `_metrics.json`.
  - `python tools/nftr_tool.py unpack <input> <output_dir>`
  - `python tools/nftr_tool.py repack <input_dir> <output>`
  - `python tools/nftr_tool.py verify <input>`
- `tools/wave_tool.py`: Streaming BGM `*.wave` (`zelda_*.wave` / `yum_*.wave` 16384 Hz PCM8
  and `tri_*.wave` 23802 Hz DS 4-bit IMA-ADPCM) <-> `.wav` (stereo mix + resampling).
  - `python tools/wave_tool.py to-wav <input> <output> [--format pcm8|adpcm] [--rate N]`
  - `python tools/wave_tool.py from-wav <input> <output> [--format pcm8|adpcm] [--rate N] [--match-size N]`
- `tools/sdat_tool.py`: `knife_sound.sdat` SDAT sound archives (118 IMA-ADPCM samples) <-> a
  directory of WAVs + `_manifest.json`.
  - `python tools/sdat_tool.py unpack <input.sdat> <out_dir>`
  - `python tools/sdat_tool.py repack <in_dir> <output.sdat>`
  - `python tools/sdat_tool.py verify <input.sdat>`
  - `python tools/sdat_tool.py info <input.sdat>`

## Stage C: Per-Entry Archive Merging (`kq9e/archive_patch.cpp`)

Instead of replacing whole archives, place per-entry files under
`mods/<mod>/entries/<archive_name>/`:

- `.kmsg`: `*.json` patches matching
  `{ "entries": [ { "id": N, "strings": { "en_us": "..." } } ] }` or
  `{ "<id>": { "en_us": "..." } }`.
- `.blz` / `.narc`: files matched by `BTNF` path (e.g. `data/obj/change_color_00.NCLR`) or
  leading numeric index (`0000.bin`).
- `.cmp` (LZ11 offset-table) & `zeldat*.bin` / `zelmap.bin`: entries matched by leading
  numeric index (`0003.ncgr`, `0001.bin`). Untouched slots keep their original compressed
  bytes intact.

Example — an edited NCGR from `m2dres_narc.blz` keeps its BTNF path:

```
mods/01_my_mod/entries/m2dres_narc.blz/data/obj/change_color_00.NCGR
```

Example — an edited subtask screen keeps only its numeric entry name:

```
mods/01_my_mod/entries/subtask_us_en.cmp/0003.ncgr
```

For `.cmp`, `zeldat*.bin` and `zelmap.bin` the name is the numeric entry name
(`0003.ncgr`, `0001.bin`); for NARC archives it is the BTNF relative path. Untouched entries
keep the original bytes and compression, enabled mods apply in ascending
`(priority, folder name)` order, and later mods win on conflicts.

## Multiplayer Mod-Hash Verification

- After applying active mods, `kq9e::mods::apply_mods()` hashes the effective sorted NitroFS
  overrides (`hash = 0` when vanilla).
- `kq9e_netplay` (`protocol.hpp`, `wm_net.cpp`, `online_ui.cpp`) broadcasts this 64-bit hash
  in `kPaths`, `kParentState`, and `kChildState` (as a backward-compatible trailing field: a
  reader that does not know it ignores the extra bytes; the current protocol is 5).
- Mismatched players can still chat in the relay room (flagged `[mod mismatch]` in the
  Online panel with a warning banner), while `scan_tick()` and `on_child_state()` prevent
  mismatched players from joining the same in-game wireless group and silently desyncing.

Netplay requires the same mod set: a mod set's 64-bit hash is announced online and players
with different sets cannot join the same wireless group.

## Stage E: Custom campaigns (research finding)

The roadmap's open question — whether levels and events live in `zelmap.bin` or in code — was
answered by unpacking the archives of a USA dump with `zelmap.bin` / `zeldat_tool.py`:

- `zelmap.bin` unpacks to 779 chunks: 434 grids of 28×28 and 281 grids of 63×63 16-bit
  **metatile IDs** (the room and area tile maps), plus per-theme tileset/attribute grids
  (27×16 KiB, 9×32 KiB, 18×4 KiB, 6×2 KiB) and a few sorted lookup tables. Only the 715
  room-map grids are exported to `edit/terrain/`; the tileset/screen/metatile chunks stay in
  `baseline/` for now. There are no strings,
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

## Limitations / tips

- **Dimensions must match.** The PNG import requires exactly the original pixel dimensions;
  resize the canvas back before importing.
- **Palette limits.** 4bpp images hold 16 colours, 8bpp images 256. Indexed PNGs are clamped
  to that range; RGB/RGBA colours are mapped to the nearest colour of the original palette,
  and RGBA alpha < 128 becomes index 0 (transparent).
- **Palette edits need the palette file.** The PNG tools rewrite pixel data only — to change
  actual colours, edit the NCLR/RLCN palette file (16-bit BGR555 entries) as well, and ship
  it as an entry override alongside the NCGR.
- **Screens reference tiles by index.** NSCR screen maps reference tile indices, so layout
  changes may need matching NSCR edits; repainting existing tiles needs none.
- **zeldat chunk palettes** live in their own chunks — when you edit a `zeldat*.bin` graphics
  chunk, check whether its palette is shared or part of the chunk before recolouring.
- **Never edit `game/rom.nds` in place.** Mods are applied to the in-memory copy only; keep
  your dump untouched and edit extracted copies.
- **Back up saves** before testing a mod set.
- **SDAT SFX is a whole-file override.** `knife_sound.sdat` is repacked in full from its
  118 IMA-ADPCM samples, so two mods that both touch it conflict (last-wins); there is no
  per-sample merge.
- **Netplay requires the same mod set** - different 64-bit mod hashes cannot join the same
  wireless group.
