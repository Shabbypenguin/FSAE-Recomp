# Copyright and content policy

*Four Swords Anniversary Edition* is © Nintendo. This project is not affiliated with or
endorsed by Nintendo. It contains **no** game code, assets or data. To use it you need
your own legally obtained copy of the game.

## What may be committed

- Original source code (recompiler, runtime, the kq9e layer, tools, tests).
- **Facts about the game**: addresses, function boundaries, names we assign, sizes,
  offsets, hashes (such as the SHA-1 of the ROM, for verification), struct layouts and
  protocol descriptions. Recomposition and decompilation projects routinely commit
  symbol and configuration files like these.
- Original art, fonts, sounds and UI made for this project, or third-party assets under
  a compatible free licence (credited in NOTICE.md).

## What must never be committed

- The ROM or any part of it: binaries (`arm9.bin`, overlays, `arm7.bin`), NitroFS files
  (`us.kmsg`, `all.kmsg`, `*.blz`, `zeldat*.bin`, `zelmap.bin`, `font_ltn.nftr`,
  `*.wave`), or anything decompressed or converted from them (models, textures, audio,
  video, text dumps).
- **Generated C code** from the recompiler. It is a translation of the game's code and is
  always produced locally, under `build/`.
- Disassembly listings of game code beyond short, necessary excerpts in issues or
  documentation. Prefer describing behaviour.
- Nintendo artwork, logos, fonts or music, including inside any UI theme. The game's DS
  icon may be read from the player's own ROM on their machine and written only into
  their own files.
- Save files, or screenshots of copyrighted UI used as test fixtures.
- Links to ROM downloads.
- The 64-byte TWL HMAC key, any console key, or any other key material. Keys are derived
  at runtime from the player's own ROM. They must never appear in the source, a release,
  a test fixture or a log.

## How this is enforced

1. `.gitignore` excludes ROMs, extraction folders, build output and game asset types.
2. `tools/check_no_game_data.py` scans for ROM and NDS headers, known game file
   signatures, oversized binaries and generated recompiler output. It works with or
   without a git checkout: when `git ls-files` is unavailable it walks the tree instead.
   It can be installed as a pre-commit hook in a git checkout.
3. `tools/package.py` scans a release package before writing it, and refuses one
   containing a ROM, a save, generated game code or a built game module.
4. Tests must never require a ROM.

### What the guard does not catch

The guard does not detect key strings, and it does not recognise every asset format
(`*.kmsg`, `*.blz`, `*.nftr`, `*.wave`) or extracted JSON, PNG or WAV data. Those need
review by eye. It also skips `build/` and `dist/` by design, so anything generated there
must never be copied into the repository or into a package.

## Distribution

The released program contains only our code and third-party libraries. On first launch
the user selects their ROM; the program verifies it, copies it beside itself, and
recompiles the game on the user's machine. Online play connects only to a relay the user
chooses.

## Licence

GPL-3.0-or-later (see [LICENSE](../LICENSE)). Third-party components keep their own
licences; see [NOTICE.md](../NOTICE.md).
