#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Shabby (shabbypenguin)
# Adapted from PokeMMO-Prospero/scripts/build-title.sh (same owner).
#
# Assemble a native PS5 title (FSELF eboot + libc.prx shim + sce_sys) for Four Swords Recomp.
#
# Runs inside the pokemmo-ps5-buildenv container (ps5-payload-sdk, ps5-opengl, ps5-native-app-boilerplate,
# python3, ninja, clang-18, curl, zip; NO cmake). It mirrors the PS5 integration recipe validated on
# hardware by the PokeMMO project: boilerplate template copy, heap hook sed, malloc wraps, ps5-pie.ld/
# app-symbols.map, runtime_shims.c/app_heap.c, linker group, .env, private SDK copy + AGC import stubs,
# branding, param.json rewrite, native-display-metadata.py, make -C $app app, keystone copy, zip.
#
# Usage:
#   ps5/build-title.sh [--title-id PPSA98002] [--name "Four Swords Recomp"]
#       [--heap-mib 256] [--download-mib 2048] [--sdl-include DIR]
#
# Output: build/ps5/<TITLE_ID>/dist/<TITLE_ID>/ and .zip next to it.
set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)

# Required build-image environment (set by pokemmo-ps5-buildenv / ps5env).
template=${PS5_NATIVE_APP_TEMPLATE:-}
sdk=${PS5_PAYLOAD_SDK:-}
prefix=${PS5_OPENGL_PREFIX:-}
glsrc=${PS5_OPENGL_SOURCE:-}
for req_name in PS5_NATIVE_APP_TEMPLATE PS5_PAYLOAD_SDK PS5_OPENGL_PREFIX PS5_OPENGL_SOURCE; do
    if [[ -z ${!req_name:-} ]]; then
        echo "missing required env: $req_name (run inside the pokemmo-ps5-buildenv container)" >&2
        exit 2
    fi
done

title_id="PPSA98002"
name="Four Swords Recomp"
heap_mib=2048
download_mib=2048
sdl_include="${SDL3_INCLUDE:-}"
suffix="SWORDSRECOMP"

while (($#)); do
    case $1 in
        --title-id) title_id=$2; shift 2 ;;
        --name) name=$2; shift 2 ;;
        --heap-mib) heap_mib=$2; shift 2 ;;
        --download-mib) download_mib=$2; shift 2 ;;
        --sdl-include) sdl_include=$2; shift 2 ;;
        --help|-h) sed -n '1,40p' "$0"; exit 0 ;;
        *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done

