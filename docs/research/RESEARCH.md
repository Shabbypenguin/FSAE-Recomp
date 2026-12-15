# Research notes

Snapshot of the research done on 2026-10-07 before any code was written.
Tags: **[V]** checked against a primary source (repo/README/source), **[R]** reported by a
secondary source, **[I]** our inference, **[ROM]** measured directly from the USA ROM by our
own analysis scripts (no ROM data is reproduced here beyond short identifiers/facts).

---

## 1. The DS recomp / decomp / port landscape

### 1.1 Static recompilers

| Project | What it is | Status | License | Notes |
|---|---|---|---|---|
| [ndsrecomp](https://github.com/RetroPortingToolKit/ndsrecomp) | The only real DS static recompiler. ARM/Thumb decode → IR → C "banks", TOML-configured. Recompiles **both** ARM9 and ARM7. | Pre-alpha v0.6.x, ~52★, very active | Mostly **PolyForm Noncommercial**; runner/armv4t/support/oracle MIT; melonDS-derived parts GPL-3.0 | Thin LLE runtime: bus, dual-CPU scheduler, DMA, CP15, card, 2D/3D (melonDS compute renderer derived), SDL3, audio. RAM-copied code runs on a bounded interpreter tier (MPH adds TinyCC hot-compiled tier). Adaptive widescreen up to 21:9 per audited title. Wiimmfi demonstrated with Mario Kart DS. [V] |
| [arm-recomp-core](https://github.com/mstan/arm-recomp-core) | Shared ARM decoder / IR / reference interpreter extracted from ndsrecomp (profiles `armv4t`, `armv4t_gba`, `armv5te_nds`) | Young, 3★ | **MIT** | Candidate building block for our recompiler front-end. [V] |
| [Metroid Prime Hunters Recomp](https://github.com/mstan/MetroidPrimeHuntersRecomp) | Most mature DS recomp title (on ndsrecomp) | v0.7.x-alpha, "partly playable", ~251★ | as ndsrecomp | Up to 4× internal res, texture filtering, 4:3→21:9, mouse+keyboard. [V] |
| [SM64DS Recomp](https://github.com/mstan/supermario64dsrecomp) | ndsrecomp + sm64ds-decomp symbols | reaches gameplay | as ndsrecomp | Uses decomp symbols for full function coverage; uses the recomp-ui launcher. [V] |
| [JUSDecomp](https://github.com/drj613/JUSDecomp) | Jump Ultimate Stars | claims "fully playable", Wiimmfi | — | ds-decomp extraction + melonDS-derived 3D/Wi-Fi. [V] |

Not useful: ImLunaHey/ds-recomp (a TypeScript emulator despite the name), 3dsrecomp (3DS target).

### 1.2 Decompilation tooling

- **[ds-decomp / dsd](https://github.com/AetiasHax/ds-decomp)** (MIT): ROM extract/build, automatic analysis
  (`init`), delinking to ELF, `lcf`, objdiff config, **`sig apply`** (signature-match NitroSDK / DWC
  functions). This is our primary *analysis* tool for function discovery and labelling. [V]
- **[objdiff](https://github.com/encounter/objdiff)** (MIT/Apache-2.0): ARM-capable diffing. [V]
- Decomps for reference on SDK idioms: [pret/pokeplatinum](https://github.com/pret/pokeplatinum),
  [zeldaret/ph](https://github.com/zeldaret/ph), [zeldaret/st](https://github.com/zeldaret/st),
  sm64ds-decomp, KH 358/2 Days (100% matching in 2026 [R]). [V]
- **[apicula](https://github.com/scurest/apicula)**: viewer/converter for NitroSystem G3D formats
  (BMD0/BTX0/BCA0…), useful for checking our renderer against the game's assets. [V]

### 1.3 Native DS ports with a replacement SDK (no hardware emulation)

- **[pokeplatinum PC port](https://github.com/cybervisi0n/pokeplatinum)** on
  **[libntr](https://github.com/cybervisi0n/libntr)** (MIT): a drop-in NitroSDK replacement that
  translates DS 3D APIs to OpenGL with upscaling. Playable start-to-finish (experimental). [V]
- **[khdays-port](https://github.com/Yokimitsuro/khdays-port)** (MIT): Kingdom Hearts 358/2 Days. SDL3 +
  Vulkan, GPU skinning, **own SSEQ synth (no ARM7)**, NitroFS VFS. Another Square Enix DS title from the same era. [V]

These show the "replace the SDK with high-level code" approach. It needs a decomp first, which we
don't have, but the HLE ideas (SSEQ synth, G3 → modern GPU) carry over to a recomp runtime.

### 1.4 Emulator references

- **[melonDS](https://github.com/melonDS-emu/melonDS)** (GPL-3.0): the reference for DS hardware behaviour.
  It has a compute-shader 3D renderer (accurate *and* upscalable), and Wi-Fi + libslirp. [V]
- **WideMelon** (GPL-3.0 melonDS fork): widens only the 3D render target and projection while compositing
  2D at native size. Needs the OpenGL renderer. [V]

### 1.5 Non-DS recomp runtimes we borrow ideas from

| Project | Idea we take |
|---|---|
| [N64Recomp](https://github.com/N64Recomp/N64Recomp) + [N64ModernRuntime](https://github.com/N64Recomp/N64ModernRuntime) | ELF/TOML-driven C generation; overlay handling; the "ultramodern" pattern of re-implementing SDK services (threads, message queues, VI) on host primitives; ROM select + XXH3 hash validation; committed symbol TOMLs (addresses aren't copyrighted). |
| [RT64](https://github.com/rt64/rt64) | Frame interpolation to high refresh rates by matching per-draw transforms across frames. Widescreen handled in the renderer plus game hooks. |
| [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) / [Unleashed Recompiled](https://github.com/hedge-dev/UnleashedRecomp) | Mid-function hooks, jump-table config, a polished controller-navigable installer that validates and extracts user-provided game files per-file. |
| [Dusklight](https://github.com/TwilitRealm/dusklight) (TP, decomp-based) on [Aurora](https://github.com/encounter/aurora)/[borealis](https://github.com/encounter/borealis) | **RmlUi** (HTML/CSS) for the user-facing UI and Dear ImGui only for debug tools. Prelaunch screen with disc hash validation. F1 / Back / R+Start opens a menu bar (Settings, Warp, Editor, Achievements, Mods, Reset, Quit). Settings tabs: Prelaunch, Video, Input, Audio, Gameplay, Cheats, Interface, Tools. |

#### High frame rates in other projects
Checked against their source (October 2026). Every project whose game logic is a fixed step keeps the logic at its
rate and interpolates the rendering. Only engines that already used delta time run faster logic.

- **[RT64](https://github.com/rt64/rt64) (Zelda64Recomp, other N64Recomp ports).**
  - **Display rate.** The display-rate setting is Original, Display (the swapchain's rate) or Manual. Pacing counts
    integer ticks and gives each display frame a weight between the previous and current game frame
    (`src/hle/rt64_workload_queue.cpp`).
  - **Tagging.** Patches tag matrices with extended display-list commands, mostly the `gEXMatrixGroup*` macros: a
    32-bit ID and, for each component (position, rotation, scale, skew, perspective, vertices, tiles), interpolate,
    skip or auto. Zelda assigns an ID per actor spawn index × limb (plus post-limb draws), a fixed camera ID, and
    ranges for particles and the sky (`patches/transform_ids.h`, `actor_transform_tagging.c`).
  - **Matching.** Tagged matrices are paired by ID in submission order. Untagged ones are matched heuristically:
    draw-call hashes, then candidate transforms scored by distance, basis and screen position
    (`src/hle/rt64_game_frame.cpp`).
  - **Blending.** Matrices are decomposed into translation, rotation (quaternion slerp), scale, skew and perspective
    (`src/common/rt64_math.cpp`, `rt64_rigid_body.cpp`). The camera deliberately stays element-wise ("cameras
    usually look better with simple interpolation").
  - **Cuts.** Camera cuts come from velocity-predicted thresholds plus per-scene overrides. Actors get a
    "skip interpolation next frame" flag, set by hand on warps and animation changes.
  - **Latency.** Up to one logic frame; a patch moves the input poll and frame submission later to reduce it.
- **[Ship of Harkinian](https://github.com/HarbourMasters/Shipwright).**
  - **Record and replay.** It records the game's CPU matrix-stack calls into a tree keyed by (pointer, int), for
    example `(actor, 0)`, and replays them with interpolated inputs (`soh/soh/frame_interpolation.cpp`).
  - **Blending.** There is no decomposition. Angles are lerped, snapping above 90°. Other matrices are lerped
    element-wise, with actor children made relative to the actor's matrix first (against the "paper" squash).
  - **Cuts.** A camera epoch snaps the camera.
  - **Rate.** It runs up to 360 Hz or the display refresh rate.
- **sm64ex `60fps_ex.patch`.** Previous transforms are stored per object, and it renders twice per tick at a fixed
  midpoint. 60 Hz only.
- **Unleashed Recompiled, Perfect Dark port.** The engines natively use delta time, so the frame rate was unlocked and
  high-fps bugs patched one by one (frame-rate-independent camera easing, clamped dt, scaled constants). Perfect Dark
  is experimental above about 165 Hz.
- **DS.** No DS port, decomp or emulator with frame interpolation was found.

### 1.7 Licensing landscape

- MIT: N64Recomp, RT64, XenonRecomp, arm-recomp-core, libntr, ds-decomp, khdays-port, recomp-ui.
- GPL-3.0: melonDS, WideMelon, N64ModernRuntime, any ndsrecomp runner binary.
- **PolyForm Noncommercial (ndsrecomp core)** has a possible conflict with GPL-3.0's "no further restrictions" clause. **We do not take a dependency on the ndsrecomp core.**
- Our choice: **GPL-3.0-or-later** for the whole repo. We can then port or adapt melonDS hardware
  code (GX rasterisation rules, SPU, 2D engine) where useful, and still use MIT/BSD/zlib libraries. See [LEGAL.md](../LEGAL.md).

---
