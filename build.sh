#!/usr/bin/env bash
# Build Four Swords Recomp from source.
#
#   ./build.sh
# Options:
#   --clean            Wipe the build directory first.
#   --tests            Run ctest after a successful build.
#   --game <ON|OFF>    Build the runtime and game executable. Default ON.
#                      Use --game OFF for a ROM-free build (KQ9E_BUILD_GAME=OFF).
#   --no-package       Skip producing the distributable archive.
#   --version <V>      Version string for the package (default: git tag or package.py default).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$ROOT"

CLEAN=0
TESTS=0
GAME="ON"
NO_PACKAGE=0
VERSION=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    --clean|-clean|-Clean) CLEAN=1; shift ;;
    --tests|-tests|-Tests) TESTS=1; shift ;;
    --game|-game|-Game)
      GAME="$2"; shift 2 ;;
    --game=*|-game=*|-Game=*) GAME="${1#*=}"; shift ;;
    --no-package|--noPackage|--nopackage) NO_PACKAGE=1; shift ;;
    --version|-version|-Version)
      VERSION="$2"; shift 2 ;;
    --version=*|-version=*|-Version=*) VERSION="${1#*=}"; shift ;;
    -h|--help) sed -n '1,20p' "$0"; exit 0 ;;
    *) echo "Unknown option: $1" >&2; exit 2 ;;
  esac
done

game_norm="$(printf '%s' "$GAME" | tr '[:lower:]' '[:upper:]')"
case "$game_norm" in
  OFF|FALSE|0) GAME_ON=0 ;;
  *) GAME_ON=1 ;;
esac
GAME_ARG=$([ "$GAME_ON" -eq 1 ] && echo ON || echo OFF)

PRESET="linux-release"
BUILD_DIR="$ROOT/build/linux-release"

say() { echo "$*"; }
fail() { echo "ERROR: $*" >&2; exit 1; }

# --- Tool detection ---------------------------------------------------------
find_tool() {
  # usage: find_tool name fallback1 fallback2...
  local name="$1"; shift
  if command -v "$name" >/dev/null 2>&1; then
    command -v "$name"; return 0
  fi
  for p in "$@"; do
    if [[ -x "$p" ]]; then echo "$p"; return 0; fi
  done
  return 1
}

# clang/clang++ common locations
LLVM_BINS=()
for d in /usr/lib/llvm-*/bin /usr/local/lib/llvm-*/bin /opt/llvm*/bin /opt/llvm/bin; do
  [[ -d "$d" ]] && LLVM_BINS+=("$d")
