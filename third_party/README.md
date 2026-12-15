# Third-party components

Each component keeps its own licence. Release packages collect the licence texts
of the shipped components (`tools/package.py`; see also [NOTICE.md](../NOTICE.md)).

## Vendored in this directory

| Component | Where | Use | Licence |
|---|---|---|---|
| [Dear ImGui](https://github.com/ocornut/imgui) 1.91.9b | `third_party/imgui`, with its SDL3 and SDLRenderer3 backends in `backends/` | The whole user interface: the setup screen, menus and preferences (`kq9e/app.cpp`), built as `kq9e_imgui` | MIT |
| [blip-buf](http://www.slack.net/~ant/) (Shay Green) | `third_party/blip-buf` | Band-limited resampling from the SPU mixer's tick rate to the host's sample rate, in the native SPU's output stage (`runtime/src/spu_out.hpp`); built as `blip_buf` | LGPL-2.1-or-later |

blip-buf is vendored here rather than used out of melonDS's tree on purpose: the native SPU's output
stage depends on it, so it has to outlive melonDS's removal. melonDS's `src/blip-buf/` is a
byte-identical duplicate that stays on disk (so `melonds-local.patch` keeps reverse-applying) but is
**not** compiled -- `melonds_core` links the copy in this directory, because compiling both would be
a duplicate-symbol link error. The `blip_buf` target is declared in the root `CMakeLists.txt` rather
than here, because the ROM-free test build needs it without melonDS.

`compat/` holds a small local build shim (`dirent.h`) used when compiling the
melonDS networking code with MSVC/`clang-cl`; it is project code, not a
third-party component. The GLSL and include fragments beside this file are
likewise local: `third_party/CMakeLists.txt` splices them into melonDS shader
sources at configure time.

## Vendored snapshot (committed in-tree)

| Component | Where | Use | Licence |
|---|---|---|---|
| [melonDS](https://github.com/melonDS-emu/melonDS) | vendored snapshot committed in-tree at `third_party/melonDS` (not a submodule; no upstream commit is recorded in this repository) | Hardware model (CPUs, GPU with its software/OpenGL/compute renderers, SPU, timers, DMA, cartridge, SPI, RTC, Wi-Fi) and the ARMv5 interpreter fallback; core and renderers only (no frontend, JIT or GDB stub), built from the source list in `third_party/CMakeLists.txt` rather than melonDS's own CMake | GPL-3.0-or-later |

Built from inside the melonDS tree, under their own licences there: teakra (the
DSi DSP interpreter, MIT), libslirp with its glib shim (the user-mode networking
layer, BSD-3-Clause), glad (the generated OpenGL loader; the generated files carry
no copyright or licence statement in-tree, and the Khronos headers beside them
carry the Khronos notice reproduced in `licenses/glad-khronos.txt` at the repository
root), and the smaller pieces melonDS carries (fatfs, xxhash, tiny-AES, SHA-1,
blip-buf). Extracted licence texts for xxHash (Yann Collet, BSD-2-Clause),
tiny-AES-c (Unlicense) and SHA-1 (Steve Reid, public domain), and for the
ProggyClean font embedded in Dear ImGui's `imgui_draw.cpp` (Tristan Grimmer, MIT
as identified in the file), are collected in that same `licenses/` folder; see
[NOTICE.md](../NOTICE.md). `tools/package.py` copies the licence texts into release
packages.

`melonds-local.patch` (in this directory) is the record of local melonDS changes
on top of the vendored snapshot, relative to baseline commit `48afbe4`
(`baseline`, 2026-12-09, the point the melonDS tree was committed in this repo).
The upstream melonDS commit is not recorded, but the patch base is: `48afbe4`.

Format: standard `git diff` (paths `a/third_party/melonDS/...` and
`b/third_party/melonDS/...`). Apply or reverse from the repository root:

    git apply --unidiff-zero -p1 third_party/melonds-local.patch
    git apply --unidiff-zero --reverse --check -p1 third_party/melonds-local.patch   # verify it still matches

The `48afbe4` snapshot already contains the earlier ntr-recomp changes
(savestate/rollback support, `NtrDSWifiTimer` to switch off the DS Wi-Fi chip's
microsecond timer, `ARMv5::DeferTimings` for deferred CPU timing-table
rebuilds during state load, and `NtrVideoWriteHook` before palette/VRAM/OAM
writes). This patch therefore records only the delta since that baseline
(currently the `NtrGpu2D`/`NtrSpu` compositor hooks). `ctest` case
`melonds_patch` (and `tools/check_melonds_patch.py`) checks
`git apply --unidiff-zero --reverse --check` so a merge/path-prefix drift fails loudly.

Separately, `third_party/CMakeLists.txt` applies configure-time text patches to
several melonDS sources and shaders (widescreen rendering, stable texture
mapping, fast cartridge transfers), writing patched copies into the build
directory and failing the configure if the upstream text they match has changed.

## Fetched at configure time

| Component | Where | Use | Licence |
|---|---|---|---|
| [SDL3](https://github.com/libsdl-org/SDL) `release-3.4.18` | fetched by CMake FetchContent into the build tree (`_deps`), static, for the game build only | Window, input, audio and file dialogs | zlib |

The first configure therefore needs network access to fetch SDL3.

## Not in this repository

- **LLVM** (`clang-cl`, `lld-link`): not vendored and not fetched by CMake; it
  must be on `PATH` to build, because the presets call it by bare name. Release
  packages bundle a copy (the compiler, the linker and clang's own headers)
  under `toolchain/`, so a player's machine can build the game module from
  their own ROM; the packager pins LLVM 22.1.8 (`--allow-llvm-version` is a
  development-only escape from that pin). Apache-2.0 with LLVM exceptions; the
  licence text ships in `licenses/` in release packages (see [NOTICE.md](../NOTICE.md)).

## Not present

- **No RmlUi or FreeType**: neither is fetched or built. The user interface is
  Dear ImGui on SDL3 (above); the former themed UI and its font files left with
  the former frontend.
- **No Wii disc or cutscene support**, and no vendored `stb_image` image loader.
- **No external revival servers**: online play does not point the game at any
  third-party WFC/revival service. The game's wireless layer is replaced by
  this project's own relay protocol (see [docs/NETPLAY.md](../docs/NETPLAY.md));
  nothing of any revival server is included.
- **No separate config/TOML library, standalone xxHash, bundled TinyCC or
  external ARM decoder library** is vendored, fetched or bundled. The xxHash in
  the build comes from inside melonDS. Generated game code is kept plain C11
  (see `runtime/include/ntr/recomp.h`) so it can also be compiled with other
  small C compilers, but no such compiler is bundled here.
- The external analysis tools named in
  [docs/research/RESEARCH.md](../docs/research/RESEARCH.md) (ds-decomp/dsd, objdiff, apicula) are
  not in this tree and are not fetched by the build; they are developer-side
  references only.
