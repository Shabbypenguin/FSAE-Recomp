# Notices

Four Swords Recomp is released under the GNU General Public License, version 3 or later
(see [LICENSE](LICENSE)). It contains no game code, no game data and no console keys.
To use it you must supply your own copy of the game.

## The game

*Four Swords Anniversary Edition* is © Nintendo. This project is not affiliated with,
sponsored or endorsed by Nintendo.

## Third-party components

| Component | Used for | Licence |
|---|---|---|
| TinyCC (source included at `third_party/tinycc/`) | In-process compiler for recompiled modules | LGPL-2.1; relinkable library and corresponding source are included |
| melonDS | DS hardware model: video, audio, DMA, timers, cartridge, Wi-Fi | GPL-3.0-or-later |
| blip-buf (vendored at `third_party/blip-buf/` and built from there; a direct dependency of this project, not built from melonDS's copy) | Band-limited resampling of the audio mixer's output to the host's sample rate | LGPL-2.1-or-later |
| puff (Mark Adler, vendored at `third_party/puff/`, inlined into `kq9e/zip_file.cpp`) | inflate (deflate decompression) for reading zipped game dumps | zlib (see `licenses/puff-Mark-Adler-zlib.txt`) |
| teakra (bundled with melonDS) | DSP emulation | MIT |
| libslirp (bundled with melonDS) | User-mode networking for online play | BSD-3-Clause |
| glad (bundled with melonDS) | Generated OpenGL function loader; the generated files in-tree carry no copyright or licence statement, and the Khronos headers beside them carry the Khronos notice reproduced in `licenses/glad-khronos.txt` (khrplatform.h MIT-style permission; eglplatform.h SPDX Apache-2.0) | See `licenses/glad-khronos.txt` |
| fatfs (bundled with melonDS) | FAT filesystem module | FatFs licence (BSD-style) |
| xxHash (Yann Collet, bundled with melonDS) | Fast non-cryptographic hashing | BSD-2-Clause; text in `licenses/xxhash-BSD-2-Clause.txt` |
| tiny-AES-c (bundled with melonDS) | AES encryption | Unlicense; text in `licenses/tiny-AES-c-Unlicense.txt` |
| SHA-1 (Steve Reid, bundled with melonDS) | SHA-1 hashing | Public domain ("100% Public Domain", Steve Reid); attribution in `licenses/sha1-steve-reid.txt` |
| ProggyClean (Tristan Grimmer, embedded in `third_party/imgui/imgui_draw.cpp` as Dear ImGui's default font data) | Dear ImGui's embedded default bitmap font | MIT as identified in the file; block reproduced in `licenses/ProggyClean-MIT.txt` |
| dolphin (bundled with melonDS) | x64/Arm64 emitter and CPU-detection code | GPL-2.0-or-later |
| FreeBIOS (bundled with melonDS) | Free replacement DS ARM7/ARM9 BIOS — the BIOS the recompiled ARM7 runs against; our two ARM7 SWI fast paths reproduce its behaviour (© 2013 Gilead Kutnick) | BSD-2-Clause |
| SDL3 | Window, input, audio, file dialogs | zlib |
| Dear ImGui | Menus, preferences and the setup screen | MIT |
| LLVM (clang and lld) | Compiles the recompiled game on the player's own machine | Apache-2.0 with LLVM exceptions |
| Selawik (Microsoft, bundled in `assets/fonts/`; unmodified, "Selawik" is a reserved font name) | UI body font | SIL OFL 1.1 |
| TeX Gyre Pagella Bold (GUST e-foundry; converted from CFF OTF to TrueType and renamed "KQ9E Pagella Bold" for stb_truetype, see `assets/fonts/SOURCES.md`) | UI heading font | GUST Font License (LPPL 1.3c) |
| Inconsolata (Google Fonts, bundled in `assets/fonts/`) | UI monospace font | SIL OFL 1.1 |
| Recomp Achievements SDK (`third_party/rl-achievements/`) | RetroAchievements support (casual mode) | Recomp Achievements License 1.0; built without `rl_ra_http.c` — the app supplies its own HTTP via `kq9e::http_request`; small PS5-only change in `rl_ra.c` (fixed "PlayStation 5" system string instead of `uname`) |
| rcheevos (bundled in `third_party/rl-achievements/third_party/rcheevos/`) | RetroAchievements client/runtime and ROM hashing | MIT; text in `licenses/rcheevos-MIT.txt` |
| cJSON (bundled in `third_party/rl-achievements/third_party/cjson/`) | JSON parsing for the SDK | MIT; text in `licenses/cjson-MIT.txt` |

This repository collects the extracted licence texts noted above in a `licenses/`
folder at the repository root. Release packages include the full licence texts in
a `licenses/` folder beside the program (Windows and Linux portable zips).

The LLVM licence text ships in `licenses/` in release packages
(`LLVM-Apache-2.0-with-LLVM-exception.txt`); its text is the official LLVM
Project licence (Apache-2.0 with LLVM Exceptions) from
https://llvm.org/LICENSE.txt, kept in the repository at
`licenses/LLVM-Apache-2.0-with-LLVM-exception.txt` and copied into every
package (the Windows LLVM archive only carries a pointer file, not the
licence text).

## Derived work

The recompiler, runtime and hardware modelling derive from
[FFCCEOT-Recomp](https://github.com/JonathanDC64/FFCCEOT-Recomp), a port of
*Final Fantasy Crystal Chronicles: Echoes of Time*. That engine is reused here for a
different game; its frontend has been removed from this repository.


## RetroAchievements

Powered by RetroAchievements (retroachievements.org)