done
CLANG_CANDS=()
if [[ ${#LLVM_BINS[@]} -gt 0 ]]; then
  for d in "${LLVM_BINS[@]}"; do CLANG_CANDS+=("$d/clang"); done
fi
CLANGPP_CANDS=()
if [[ ${#LLVM_BINS[@]} -gt 0 ]]; then
  for d in "${LLVM_BINS[@]}"; do CLANGPP_CANDS+=("$d/clang++"); done
fi

CMAKE_EXE="$(find_tool cmake /usr/bin/cmake /usr/local/bin/cmake /opt/cmake/bin/cmake)" || true
NINJA_EXE="$(find_tool ninja /usr/bin/ninja /usr/local/bin/ninja)" || true
CLANG_EXE="$(find_tool clang /usr/bin/clang /usr/local/bin/clang "${CLANG_CANDS[@]}")" || true
CLANGPP_EXE="$(find_tool clang++ /usr/bin/clang++ /usr/local/bin/clang++ "${CLANGPP_CANDS[@]}")" || true
CTEST_EXE="$(find_tool ctest /usr/bin/ctest /usr/local/bin/ctest)" || true

missing=()
[[ -z "${CMAKE_EXE:-}" ]] && missing+=("CMake (expected on PATH or in /usr/bin, /usr/local/bin, /opt/cmake/bin)")
[[ -z "${NINJA_EXE:-}" ]] && missing+=("Ninja (expected on PATH or in /usr/bin, /usr/local/bin)")
[[ -z "${CLANG_EXE:-}" ]] && missing+=("clang (expected on PATH or under /usr/lib/llvm-*/bin)")
[[ -z "${CLANGPP_EXE:-}" ]] && missing+=("clang++ (expected on PATH or under /usr/lib/llvm-*/bin)")

if [[ ${#missing[@]} -gt 0 ]]; then
  echo "ERROR: missing required tools:" >&2
  for m in "${missing[@]}"; do echo "  - $m" >&2; done
  echo "" >&2
  echo "Install:" >&2
  echo "  - CMake 3.28+ and Ninja (your distro package manager)." >&2
  echo "  - clang/clang++ (e.g. apt install clang, or a LLVM install under /usr/lib/llvm-*/bin)." >&2
  exit 1
fi

# melonDS source check
if [[ "$GAME_ON" -eq 1 ]]; then
  if [[ ! -d "$ROOT/third_party/melonDS" ]]; then
    fail "third_party/melonDS is missing. The game build needs the vendored melonDS source. Re-clone, or build with --game OFF."
  fi
fi

# --- Clean ------------------------------------------------------------------
if [[ "$CLEAN" -eq 1 ]]; then
  say "[build] Cleaning $BUILD_DIR ..."
  rm -rf "$BUILD_DIR"
fi

# --- Configure --------------------------------------------------------------
LOGDIR="${TMPDIR:-/tmp}/opencode"
mkdir -p "$LOGDIR"
CONFIGURE_LOG="$LOGDIR/configure.log"
say "[build] Configuring (preset: $PRESET, KQ9E_BUILD_GAME=$GAME_ARG) ..."
set +e
cmake --preset "$PRESET" "-DKQ9E_BUILD_GAME=$GAME_ARG" 2>&1 | tee "$CONFIGURE_LOG"
configure_status=${PIPESTATUS[0]}
set -e
if [[ $configure_status -ne 0 ]]; then
  log_text="$(cat "$CONFIGURE_LOG" 2>/dev/null || true)"
  is_network=0
  if [[ "$GAME_ON" -eq 1 ]]; then
    if printf '%s' "$log_text" | grep -qiE 'failed to download|could not resolve|ssl|certificate|timeout|timed out|connection refused|proxy|failed to connect|unable to access|fetch|git clone|failed to fetch'; then
      is_network=1
    fi
  fi
  if [[ "$is_network" -eq 1 ]]; then
    echo "ERROR: configure failed while fetching SDL3 from GitHub." >&2
    echo "This usually means no network access, a proxy, or a firewall blocked the download." >&2
    echo "SDL3 (release-3.4.18) is fetched on the first configure into the build tree; it is not vendored." >&2
    echo "Check your connection/proxy settings and re-run. Full log: $CONFIGURE_LOG" >&2
  else
    echo "ERROR: configure failed." >&2
    echo "Full log: $CONFIGURE_LOG" >&2
    tail -n 30 "$CONFIGURE_LOG" >&2 || true
  fi
  exit 1
fi

# --- Build ------------------------------------------------------------------
BUILD_LOG="$LOGDIR/build.log"
say "[build] Building ..."
set +e
cmake --build --preset "$PRESET" 2>&1 | tee "$BUILD_LOG"
build_status=${PIPESTATUS[0]}
set -e
if [[ $build_status -ne 0 ]]; then
  echo "ERROR: build failed." >&2
  echo "Full log: $BUILD_LOG" >&2
  tail -n 30 "$BUILD_LOG" >&2 || true
  exit 1
fi

# --- Tests ------------------------------------------------------------------
if [[ "$TESTS" -eq 1 ]]; then
  if [[ -z "${CTEST_EXE:-}" ]]; then
    echo "ERROR: ctest not found; cannot run tests." >&2
    exit 1
  fi
  say "[build] Running tests ..."
  set +e
  "$CTEST_EXE" --test-dir "$BUILD_DIR" --output-on-failure
  test_status=$?
  set -e
  if [[ $test_status -ne 0 ]]; then
    echo "ERROR: tests failed." >&2
    exit 1
  fi
fi

# --- Packaging --------------------------------------------------------------
ARTIFACT=""
if [[ "$NO_PACKAGE" -eq 0 && "$GAME_ON" -eq 0 ]]; then
  say "[build] Skipping packaging: the game build is disabled (--game OFF); packaging needs the game build."
elif [[ "$NO_PACKAGE" -eq 0 ]]; then
  if ! command -v python3 >/dev/null 2>&1 && ! command -v python >/dev/null 2>&1; then
    echo "ERROR: python not found; the packager needs Python 3." >&2
    exit 1
  fi
  PYTHON="$(command -v python3 || command -v python)"
  say "[build] Packaging (python tools/package.py linux) ..."
  DOCKER_AVAILABLE=0
  if command -v docker >/dev/null 2>&1; then DOCKER_AVAILABLE=1; fi

  if [[ "$DOCKER_AVAILABLE" -eq 1 ]]; then
    PKG_ARGS=(tools/package.py linux)
    [[ -n "$VERSION" ]] && PKG_ARGS+=(--version "$VERSION")
    set +e
    "$PYTHON" "${PKG_ARGS[@]}" 2>&1 | tee "$LOGDIR/package.log"
    pkg_status=${PIPESTATUS[0]}
    set -e
    if [[ $pkg_status -ne 0 ]]; then
      echo "ERROR: packaging failed." >&2
      tail -n 30 "$LOGDIR/package.log" >&2 || true
      exit 1
    fi
    # find produced AppImage
    APPIMAGE="$(ls -t "$ROOT"/dist/*.AppImage 2>/dev/null | head -n 1)"
    if [[ -z "$APPIMAGE" || ! -f "$APPIMAGE" ]]; then
      echo "ERROR: packaging reported success but no AppImage found in dist/." >&2
      exit 1
    fi
    ROOT_ARTIFACT="$ROOT/$(basename "$APPIMAGE")"
    cp -f "$APPIMAGE" "$ROOT_ARTIFACT"
    ARTIFACT="$(cd "$ROOT" && realpath "$ROOT_ARTIFACT")"
  else
    fail "Docker is required for packaging (the Linux package is an AppImage built inside Docker by tools/package.py linux), but Docker was not found. Install Docker and re-run, or use --no-package to skip packaging. (An existing build directory is never packaged.)"
  fi
fi

# --- Summary ----------------------------------------------------------------
say "[build] Build complete."
if [[ "$GAME_ON" -eq 1 ]]; then
  if [[ -f "$BUILD_DIR/kq9e/FourSwordsRecomp" ]]; then
    say "[build] Executable: $BUILD_DIR/kq9e/FourSwordsRecomp"
  else
    say "[build] Output directory: $BUILD_DIR"
  fi
else
  say "[build] Output directory: $BUILD_DIR (no game executable; KQ9E_BUILD_GAME=OFF)"
fi
if [[ -n "$ARTIFACT" ]]; then
  say "[build] Artifact produced."
  echo "$ARTIFACT"
fi
exit 0