# Retail PS5 titles are PPSA + 5 digits; other 9-char A-Z/0-9 ids are experiments (relaxed below).
[[ $title_id =~ ^[A-Z0-9]{9}$ ]] || { echo "--title-id must be 9 characters A-Z/0-9 (retail form: PPSA + 5 digits)" >&2; exit 2; }
retail_id=0
[[ $title_id =~ ^PPSA[0-9]{5}$ ]] && retail_id=1
[[ -n $name ]] || { echo "--name is required" >&2; exit 2; }
[[ $heap_mib =~ ^[0-9]+$ && $download_mib =~ ^[0-9]+$ ]] || { echo "sizes must be integers" >&2; exit 2; }
suffix=${suffix//[^A-Z0-9]/}
[[ $suffix =~ ^[A-Z0-9]{1,16}$ ]] || { echo "content suffix must be 1-16 of A-Z0-9" >&2; exit 2; }

app="$root/build/ps5/$title_id"
dist="$app/dist/$title_id"
deps="$root/build/ps5/deps"

echo "==> Four Swords Recomp PS5 title build"
echo "    title: $title_id  name: $name  heap: ${heap_mib}MiB  download: ${download_mib}MiB"

# ---- SDL3 headers (not in the build image) ---------------------------------
# Prefer --sdl-include / SDL3_INCLUDE, then a cached copy, else download release-3.4.18 once.
if [[ -z $sdl_include ]]; then
    if [[ -d "$deps/sdl3/include/SDL3" ]]; then
        sdl_include="$deps/sdl3/include"
    else
        echo "==> fetching SDL3 release-3.4.18 headers"
        mkdir -p "$deps"
        sdl_tar="$deps/SDL-release-3.4.18.tar.gz"
        curl -fsSL "https://github.com/libsdl-org/SDL/archive/refs/tags/release-3.4.18.tar.gz" -o "$sdl_tar"
        rm -rf "$deps/SDL-release-3.4.18" "$deps/sdl3"
        tar -xzf "$sdl_tar" -C "$deps"
        mkdir -p "$deps/sdl3"
        cp -a "$deps/SDL-release-3.4.18/include" "$deps/sdl3/include"
        sdl_include="$deps/sdl3/include"
    fi
fi
[[ -d "$sdl_include/SDL3" ]] || { echo "SDL3 include dir missing SDL3/ headers: $sdl_include" >&2; exit 2; }

# ---- generated assets (kq9e_version.h, kq9e_assets.cpp, patched melonDS) ----
echo "==> generating embedded assets and patched melonDS sources"
python3 "$root/ps5/gen_sources.py" --out "$app/gen"
for gen_required in \
    "$app/gen/kq9e_version.h" \
    "$app/gen/kq9e_assets.cpp" \
    "$app/gen/melonds_patched/GPU3D.cpp" \
    "$app/gen/melonds_patched/NDSCart.cpp" \
    "$app/gen/melonds_patched/GPU_OpenGL.cpp" \
    "$app/gen/melonds_patched/GPU2D_OpenGL.cpp" \
    "$app/gen/melonds_patched/GPU3D_OpenGL.cpp" \
    "$app/gen/melonds_gen/version.h"; do
    [[ -s $gen_required ]] || { echo "gen_sources.py did not produce: $gen_required" >&2; exit 2; }
done

# ---- boilerplate template --------------------------------------------------
# (cd "$prefix" && sha256sum --check --strict --quiet manifest.sha256)  # optional integrity check; leave manual
rm -rf -- "$app/src" "$app/include" "$app/inc_rt" "$app/inc_imgui" "$app/inc_melon" "$app/inc_melon_gen" \
          "$app/inc_blip" "$app/inc_sdl" "$app/inc_gl" "$app/inc_gen" "$app/inc_shim" "$app/inc_tcc" "$app/vendor" "$app/build" "$app/.deps"
mkdir -p "$app"
cp "$template/Makefile" "$app/Makefile"
for directory in runtime sce_sys tooling tools; do
    mkdir -p "$app/$directory"
    cp -a "$template/$directory/." "$app/$directory/"
done

# Process heap: explicit size instead of the template's "unlimited" (ps5-opengl's validated path).
heap_source="$app/tooling/native/sce_module_writer.cpp"
heap_default='write_u64(result.data, result.heap_size, std::numeric_limits<std::uint64_t>::max());'
[[ $(grep -Fc "$heap_default" "$heap_source") == 1 ]] || { echo "boilerplate heap hook changed: $heap_source" >&2; exit 2; }
heap_hex=$(printf '0x%xULL' $((heap_mib << 20)))
sed -i "s/$heap_default/write_u64(result.data, result.heap_size, $heap_hex);/" "$heap_source"

# ps5-opengl's app heap replaces the allocator wholesale; partial wrapping is unsafe (see its docs).
link_script="$app/tools/build.sh"
[[ $(grep -Fc -- '--eh-frame-hdr \' "$link_script") == 1 ]] || { echo "boilerplate link step changed: $link_script" >&2; exit 2; }
sed -i 's/--eh-frame-hdr \\/--eh-frame-hdr --wrap=malloc --wrap=calloc --wrap=realloc --wrap=free --wrap=posix_memalign --wrap=malloc_usable_size \\/' \
    "$link_script"
cp "$template/tooling/native/ps5-pie.ld" "$app/tooling/native/ps5-pie-base.ld"
cp "$glsrc/native-app/ps5-pie.ld" "$app/tooling/native/ps5-pie.ld"
cp "$glsrc/native-app/app-symbols.map" "$app/tooling/native/app-symbols.map"

# Our C++ code uses exceptions/try-catch; the boilerplate disables them by default.
# (Patch with a count assertion so a template change fails loudly instead of silently misbuilding.)
[[ $(grep -Fc -- '-fno-exceptions -fno-rtti' "$link_script") -ge 1 ]] || { echo "boilerplate -fno-exceptions/-fno-rtti hook changed: $link_script" >&2; exit 2; }
sed -i 's/-fno-exceptions -fno-rtti/-fexceptions -frtti/g' "$link_script"

# Standard selection (template default: .c -> c11, else c++20). Patch with assertions:
# - TinyCC C (vendored) -> gnu11; extra args added after the args= reset below (not here).
# - libslirp C uses GNU extensions (e.g. typeof in VMSTATE macros) -> gnu11 for src/melon/net/libslirp/*.c
# - other .c -> c11
# - melonDS C++ is C++17 upstream (FATStorage u8string()/filesystem awkward under C++20 here) -> c++17
# - everything else C++ -> c++20
std_line='    if [[ $source == *.c ]]; then standard=-std=c11; else standard=-std=c++20; fi'
[[ $(grep -Fc -- "$std_line" "$link_script") == 1 ]] || { echo "boilerplate C++ standard selection line changed: $link_script" >&2; exit 2; }
sed -i 's|    if \[\[ $source == \*.c \]\]; then standard=-std=c11; else standard=-std=c++20; fi|    if [[ $source == src/tcc/*.c ]]; then standard=-std=gnu11; elif [[ $source == src/melon/net/libslirp/*.c ]]; then standard=-std=gnu11; elif [[ $source == *.c ]]; then standard=-std=c11; elif [[ $source == src/melon/* ]]; then standard=-std=c++17; else standard=-std=c++20; fi|' "$link_script"
grep -Fq 'if [[ $source == src/tcc/*.c ]]; then standard=-std=gnu11;' "$link_script" || { echo "failed to patch tcc gnu11 standard selection" >&2; exit 2; }
grep -Fq 'if [[ $source == src/melon/net/libslirp/*.c ]]; then standard=-std=gnu11;' "$link_script" || { echo "failed to patch libslirp gnu11 standard selection" >&2; exit 2; }
grep -Fq 'elif [[ $source == src/melon/* ]]; then standard=-std=c++17;' "$link_script" || { echo "failed to patch melonDS C++17 standard selection" >&2; exit 2; }

# TinyCC per-file compile args: inject AFTER the args=("$standard" ...) reset (line ~152) so they survive.
# TCC_VERSION/CONFIG_TCCDIR are NOT passed (-D): config.h already defines TCC_VERSION and tcc.h defaults CONFIG_TCCDIR.
args_reset_line='    args=("$standard" -O2 -Wall -Wextra -ffunction-sections -fdata-sections)'
[[ $(grep -Fc -- "$args_reset_line" "$link_script") == 1 ]] || { echo "boilerplate args reset line changed: $link_script" >&2; exit 2; }
sed -i 's|    args=("$standard" -O2 -Wall -Wextra -ffunction-sections -fdata-sections)|    args=("$standard" -O2 -Wall -Wextra -ffunction-sections -fdata-sections)\n    [[ $source == src/tcc/*.c ]] \&\& args+=(-DONE_SOURCE=0 -DTCC_TARGET_X86_64 -w -Iinc_tcc -Iinc_tcc/include -Iinc_tcc/shim -Isrc/tcc -O0)|' "$link_script"
grep -Fq '[[ $source == src/tcc/*.c ]] && args+=(-DONE_SOURCE=0 -DTCC_TARGET_X86_64 -w -Iinc_tcc -Iinc_tcc/include -Iinc_tcc/shim -Isrc/tcc -O0)' "$link_script" || { echo "failed to patch tcc args injection" >&2; exit 2; }

# ---- source layout ---------------------------------------------------------
mkdir -p "$app/src" "$app/include" "$app/vendor" "$app/inc_rt" "$app/inc_imgui" "$app/inc_melon" \
         "$app/inc_melon_gen" "$app/inc_blip" "$app/inc_sdl" "$app/inc_gl" "$app/inc_gen" "$app/inc_shim" "$app/inc_tcc" "$app/inc_tcc/include" "$app/inc_tcc/shim" "$app/inc_ra" "$app/inc_ra/third_party/cjson" "$app/inc_ra/third_party/rcheevos/include" "$app/inc_ra/third_party/rcheevos/src"

# ps5-opengl native app glue (same as PokeMMO).
cp "$glsrc/native-app/runtime_shims.c" "$app/src/runtime_shims.c"
cp "$glsrc/native-app/app_heap.c" "$app/src/app_heap.c"
# The real allocator is app_heap.c's mspace (weak default 128 MiB). The module-writer heap_size field
# alone does NOT grow it; without this patch the wrapped malloc/calloc/realloc OOM-abort at 128 MiB.
app_heap_default='__attribute__((weak)) const size_t ps5_opengl_heap_size = 128u * 1024u * 1024u;'
[[ $(grep -Fc -- "$app_heap_default" "$app/src/app_heap.c") == 1 ]] || { echo "app_heap.c heap default changed: $app/src/app_heap.c" >&2; exit 2; }
heap_bytes=$((heap_mib << 20))
python3 - "$app/src/app_heap.c" "$heap_bytes" <<'PY'
import sys
path, n = sys.argv[1], sys.argv[2]
old = '__attribute__((weak)) const size_t ps5_opengl_heap_size = 128u * 1024u * 1024u;'
new = f'__attribute__((weak)) const size_t ps5_opengl_heap_size = {n}ULL;'
s = open(path).read()
if s.count(old) != 1:
    raise SystemExit('app_heap.c heap default not found exactly once')
open(path, 'w').write(s.replace(old, new))
PY
grep -Fq "__attribute__((weak)) const size_t ps5_opengl_heap_size = ${heap_bytes}ULL;" "$app/src/app_heap.c" || { echo "failed to patch app_heap.c heap size" >&2; exit 2; }
# kq9e: copy ONLY the FourSwordsRecomp target sources (kq9e/CMakeLists.txt) + required headers/res.
# Do NOT copy headless.cpp or netplay/relay_main.cpp (they define their own main()).
mkdir -p "$app/src/kq9e/netplay" "$app/src/kq9e/res"
kq9e_cpp=(
  app.cpp app_settings.cpp i18n.cpp paths.cpp online_ui.cpp screen_filter.cpp setup.cpp cia.cpp zip_file.cpp
  ui_shot.cpp ui_theme.cpp console_ui.cpp rom_server.cpp kq9e_hooks.cpp module_loader.cpp update_check.cpp
  http_client.cpp relay_directory.cpp ra.cpp
  mods.cpp archive_patch.cpp
)
kq9e_net_cpp=(netplay/wm_net.cpp netplay/net_client.cpp)
expected_kq9e_cpp=( "${kq9e_cpp[@]}" "${kq9e_net_cpp[@]}" )
for f in "${kq9e_cpp[@]}"; do
  [[ -s "$root/kq9e/$f" ]] || { echo "missing kq9e source: kq9e/$f" >&2; exit 2; }
  cp "$root/kq9e/$f" "$app/src/kq9e/$f"
done
for f in "${kq9e_net_cpp[@]}"; do
  [[ -s "$root/kq9e/$f" ]] || { echo "missing kq9e source: kq9e/$f" >&2; exit 2; }
  cp "$root/kq9e/$f" "$app/src/kq9e/$f"
done
# Headers (all top-level) + netplay headers + res/ (icon_png.h, etc.) + shaders + netplay data includes.
cp "$root"/kq9e/*.hpp "$app/src/kq9e/"
cp "$root"/kq9e/netplay/*.hpp "$app/src/kq9e/netplay/"
cp "$root/kq9e/netplay/desync_blocks.inc" "$app/src/kq9e/netplay/desync_blocks.inc"
cp -a "$root/kq9e/res/." "$app/src/kq9e/res/"
mkdir -p "$app/src/kq9e/shaders"
cp "$root"/kq9e/shaders/*.spv.h "$app/src/kq9e/shaders/"

# Pre-build assertion: copied kq9e cpp set matches expected set exactly.
copied_kq9e_cpp=$( (cd "$app/src/kq9e" && find . -maxdepth 2 -type f -name '*.cpp' | sed 's|^\./||' | sort) )
expected_kq9e_cpp_sorted=$(printf '%s\n' "${expected_kq9e_cpp[@]}" | sort)
if [[ "$copied_kq9e_cpp" != "$expected_kq9e_cpp_sorted" ]]; then
  echo "kq9e .cpp set mismatch (expected vs copied):" >&2
  echo "--- expected ---" >&2; printf '%s\n' "$expected_kq9e_cpp_sorted" >&2
  echo "--- copied ---" >&2; printf '%s\n' "$copied_kq9e_cpp" >&2
  exit 2
fi
echo "==> kq9e sources copied (exact set):"
printf '    %s\n' "${expected_kq9e_cpp[@]}"

# Data/asset includes required by compiled kq9e sources (non-.cpp/.hpp quoted includes).
[[ -s "$app/src/kq9e/netplay/desync_blocks.inc" ]] || { echo "missing staged desync_blocks.inc" >&2; exit 2; }
spv_count=$(find "$app/src/kq9e/shaders" -maxdepth 1 -type f -name '*.spv.h' | wc -l | tr -d ' ')
[[ "$spv_count" == "10" ]] || { echo "expected 10 kq9e/shaders/*.spv.h files, found $spv_count" >&2; exit 2; }
echo "==> kq9e data includes staged: desync_blocks.inc + ${spv_count} shader headers"

# Safety (early): no accidental second main() in copied kq9e sources (the app entry is app.cpp).
bad_mains=$(grep -RnlE '^[[:space:]]*(int|SDL_main)[[:space:]]+main[[:space:]]*\(' "$app/src/kq9e" 2>/dev/null | grep -v '/app\.cpp$' || true)
if [[ -n "$bad_mains" ]]; then
  echo "unexpected main() found in copied kq9e sources:" >&2
  printf '%s\n' "$bad_mains" >&2
  exit 2
fi

# PS5 SDL3 shim.
mkdir -p "$app/src/shim"
cp "$root"/ps5/sdl3_shim/*.cpp "$app/src/shim/"
# The screen filters as GLSL 330 core, next to the shim sources (quoted include, same directory).
cp "$root/kq9e/shaders/screen_filter_glsl.h" "$app/src/shim/"
[[ -s "$app/src/shim/screen_filter_glsl.h" ]] || { echo "missing staged screen_filter_glsl.h" >&2; exit 2; }

# Dear ImGui (sources + backend headers next to sources; headers also go to inc_imgui).
mkdir -p "$app/src/imgui/backends"
cp "$root/third_party/imgui/imgui.cpp" \
   "$root/third_party/imgui/imgui_draw.cpp" \
   "$root/third_party/imgui/imgui_tables.cpp" \
   "$root/third_party/imgui/imgui_widgets.cpp" \
   "$app/src/imgui/"
cp "$root/third_party/imgui/backends/imgui_impl_sdl3.cpp" \
   "$root/third_party/imgui/backends/imgui_impl_sdlrenderer3.cpp" \
   "$app/src/imgui/backends/"
cp "$root"/third_party/imgui/backends/*.h "$app/src/imgui/backends/"

# common / recompiler (recompiler EXCLUDES main.cpp).
mkdir -p "$app/src/common" "$app/src/recompiler"
cp "$root"/common/src/*.cpp "$app/src/common/"
cp "$root/recompiler/src/analysis.cpp" \
   "$root/recompiler/src/decode.cpp" \
   "$root/recompiler/src/emit.cpp" \
   "$root/recompiler/src/program.cpp" \
   "$app/src/recompiler/"
# Copy recompiler headers that live next to sources (if any) so same-dir includes resolve.
find "$root/recompiler/src" -maxdepth 1 -type f \( -name '*.h' -o -name '*.hpp' \) -exec cp {} "$app/src/recompiler/" \;

# runtime/src: copy the full tree (library sources only; no main/test). The brief asks to verify.
if find "$root/runtime/src" -type f \( -name '*main*' -o -name '*test*' \) | grep -q .; then
    echo "warning: runtime/src contains main/test-named files (review):" >&2
    find "$root/runtime/src" -type f \( -name '*main*' -o -name '*test*' \) >&2
fi
mkdir -p "$app/src/runtime"
cp -a "$root/runtime/src/." "$app/src/runtime/"
# Avoid duplicate tiny-AES-c symbols at FSELF link: runtime/src/third_party_aes/aes.c and
# third_party/melonDS/src/tiny-AES-c/aes.c are byte-identical (same upstream). On Windows the static-archive
# link picked one; the PS5 build links every object directly, so compiling both collides on all AES_* symbols.
# Keep aes.h (and unlicense.txt) because runtime dsi_aes.cpp includes the header; drop only the duplicate .c.
rm -f "$app/src/runtime/third_party_aes/aes.c"
[[ -s "$app/src/runtime/third_party_aes/aes.h" ]] || { echo "missing staged runtime third_party_aes/aes.h" >&2; exit 2; }
[[ ! -e "$app/src/runtime/third_party_aes/aes.c" ]] || { echo "duplicate runtime third_party_aes/aes.c should not be staged" >&2; exit 2; }

# blip-buf (band-limited resampler).
mkdir -p "$app/src/blip"
cp "$root/third_party/blip-buf/blip_buf.c" "$root/third_party/blip-buf/blip_buf.h" "$app/src/blip/"

# ---- RetroAchievements SDK (rl-achievements; Recomp Achievements License 1.0) ----
# Stage only the files we build (NOT rl_ra_http.c); the app supplies HTTP via kq9e::http_request.
mkdir -p "$app/src/ra/third_party/cjson" "$app/src/ra/third_party/rcheevos"
cp "$root/third_party/rl-achievements/src/rl_achievements.c" "$root/third_party/rl-achievements/src/rl_ra.c" "$root/third_party/rl-achievements/src/rl_internal.h" "$app/src/ra/"
cp -a "$root/third_party/rl-achievements/third_party/cjson/." "$app/src/ra/third_party/cjson/"
cp -a "$root/third_party/rl-achievements/third_party/rcheevos/." "$app/src/ra/third_party/rcheevos/"
# Headers -> inc_ra (mirrors CMake include dirs).
cp "$root"/third_party/rl-achievements/include/*.h "$app/inc_ra/"
cp -a "$root/third_party/rl-achievements/third_party/cjson/"*.h "$app/inc_ra/third_party/cjson/"
# rcheevos include + src headers.
cp -a "$root/third_party/rl-achievements/third_party/rcheevos/include/." "$app/inc_ra/third_party/rcheevos/include/"
# src headers (recursive) so relative includes resolve.
python3 - "$root/third_party/rl-achievements/third_party/rcheevos/src" "$app/inc_ra/third_party/rcheevos/src" <<'PY'
import os, shutil, sys
src, dst = sys.argv[1], sys.argv[2]
for root, _, files in os.walk(src):
    for name in files:
        if name.endswith(('.h', '.hpp')):
            rel = os.path.relpath(os.path.join(root, name), src)
            out = os.path.join(dst, rel)
            os.makedirs(os.path.dirname(out), exist_ok=True)
            shutil.copy2(os.path.join(root, name), out)
PY
# Assertions.
[[ -s "$app/src/ra/rl_achievements.c" && -s "$app/src/ra/rl_ra.c" && -s "$app/src/ra/rl_internal.h" ]] || { echo "missing staged rl_achievements sources" >&2; exit 2; }
[[ ! -e "$app/src/ra/rl_ra_http.c" ]] || { echo "rl_ra_http.c must NOT be staged" >&2; exit 2; }
echo "==> rl-achievements staged"

# ---- TinyCC (vendored, compiled in for on-console module recompilation) ----
# 12 sources (no tccpe.c - PE target not enabled; SysV x86-64 only).
mkdir -p "$app/src/tcc" "$app/inc_tcc/include" "$app/inc_tcc/shim"
tcc_srcs=(libtcc.c tccpp.c tccgen.c tccdbg.c tccelf.c tccasm.c tccrun.c x86_64-gen.c x86_64-link.c i386-asm.c tcctools.c)
for f in "${tcc_srcs[@]}"; do
    [[ -s "$root/third_party/tinycc/$f" ]] || { echo "missing tinycc source: $f" >&2; exit 2; }
    cp "$root/third_party/tinycc/$f" "$app/src/tcc/$f"
done
# TinyCC top-level headers (libtcc.h, tcc.h, config.h, etc.) + data includes -> inc_tcc.
cp "$root"/third_party/tinycc/*.h "$app/inc_tcc/"
cp "$root/third_party/tinycc/stab.def" "$root/third_party/tinycc/VERSION" "$app/inc_tcc/"
# TinyCC include/ and shim/ trees (headers needed by TinyCC's own build and by generated C).
cp -a "$root/third_party/tinycc/include/." "$app/inc_tcc/include/"
cp -a "$root/third_party/tinycc/shim/." "$app/inc_tcc/shim/"
# Assertions.
staged_tcc=$(find "$app/src/tcc" -maxdepth 1 -type f -name '*.c' | wc -l | tr -d ' ')
[[ "$staged_tcc" == "11" ]] || { echo "expected 11 staged tinycc sources, found $staged_tcc" >&2; exit 2; }
[[ -s "$app/inc_tcc/libtcc.h" ]] || { echo "missing staged inc_tcc/libtcc.h" >&2; exit 2; }
[[ -s "$app/inc_tcc/stab.def" ]] || { echo "missing staged inc_tcc/stab.def" >&2; exit 2; }
echo "==> tinycc staged: ${staged_tcc} sources + headers"

# ---- melonDS sources -------------------------------------------------------
# Mirror third_party/CMakeLists.txt melonds_core exactly, minus the 5 patched files which come from gen.
# Patched (generated): GPU3D.cpp, NDSCart.cpp, GPU_OpenGL.cpp, GPU2D_OpenGL.cpp, GPU3D_OpenGL.cpp.
mkdir -p "$app/src/melon/NDSCart" "$app/src/melon/fatfs" "$app/src/melon/sha1" "$app/src/melon/tiny-AES-c" \
         "$app/src/melon/xxhash" "$app/src/melon/teakra" "$app/src/melon/frontend/glad" \
         "$app/src/melon/net/libslirp/src" "$app/src/melon/net/libslirp/glib"

# Top-level melonDS .cpp sources (from melonds_core list), excluding the 5 patched ones.
for f in \
    ARCodeFile.cpp ARDatabaseDAT.cpp AREngine.cpp ARM.cpp ARMInterpreter.cpp \
    ARMInterpreter_ALU.cpp ARMInterpreter_Branch.cpp ARMInterpreter_LoadStore.cpp CP15.cpp \
    CRC32.cpp DMA.cpp DMA_Timings.cpp DSi.cpp DSi_AES.cpp DSi_Camera.cpp \
    DSi_DSP.cpp DSi_I2C.cpp DSi_I2S.cpp DSi_NAND.cpp DSi_NDMA.cpp DSi_NWifi.cpp \
    DSi_SD.cpp DSi_SPI_TSC.cpp FATIO.cpp FATStorage.cpp GBACart.cpp \
    GBACartMotionPak.cpp GPU.cpp GPU_Soft.cpp GPU2D.cpp GPU2D_Soft.cpp \
    GPU3D_Soft.cpp GPU3D_Texcache.cpp Mic.cpp NDS.cpp ROMList.cpp \
    FreeBIOS.cpp RTC.cpp Savestate.cpp SPI.cpp SPI_Firmware.cpp SPU.cpp \
    Utils.cpp Wifi.cpp WifiAP.cpp \
    GPU3D_Compute.cpp GPU3D_TexcacheOpenGL.cpp OpenGLSupport.cpp; do
    cp "$root/third_party/melonDS/src/$f" "$app/src/melon/$f"
done
# Top-level melonDS headers next to sources (needed for relative includes like ../../Savestate.h from teakra).
find "$root/third_party/melonDS/src" -maxdepth 1 -type f \( -name '*.h' -o -name '*.hpp' \) -exec cp {} "$app/src/melon/" \;

# Fix staged PlatformOGL.h fallback in src copy too (quoted includes from src/melon resolve to src/melon first).
# The upstream fallback is broken: #define MELONDS_GL_HEADER "\"frontend/glad/glad.h\"" (quotes become part of filename).
platform_ogl_src="$app/src/melon/PlatformOGL.h"
[[ -s $platform_ogl_src ]] || { echo "missing staged src/melon/PlatformOGL.h: $platform_ogl_src" >&2; exit 2; }
old_ogl_src='#define MELONDS_GL_HEADER "\"frontend/glad/glad.h\""'
new_ogl_src='#define MELONDS_GL_HEADER "frontend/glad/glad.h"'
[[ $(grep -Fc "$old_ogl_src" "$platform_ogl_src") == 1 ]] || { echo "PlatformOGL.h fallback not found/changed (expected exactly once): $platform_ogl_src" >&2; exit 2; }
python3 - "$platform_ogl_src" <<'PY'
import sys
path = sys.argv[1]
text = open(path, 'r', encoding='utf-8').read()
old = '#define MELONDS_GL_HEADER "' + chr(92) + '"' + 'frontend/glad/glad.h' + chr(92) + '"' + '"'
new = '#define MELONDS_GL_HEADER "frontend/glad/glad.h"'
assert old in text, 'PlatformOGL.h fallback not found'
assert text.count(old) == 1, 'PlatformOGL.h fallback not unique'
open(path, 'w', encoding='utf-8', newline='\n').write(text.replace(old, new, 1))
PY
[[ $(grep -Fc "$new_ogl_src" "$platform_ogl_src") == 1 ]] || { echo "PlatformOGL.h fallback patch failed: $platform_ogl_src" >&2; exit 2; }
[[ $(grep -Fc "$old_ogl_src" "$platform_ogl_src") == 0 ]] || { echo "PlatformOGL.h old fallback still present: $platform_ogl_src" >&2; exit 2; }

# The 5 patched melonDS sources come from gen (same filenames / top-level locations).
cp "$app/gen/melonds_patched/GPU3D.cpp" "$app/src/melon/GPU3D.cpp"
cp "$app/gen/melonds_patched/NDSCart.cpp" "$app/src/melon/NDSCart.cpp"
cp "$app/gen/melonds_patched/GPU_OpenGL.cpp" "$app/src/melon/GPU_OpenGL.cpp"
cp "$app/gen/melonds_patched/GPU2D_OpenGL.cpp" "$app/src/melon/GPU2D_OpenGL.cpp"
cp "$app/gen/melonds_patched/GPU3D_OpenGL.cpp" "$app/src/melon/GPU3D_OpenGL.cpp"

# Subdirectory sources.
cp "$root"/third_party/melonDS/src/NDSCart/*.cpp "$root"/third_party/melonDS/src/NDSCart/*.h "$app/src/melon/NDSCart/"
cp "$root/third_party/melonDS/src/fatfs/ff.c" \
   "$root/third_party/melonDS/src/fatfs/ffsystem.c" \
   "$root/third_party/melonDS/src/fatfs/ffunicode.c" \
   "$root/third_party/melonDS/src/fatfs/ff.h" \
   "$root/third_party/melonDS/src/fatfs/ffconf.h" \
   "$root/third_party/melonDS/src/fatfs/diskio.h" \
   "$app/src/melon/fatfs/"
cp "$root/third_party/melonDS/src/sha1/sha1.c" "$root/third_party/melonDS/src/sha1/sha1.h" "$root/third_party/melonDS/src/sha1/sha1.hpp" "$app/src/melon/sha1/"
cp "$root/third_party/melonDS/src/tiny-AES-c/aes.c" "$root/third_party/melonDS/src/tiny-AES-c/aes.h" "$root/third_party/melonDS/src/tiny-AES-c/aes.hpp" "$app/src/melon/tiny-AES-c/"
cp "$root/third_party/melonDS/src/xxhash/xxhash.c" "$root/third_party/melonDS/src/xxhash/xxhash.h" "$root/third_party/melonDS/src/xxhash/xxh3.h" "$app/src/melon/xxhash/"
# glad: compile only glad.c (per CMakeLists); copy its local headers too.
cp "$root/third_party/melonDS/src/frontend/glad/glad.c" "$root/third_party/melonDS/src/frontend/glad/glad.h" "$root/third_party/melonDS/src/frontend/glad/khrplatform.h" "$app/src/melon/frontend/glad/"

# melonDS net (the 3 files CMake builds: Net.cpp, Net_Slirp.cpp, PacketDispatcher.cpp).
cp "$root/third_party/melonDS/src/net/Net.cpp" \
   "$root/third_party/melonDS/src/net/Net_Slirp.cpp" \
   "$root/third_party/melonDS/src/net/PacketDispatcher.cpp" \
   "$app/src/melon/net/"
# Net headers are needed for same-dir/bare includes (CMake gave melonds_net PUBLIC ${MS}/net).
find "$root/third_party/melonDS/src/net" -maxdepth 1 -type f \( -name '*.h' -o -name '*.hpp' \) -exec cp {} "$app/src/melon/net/" \;

# libslirp (mirrors third_party/melonDS/src/net/libslirp/CMakeLists.txt). Sources keep their relative
# layout (src/, glib/). The version header is generated below into inc_melon so includes resolve.
for f in \
    src/arp_table.c src/bootp.c src/cksum.c src/dhcpv6.c src/dnssearch.c src/if.c \
    src/ip6_icmp.c src/ip6_input.c src/ip6_output.c src/ip_icmp.c src/ip_input.c src/ip_output.c \
    src/mbuf.c src/misc.c src/ncsi.c src/ndp_table.c src/sbuf.c src/slirp.c src/socket.c \
    src/state.c src/stream.c src/tcp_input.c src/tcp_output.c src/tcp_subr.c src/tcp_timer.c \
    src/tftp.c src/udp6.c src/udp.c src/util.c src/version.c src/vmstate.c \
    glib/glib.c; do
    cp "$root/third_party/melonDS/src/net/libslirp/$f" "$app/src/melon/net/libslirp/$f"
done

# melonDS teakra (11 cpp files from third_party/CMakeLists.txt melonds_teakra).
# Stage preserving upstream layout: src/teakra/src/*.{cpp,h,hpp,inl} and src/teakra/include/...
# so relative includes resolve (e.g. ../include/teakra/disassembler.h, ../../Savestate.h).
mkdir -p "$app/src/melon/teakra/src" "$app/src/melon/teakra/include"
for f in ahbm.cpp apbp.cpp btdmp.cpp disassembler.cpp dma.cpp timer.cpp memory_interface.cpp mmio.cpp parser.cpp processor.cpp teakra.cpp; do
    [[ -s "$root/third_party/melonDS/src/teakra/src/$f" ]] || { echo "missing teakra source: $f" >&2; exit 2; }
    cp "$root/third_party/melonDS/src/teakra/src/$f" "$app/src/melon/teakra/src/$f"
done
# Copy teakra src-local headers/support files needed by the 11 compiled sources.
find "$root/third_party/melonDS/src/teakra/src" -maxdepth 1 -type f \( -name '*.h' -o -name '*.hpp' -o -name '*.inl' \) -exec cp {} "$app/src/melon/teakra/src/" \;
cp -a "$root/third_party/melonDS/src/teakra/include/." "$app/src/melon/teakra/include/"
# Assertions for the relative-include layout.
[[ -s "$app/src/melon/teakra/src/parser.cpp" ]] || { echo "missing staged teakra src/parser.cpp" >&2; exit 2; }
[[ -s "$app/src/melon/teakra/include/teakra/disassembler.h" ]] || { echo "missing staged teakra include/teakra/disassembler.h" >&2; exit 2; }
[[ -s "$app/src/melon/Savestate.h" ]] || { echo "missing staged melon Savestate.h (needed by teakra ../../Savestate.h)" >&2; exit 2; }

# Generated assets cpp.
mkdir -p "$app/src/gen"
cp "$app/gen/kq9e_assets.cpp" "$app/src/gen/kq9e_assets.cpp"
# ---- include directories ---------------------------------------------------
# Merged runtime/common/recompiler public headers -> include/
cp -a "$root/runtime/include/." "$app/include/"
cp -a "$root/common/include/." "$app/include/"
cp -a "$root/recompiler/include/." "$app/include/"

# runtime/src headers (private headers referenced by runtime sources).
python3 - "$root/runtime/src" "$app/inc_rt" <<'PY'
import os, shutil, sys
src, dst = sys.argv[1], sys.argv[2]
for root, _, files in os.walk(src):
    for name in files:
        if name.endswith(('.h', '.hpp')):
            rel = os.path.relpath(os.path.join(root, name), src)
            out = os.path.join(dst, rel)
            os.makedirs(os.path.dirname(out), exist_ok=True)
            shutil.copy2(os.path.join(root, name), out)
PY

# imgui headers (full tree of headers).
python3 - "$root/third_party/imgui" "$app/inc_imgui" <<'PY'
import os, shutil, sys
src, dst = sys.argv[1], sys.argv[2]
for root, _, files in os.walk(src):
    for name in files:
        if name.endswith(('.h', '.hpp')):
            rel = os.path.relpath(os.path.join(root, name), src)
            out = os.path.join(dst, rel)
            os.makedirs(os.path.dirname(out), exist_ok=True)
            shutil.copy2(os.path.join(root, name), out)
PY

# melonDS headers (full src tree of headers, preserving paths).
python3 - "$root/third_party/melonDS/src" "$app/inc_melon" <<'PY'
import os, shutil, sys
src, dst = sys.argv[1], sys.argv[2]
for root, _, files in os.walk(src):
    for name in files:
        if name.endswith(('.h', '.hpp')):
            rel = os.path.relpath(os.path.join(root, name), src)
            out = os.path.join(dst, rel)
            os.makedirs(os.path.dirname(out), exist_ok=True)
            shutil.copy2(os.path.join(root, name), out)
PY

# Fix staged PlatformOGL.h fallback only (never touch repo). The upstream fallback is:
#   #define MELONDS_GL_HEADER "\"frontend/glad/glad.h\""  (broken: quotes become part of filename)
# CMake normally passes -DMELONDS_GL_HEADER="frontend/glad/glad.h" on the command line, but we cannot
# quote reliably through .env/build.sh, so we repair the staged header fallback instead.
platform_ogl="$app/inc_melon/PlatformOGL.h"
[[ -s $platform_ogl ]] || { echo "missing staged PlatformOGL.h: $platform_ogl" >&2; exit 2; }
old_ogl='#define MELONDS_GL_HEADER "\"frontend/glad/glad.h\""'
new_ogl='#define MELONDS_GL_HEADER "frontend/glad/glad.h"'
[[ $(grep -Fc "$old_ogl" "$platform_ogl") == 1 ]] || { echo "PlatformOGL.h fallback not found/changed (expected exactly once): $platform_ogl" >&2; exit 2; }
python3 - "$platform_ogl" <<'PY'
import sys
path = sys.argv[1]
text = open(path, 'r', encoding='utf-8').read()
old = '#define MELONDS_GL_HEADER "' + chr(92) + '"' + 'frontend/glad/glad.h' + chr(92) + '"' + '"'
new = '#define MELONDS_GL_HEADER "frontend/glad/glad.h"'
assert old in text, 'PlatformOGL.h fallback not found'
assert text.count(old) == 1, 'PlatformOGL.h fallback not unique'
open(path, 'w', encoding='utf-8', newline='\n').write(text.replace(old, new, 1))
PY
[[ $(grep -Fc "$new_ogl" "$platform_ogl") == 1 ]] || { echo "PlatformOGL.h fallback patch failed: $platform_ogl" >&2; exit 2; }
[[ $(grep -Fc "$old_ogl" "$platform_ogl") == 0 ]] || { echo "PlatformOGL.h old fallback still present: $platform_ogl" >&2; exit 2; }
[[ -s "$app/inc_melon/frontend/glad/glad.h" ]] || { echo "missing inc_melon/frontend/glad/glad.h (needed by MELONDS_GL_HEADER)" >&2; exit 2; }

# melonDS generated headers (version.h + OpenGL_shaders/*.h) and teakra include.
cp -a "$app/gen/melonds_gen/." "$app/inc_melon_gen/"
cp -a "$root/third_party/melonDS/src/teakra/include/." "$app/inc_melon_gen/"

# blip-buf headers.
cp "$root/third_party/blip-buf/blip_buf.h" "$app/inc_blip/blip_buf.h"

# SDL3 headers.
cp -a "$sdl_include/." "$app/inc_sdl/"

# OpenGL headers from ps5-opengl (EGL, GL, KHR, ps5_opengl_display*.h).
cp -a "$prefix/include/." "$app/inc_gl/"

# Generated version header and ui_assets.hpp for kq9e_assets.cpp.
cp "$app/gen/kq9e_version.h" "$app/inc_gen/kq9e_version.h"
cp "$root/kq9e/ui_assets.hpp" "$app/inc_gen/ui_assets.hpp"

# libslirp: generate libslirp-version.h (normally produced by cmake configure_file) into an include path.
# Version matches third_party/melonDS/src/net/libslirp/CMakeLists.txt (project libslirp VERSION 4.8.0).
cat > "$app/inc_melon/net/libslirp/src/libslirp-version.h" <<'HDR'
/* SPDX-License-Identifier: BSD-3-Clause */
#ifndef LIBSLIRP_VERSION_H_
#define LIBSLIRP_VERSION_H_

#ifdef __cplusplus
extern "C" {
#endif

#define SLIRP_MAJOR_VERSION 4
#define SLIRP_MINOR_VERSION 8
#define SLIRP_MICRO_VERSION 0
#define SLIRP_VERSION_STRING "4.8.0"

#define SLIRP_CHECK_VERSION(major,minor,micro)                          \
    (SLIRP_MAJOR_VERSION > (major) ||                                   \
     (SLIRP_MAJOR_VERSION == (major) && SLIRP_MINOR_VERSION > (minor)) || \
     (SLIRP_MAJOR_VERSION == (major) && SLIRP_MINOR_VERSION == (minor) && \
      SLIRP_MICRO_VERSION >= (micro)))

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* LIBSLIRP_VERSION_H_ */
HDR

# libslirp glib shim uses G_LOG_DOMAIN as a string macro (glib.h: g_debug/warning/error/critical).
# The upstream CMake defines it via -D; to avoid quoted-define escaping through .env/build.sh, add a
# safe default in the copied header (build output only, not the repo source) with an assertion.
glib_h="$app/inc_melon/net/libslirp/glib/glib.h"
[[ -f $glib_h ]] || { echo "missing copied glib.h for slirp patch: $glib_h" >&2; exit 2; }
if ! grep -Fq 'G_LOG_DOMAIN' "$glib_h"; then
    echo "expected G_LOG_DOMAIN in glib.h (upstream changed?): $glib_h" >&2
    exit 2
fi
if ! grep -Fq '#ifndef G_LOG_DOMAIN' "$glib_h"; then
    python3 - "$glib_h" <<'PY'
import sys
path = sys.argv[1]
text = open(path, 'r', encoding='utf-8').read()
old = '#include <stdio.h>'
new = '#include <stdio.h>\n\n#ifndef G_LOG_DOMAIN\n#define G_LOG_DOMAIN "Slirp"\n#endif'
assert old in text, 'glib.h anchor missing'
open(path, 'w', encoding='utf-8', newline='\n').write(text.replace(old, new, 1))
PY
    grep -Fq '#define G_LOG_DOMAIN "Slirp"' "$glib_h" || { echo "failed to patch glib.h G_LOG_DOMAIN default" >&2; exit 2; }
fi
# ---- .env / linker group ---------------------------------------------------
# One linker group: ps5-opengl plus the C++ runtime it needs (same recipe as PokeMMO).
compiler_runtime=$("${PS5_CLANG:-clang-18}" --print-resource-dir)/lib/linux/libclang_rt.builtins-x86_64.a
{
    printf 'SEARCH_DIR("%s")\nSEARCH_DIR("%s")\n' "$sdk/target/lib" "$prefix/lib"
    printf 'EXTERN(ps5_agc_gate2_run)\nGROUP (\n'
    for library in "$prefix/lib/libPS5OpenGL.a" "$sdk/target/lib/libunwind.a" "$sdk/target/lib/libc++abi.a" \
        "$sdk/target/lib/libc++.a" "$compiler_runtime"; do
        [[ -s $library ]] || { echo "missing library: $library" >&2; exit 2; }
        printf '  "%s"\n' "$library"
    done
    printf ')\n'
} > "$app/vendor/libps5_opengl_group.a"

# APP_DEFINITIONS:
# - MELONDS_GL_HEADER is intentionally NOT passed here. PlatformOGL.h (melonDS) already defines the
#   identical fallback when unset: #define MELONDS_GL_HEADER "\"frontend/glad/glad.h\"". Passing it via
#   .env/build.sh risks quote/backslash mangling (the brief called this out); relying on the fallback is
#   byte-identical and robust.
# - Slirp: LIBSLIRP_STATIC_BUILD/BUILDING_LIBSLIRP mirror the upstream libslirp CMake. G_LOG_DOMAIN is
#   provided as a default in the copied glib.h (see patch above) to avoid quoted-define escaping.
# - No WIN32-only slirp defs (_WINSOCK_DEPRECATED_NO_WARNINGS) on PS5.
{
    printf 'APP_INCLUDE_PATHS = include inc_rt inc_imgui inc_melon inc_melon/net inc_melon/net/libslirp/src inc_melon/net/libslirp/glib inc_melon_gen inc_blip inc_sdl inc_gl inc_gen inc_shim inc_tcc inc_ra inc_ra/third_party/cjson inc_ra/third_party/rcheevos/include inc_ra/third_party/rcheevos/src\n'
    printf 'APP_STATIC_ARCHIVES = vendor/libps5_opengl_group.a\n'
    printf 'APP_DEFINITIONS = GL_GLEXT_PROTOTYPES=1 SDL_MAIN_HANDLED=1 ARCHITECTURE_x86_64=1 OGLRENDERER_ENABLED=1 KQ9E_CONSOLE_UI_DEFAULT=1 LIBSLIRP_STATIC_BUILD=1 BUILDING_LIBSLIRP=1 RC_DISABLE_LUA=1 RL_ACH_WITH_RA=1 RC_CLIENT_SUPPORTS_HASH=1 RC_HASH_NO_ENCRYPTED=1 RC_HASH_NO_ZIP=1\n'
} > "$app/.env"

# ---- private SDK copy + AGC import stubs -----------------------------------
mkdir -p "$app/.deps"
cp -a "$template/.deps/native" "$app/.deps/native"
app_sdk="$app/.deps/native/ps5-payload-sdk"
mkdir -p "$app/build/native-imports"
for stub in agc_link_stub:libSceAgc agc_driver_link_stub:libSceAgcDriver; do
    source=${stub%%:*} library=${stub##*:}
    PS5_PAYLOAD_SDK="$app_sdk" sh "$app/tooling/prospero-clang18" -std=c11 -O2 -fPIC -ffunction-sections -fdata-sections \
        -c "$glsrc/native-app/$source.c" -o "$app/build/native-imports/$source.o"
    "$app_sdk/bin/prospero-lld" --shared -soname "$library.prx" -o "$app_sdk/target/lib/$library.so" \
        "$app/build/native-imports/$source.o"
done

# Relax boilerplate title-id checks for non-retail PPSA ids (same as PokeMMO).
if ((!retail_id)); then
    sed -i 's/r"PPSA\\d{5}"/r"[A-Z0-9]{9}"/; s/-PPSA\\d{5}_00-/-[A-Z0-9]{9}_00-/' "$app/tools/build.sh"
    grep -q '\[A-Z0-9\]{9}_00' "$app/tools/build.sh" || { echo "could not relax the boilerplate's title id check" >&2; exit 2; }
fi

# ---- branding --------------------------------------------------------------
# Copy branding assets (icon/background) into sce_sys. Kept out of the source copy so the boilerplate's
# default sound/art are replaced cleanly.
branding_dir="$root/ps5/branding"
for file in icon0.png background.dds; do
    [[ -s $branding_dir/$file ]] || { echo "branding file missing: $branding_dir/$file" >&2; exit 2; }
done
rm -f "$app/sce_sys/"{snd0.at9,background-source.png,launch-background-source.png}
cp "$branding_dir/icon0.png" "$app/sce_sys/icon0.png"
cp "$branding_dir/background.dds" "$app/sce_sys/pic0.dds"
cp "$branding_dir/background.dds" "$app/sce_sys/pic1.dds"

# ---- param.json ------------------------------------------------------------
# Start from ps5-opengl's param.json (keeps address-space/page-table fields) and set our identity.
# contentVersion maps VERSION MAJOR.MINOR.PATCH -> (MAJOR+1).MINOR.PATCH (NN.NNN.NNN), monotonic.
version_str=$(tr -d ' \r\n' < "$root/VERSION" 2>/dev/null || echo "0.0.0")
python3 - "$glsrc/native-app/param.json" "$app/sce_sys/param.json" "$title_id" "$name" "$suffix" "$download_mib" "$version_str" <<'PY'
import json, re, sys
from pathlib import Path
source, target, title_id, name, suffix, download, release = sys.argv[1:]
param = json.loads(Path(source).read_text())
param["titleId"] = title_id
# conceptId must be numeric; for retail PPSAxxxxx use the 5 digits, else a stable numeric fallback.
param["conceptId"] = title_id[4:] if title_id[4:].isdigit() else "99999"
# contentId: UP9000-<TITLE_ID>_00-<suffix padded to 16 with 0>
param["contentId"] = f"UP9000-{title_id}_00-" + suffix.ljust(16, "0")[:16]
# Keep the source param's localizedParameters structure (ps5-opengl's template).
loc = param.setdefault("localizedParameters", {})
en = loc.setdefault("en-US", param.get("en-USTitle", ""))
if isinstance(en, dict):
    en["titleName"] = name
else:
    loc["en-US"] = {"titleName": name}
param["downloadDataSize"] = int(download)
m = re.match(r"(\d+)\.(\d+)\.(\d+)", release)
if m:
    major, minor, patch = (int(x) for x in m.groups())
    param["contentVersion"] = f"{major + 1:02d}.{minor:03d}.{patch:03d}"
Path(target).write_text(json.dumps(param, indent=2) + "\n")
PY
python3 "$glsrc/tools/native-display-metadata.py" "$app/sce_sys/param.json" --fps 60

# ---- build -----------------------------------------------------------------
# Final safety: no accidental second main() in copied kq9e/gen sources (only app.cpp owns main).
bad_mains=$(grep -RnlE '^[[:space:]]*(int|SDL_main)[[:space:]]+main[[:space:]]*\(' "$app/src/kq9e" "$app/src/gen" 2>/dev/null | grep -v '/app\.cpp$' || true)
if [[ -n "$bad_mains" ]]; then
    echo "unexpected main() found in copied kq9e/gen sources:" >&2
    printf '%s\n' "$bad_mains" >&2
    exit 2
fi

echo "==> building (make -C $app app)"
make -C "$app" --no-print-directory app

# Copy keystone AFTER make (dist is created by make).
[[ -s $branding_dir/keystone ]] || { echo "branding file missing: $branding_dir/keystone" >&2; exit 2; }
cp "$branding_dir/keystone" "$dist/sce_sys/keystone"

for required in eboot.bin sce_module/libc.prx sce_sys/param.json sce_sys/keystone; do
    [[ -s $dist/$required ]] || { echo "missing output: $required" >&2; exit 1; }
done
(cd "$app/dist" && rm -f "$title_id.zip" && zip -rq "$title_id.zip" "$title_id")
printf '\nTitle folder: %s\nZip:          %s\n' "${dist#"$root"/}" "${dist#"$root"/}.zip"
