#!/usr/bin/env python3
"""Builds a release package: the program and the compiler it needs, and nothing of the game.

  python tools/package.py windows [--version 1.0.2] [--llvm-dir DIR] [--no-build]
  python tools/package.py linux   [--version 1.0.2] [--no-build]
        (run inside tools/docker/linux.Dockerfile's image: see docs/PACKAGING.md)

The package holds the program, a small piece of LLVM (clang and the linker, with clang's own headers: the player's PC
builds the game module with them from the player's own ROM) and the licences. It never holds a ROM, a save, generated
game code or a built game module: the package is scanned for them before it is written.

The LLVM comes from --llvm-dir (an installed LLVM of the pinned version) or is downloaded once into build/pkgcache and
checked against the SHA-256 pinned below.

Linux is one build (KQ9E_CONSOLE_UI_DEFAULT=ON, the default on every platform) shipped twice: a portable tar.gz to
extract into a writable folder, and a single-file AppImage. Both carry recomplauncher.json beside the program.
"""
from __future__ import annotations

import argparse
import contextlib
import hashlib
import os
import platform
import shutil
import subprocess
import sys
import tarfile
import urllib.request
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(Path(__file__).resolve().parent))
import check_no_game_data as guard  # noqa: E402

LLVM_VERSION = "22.1.8"

# Pinned PyInstaller used to build the standalone FourSwordsModkit.exe.
PYINSTALLER_VERSION = "6.22.3"
LLVM_MAJOR = LLVM_VERSION.split(".")[0]
LLVM_RELEASE = f"https://github.com/llvm/llvm-project/releases/download/llvmorg-{LLVM_VERSION}/"
LLVM_ARCHIVES = {  # platform -> (file, sha256, name of the folder inside)
    "windows": ("clang+llvm-22.1.8-x86_64-pc-windows-msvc.tar.xz",
                "d96c2cc1736f4eb7fa43cb9bbdf56d93551a9ae0a9aadb9c99c3c3b2b712a234",
                "clang+llvm-22.1.8-x86_64-pc-windows-msvc"),
    "linux": ("LLVM-22.1.8-Linux-X64.tar.xz",
              "df0e1ecf16caf3489a272a5eea4eec9b0d82878f6477fa309504f918a0006384",
              "LLVM-22.1.8-Linux-X64"),
}

# What of LLVM goes into the package (paths inside an LLVM install).
LLVM_FILES = {
    "windows": ["bin/clang.exe", "bin/lld-link.exe", "bin/ld.lld.exe"],
    "linux": ["bin/clang", "bin/lld"],  # (clang-22, ld.lld and the shared libraries are added by name below)
}

# Licence texts copied into the package: (name in licenses/, path from the repo root or the build tree's _deps).
LICENSES = [
    # The Windows archive's Support/LICENSE.TXT is only a pointer to the full text.
    ("LLVM-Apache-2.0-with-LLVM-exception.txt", "licenses/LLVM-Apache-2.0-with-LLVM-exception.txt"),
    ("melonDS-GPL-3.0.txt", "third_party/melonDS/LICENSE"),
    # blip-buf ships from our own vendored copy, which is the one actually compiled; melonDS's
    # byte-identical in-tree duplicate is not built (see third_party/README.md), so the licence text
    # is credited to blip-buf itself rather than as a melonDS sub-component.
    ("blip-buf-LGPL-2.1.txt", "third_party/blip-buf/license.txt"),
    ("melonDS-dolphin.txt", "third_party/melonDS/src/dolphin/license_dolphin.txt"),
    ("melonDS-fatfs.txt", "third_party/melonDS/src/fatfs/LICENSE.txt"),
    ("melonDS-libslirp.txt", "third_party/melonDS/src/net/libslirp/COPYRIGHT"),
    ("melonDS-teakra.txt", "third_party/melonDS/src/teakra/LICENSE"),
    # FreeBIOS's licence notice is the header comment in FreeBIOS.h (FreeBIOS_Data.h, which it
    # guards, carries no header of its own); copy that file whole, as the list above does.
    ("melonDS-FreeBIOS.txt", "third_party/melonDS/src/FreeBIOS.h"),
    ("SDL3.txt", "_deps/sdl3-src/LICENSE.txt"),
    ("DearImGui-MIT.txt", "third_party/imgui/LICENSE.txt"),
    ("Selawik-OFL.txt", "assets/fonts/Selawik-LICENSE.txt"),
    ("TeXGyrePagella-GFL.txt", "assets/fonts/GUST-FONT-LICENSE.txt"),
    ("Inconsolata-OFL.txt", "assets/fonts/Inconsolata-OFL.txt"),
    ("xxhash-BSD-2-Clause.txt", "licenses/xxhash-BSD-2-Clause.txt"),
    ("tiny-AES-c-Unlicense.txt", "licenses/tiny-AES-c-Unlicense.txt"),
    ("sha1-steve-reid.txt", "licenses/sha1-steve-reid.txt"),
    ("ProggyClean-MIT.txt", "licenses/ProggyClean-MIT.txt"),
    ("glad-khronos.txt", "licenses/glad-khronos.txt"),
    ("recomp-achievements-1.0.txt", "licenses/recomp-achievements-1.0.txt"),
    ("rcheevos-MIT.txt", "licenses/rcheevos-MIT.txt"),
    ("cjson-MIT.txt", "licenses/cjson-MIT.txt"),
    ("puff-Mark-Adler-zlib.txt", "licenses/puff-Mark-Adler-zlib.txt"),
]

README_TXT = """FourSwordsRecomp ({version})

1. {start}
2. Provide your own copy of the game: your own legal dump of Four Swords Anniversary Edition - USA (game code KQ9E, 14,496,768
   bytes) or Europe (game code KQ9V, 14,848,000 bytes), as .nds/.srl/.dsi, an unencrypted .cia, or a .zip containing one of those (.7z and other archives must be extracted first; an encrypted .cia must be decrypted first). Languages are selectable in
   Setup and Preferences (USA dump: English/French/Spanish; Europe dump: five languages). The setup identifies it and builds the game
   into this program on your machine, once. Nothing else has to be installed. A USA and a Europe player cannot share a room.

This package contains no game data. It is a beta; see the version number in Help > About when reporting a problem.
{extra}
Your saves and settings are created beside the program: the `game` folder, the `saves` folder and `settings.ini`.
{modkit}
The licences of what the package contains are in the licenses folder and NOTICE.md.
"""

# Only the Windows package ships the standalone modding tool.
MODKIT_TXT = r"""
FourSwordsModkit.exe (modding tool): `FourSwordsModkit.exe dump <rom.nds> <workspace>` dumps your ROM into an editable workspace; edit files under `edit\`, then `FourSwordsModkit.exe build <workspace> <mod_dir>` writes a per-entry mod folder into the game's `mods/` folder.
"""


def run(cmd, **kw):
    print("+", " ".join(str(c) for c in cmd), flush=True)
    subprocess.run([str(c) for c in cmd], check=True, **kw)


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def version_from_tag() -> str | None:
    # A commit may have multiple tags; validate the one that triggered the release.
    if os.environ.get("GITHUB_REF_TYPE") == "tag":
        return os.environ["GITHUB_REF_NAME"].removeprefix("v")
    try:
        out = subprocess.run(["git", "describe", "--tags", "--exact-match"], cwd=ROOT, capture_output=True, text=True)
        tag = out.stdout.strip()
        if out.returncode == 0 and tag:
            return tag[1:] if tag.startswith("v") else tag
    except OSError:
        pass
    return None


def version_from_file() -> str:
    vf = ROOT / "VERSION"
    if vf.is_file():
        v = vf.read_text(encoding="utf-8").strip()
        if v:
            return v
    sys.exit("missing or empty VERSION file at the repo root")


def resolve_version(explicit: str | None) -> str:
    version = version_from_file()
    tag = version_from_tag()
    if tag is not None and tag != version:
        sys.exit(f"release tag version {tag!r} disagrees with VERSION ({version}); refusing to package")
    return version if tag is not None else explicit or version


def check_net_switches(build_dir: Path):
    cache = build_dir / "CMakeCache.txt"
    if not cache.is_file() or "KQ9E_DEV_NET_SWITCHES:BOOL=OFF" not in cache.read_text(encoding="utf-8").splitlines():
        sys.exit(f"{build_dir}: rebuild without --no-build to disable test-only network switches")


def llvm_source(target: str, llvm_dir: str | None) -> Path:
    """The folder of an LLVM install (with bin/ and lib/) of the pinned version."""
    if llvm_dir:
        return Path(llvm_dir)
    name, digest, inner = LLVM_ARCHIVES[target]
    # On Windows the compiler's own path ends up in the PDB, so the download is kept in a folder that says nothing about who
    # built the package (not in the repo, whose folder name is the builder's choice).
    cache = Path(os.environ["ProgramData"]) / "kq9e-pkgcache" if platform.system() == "Windows" and "ProgramData" in os.environ else ROOT / "build" / "pkgcache"
    unpacked = cache / inner
    if (unpacked / "bin").is_dir():
        return unpacked
    cache.mkdir(parents=True, exist_ok=True)
    archive = cache / name
    if not archive.exists() or sha256(archive) != digest:
        url = LLVM_RELEASE + name.replace("+", "%2B")
        print(f"downloading {url} ({name})", flush=True)
        urllib.request.urlretrieve(url, archive)
        if sha256(archive) != digest:
            archive.unlink()
            sys.exit(f"{name}: the download does not match the pinned SHA-256")
    wanted = tuple(f"{inner}/{p}" for p in ("bin/", "lib/clang/", "lib/libLLVM", "lib/libclang-cpp"))
    print(f"unpacking the parts of {name} the package needs", flush=True)
    with tarfile.open(archive, "r:xz") as tar:
        for member in tar:
            if member.name.startswith(wanted):
                tar.extract(member, cache)
    return unpacked


def check_llvm(llvm: Path, target: str, allow_mismatch: bool = False):
    exe = llvm / "bin" / ("clang.exe" if target == "windows" else "clang")
    out = subprocess.run([str(exe), "--version"], capture_output=True, text=True)
    first = out.stdout.splitlines()[0] if out.stdout else ""
    if LLVM_VERSION not in first:
        if not allow_mismatch:
            sys.exit(f"{exe}: expected LLVM {LLVM_VERSION}, found '{first}'")
        print(f"using LLVM {first}, package pins {LLVM_VERSION} - reproducibility not guaranteed", flush=True)


@contextlib.contextmanager
def neutral_root(target: str):
    r"""The repo as seen by the build. On Windows it is a drive of its own (subst), so the object and debug info paths of the
    package read `Z:\build\pkg-windows\...` and not a folder of the machine that built it."""
    if target != "windows":
        yield ROOT
        return
    used = {c.upper() for c in "ABCDEFGHIJKLMNOPQRSTUVWXYZ" if Path(f"{c}:/").exists()}
    letter = next((c for c in "ZYXWVUTSRQ" if c not in used), None)
    if letter is None:
        sys.exit("no free drive letter for the neutral build path")
    run(["subst", f"{letter}:", ROOT])
    try:
        yield Path(f"{letter}:/")
    finally:
        subprocess.run(["subst", f"{letter}:", "/D"])


def build(target: str, root: Path, build_dir: Path, llvm: Path | None = None):
    if target == "windows":
        if llvm is None:
            sys.exit("a windows package must be built by the llvm it ships")
        extra = []
        if llvm is not None:
            # The package ships this llvm, so the program must be built by it: a clang-cl found on PATH would build the
            # program with one compiler and bundle another, which is exactly what pinning exists to prevent.
            on_path = shutil.which("clang-cl")
            packaged = llvm / "bin" / "clang-cl.exe"
            if on_path is not None and os.path.normcase(os.path.realpath(on_path)) != os.path.normcase(os.path.realpath(str(packaged))):
                print(f"warning: clang-cl on PATH is {on_path}, not the packaged {packaged}; building with the packaged one", flush=True)
            extra = [f"-DCMAKE_C_COMPILER={(llvm / 'bin' / 'clang-cl.exe').as_posix()}", f"-DCMAKE_CXX_COMPILER={(llvm / 'bin' / 'clang-cl.exe').as_posix()}",
                     f"-DCMAKE_LINKER={(llvm / 'bin' / 'lld-link.exe').as_posix()}", f"-DCMAKE_RC_COMPILER={(llvm / 'bin' / 'llvm-rc.exe').as_posix()}",
                     f"-DCMAKE_MT={(llvm / 'bin' / 'llvm-mt.exe').as_posix()}"]
        run(["cmake", "--preset", "release", "-B", build_dir, "-DKQ9E_PACKAGE=ON", "-DKQ9E_DEV_NET_SWITCHES=OFF", "-DKQ9E_ROM=", "-DCMAKE_BUILD_TYPE=RelWithDebInfo"] + extra, cwd=root)
        if llvm is not None:
            check_build_compiler(build_dir, llvm)
    else:
        run(["cmake", "--preset", "linux-release", "-B", build_dir, "-DKQ9E_PACKAGE=ON", "-DKQ9E_DEV_NET_SWITCHES=OFF", "-DKQ9E_ROM="], cwd=root)
    run(["cmake", "--build", build_dir], cwd=root)
    run(["ctest", "--test-dir", build_dir, "--output-on-failure"], cwd=root)


def check_build_compiler(build_dir: Path, llvm: Path):
    """Refuses a build configured with a compiler other than the one the package ships."""
    cache = build_dir / "CMakeCache.txt"
    if not cache.exists():
        sys.exit(f"{cache} is missing: cannot tell which compiler built the package")
    expected = {"CMAKE_C_COMPILER": llvm / "bin" / "clang-cl.exe",
                "CMAKE_CXX_COMPILER": llvm / "bin" / "clang-cl.exe",
                "CMAKE_LINKER": llvm / "bin" / "lld-link.exe",
                "CMAKE_RC_COMPILER": llvm / "bin" / "llvm-rc.exe",
                "CMAKE_MT": llvm / "bin" / "llvm-mt.exe"}
    found = {}
    for line in cache.read_text(errors="ignore").splitlines():
        key, sep, value = line.partition("=")
        name = key.split(":", 1)[0]
        if sep and name in expected and value:
            found[name] = value
    for name, want in expected.items():
        got = found.get(name)
        if got is None:
            sys.exit(f"{cache} has no {name}: cannot tell which compiler built the package")
        if os.path.normcase(os.path.realpath(got)) != os.path.normcase(os.path.realpath(str(want))):
            sys.exit(f"the package ships {want}, but the build used {got}")
    print(f"compiler check: {found['CMAKE_CXX_COMPILER']} (the compiler the package ships)", flush=True)


def copy_llvm(llvm: Path, target: str, stage: Path):
    tc = stage / "toolchain"
    for rel in LLVM_FILES[target]:
        dst = tc / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(llvm / rel, dst)
    exe = llvm / "bin" / ("clang.exe" if target == "windows" else "clang")
    out = subprocess.run([str(exe), "-print-resource-dir"], capture_output=True, text=True)
    inc = Path(out.stdout.strip()) / "include"
    if not inc.is_dir():
        sys.exit(f"{inc} is missing (clang's own headers)")
    shutil.copytree(inc, tc / "lib" / "clang" / inc.parent.name / "include")


def copy_fonts(stage: Path):
    """Bundle the UI fonts (and their provenance note) next to the executable."""
    fonts_src = ROOT / "assets" / "fonts"
    if not fonts_src.is_dir():
        sys.exit(f"bundled fonts missing: {fonts_src}")
    out = stage / "fonts"
    out.mkdir(exist_ok=True)
    wanted = {"selawk.ttf", "selawkb.ttf", "KQ9EPagella-Bold.ttf", "Inconsolata-Regular.ttf", "Inconsolata-Bold.ttf", "SOURCES.md"}
    for name in sorted(wanted):
        src = fonts_src / name
        if not src.exists():
            sys.exit(f"bundled font missing: {src}")
        shutil.copy2(src, out / name)


def copy_licenses(build_dir: Path, stage: Path):
    out = stage / "licenses"
    out.mkdir(exist_ok=True)
    for name, rel in LICENSES:
        src = build_dir / rel if rel.startswith("_deps/") else ROOT / rel
        if not src.exists():
            sys.exit(f"licence text missing: {src}")
        shutil.copy2(src, out / name)
    shutil.copy2(ROOT / "LICENSE", stage / "LICENSE")
    shutil.copy2(ROOT / "NOTICE.md", stage / "NOTICE.md")


def scan(stage: Path):
    """Refuses a package with game data in it."""
    bad = []
    for p in stage.rglob("*"):
        if not p.is_file():
            continue
        name = p.name.lower()
        if p.suffix.lower() in guard.FORBIDDEN_EXTS or name.startswith(("func_table", "kq9e_game", "libkq9e_game", "kq9e_generated")) \
                or name in ("manifest.ini", "kq9e.sav", "rom.nds"):
            bad.append(p)
        elif p.suffix.lower() == ".c" and "generated" in p.read_text(errors="ignore")[:400].lower():
            bad.append(p)
    if bad:
        sys.exit("game data in the package:\n  " + "\n  ".join(str(b) for b in bad))


def check_no_build_paths(stage: Path):
    """Refuses a program or debug file that holds the folder of the machine that built it."""
    needles = {str(ROOT).lower().encode(), str(ROOT).replace("\\", "/").lower().encode()}
    for f in stage.iterdir():
        if f.suffix.lower() in (".exe", ".pdb"):
            data = f.read_bytes().lower()
            for n in needles:
                if n in data:
                    sys.exit(f"{f.name} contains the build folder {n.decode()}")


def zip_dir(stage: Path, out: Path):
    out.parent.mkdir(parents=True, exist_ok=True)
    if out.exists():
        out.unlink()
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for p in sorted(stage.rglob("*")):
            if p.is_file():
                z.write(p, Path(stage.name) / p.relative_to(stage))


def targz_dir(stage: Path, out: Path):
    """The stage as a gzip tar, under one top-level folder (the stage's name), as the zips are.

    Symbolic links (the toolchain's clang/ld.lld) and the executable bits are kept: tarfile stores a link as a link,
    and the mode as it is on disk."""
    out.parent.mkdir(parents=True, exist_ok=True)
    if out.exists():
        out.unlink()
    top = stage.name
    with tarfile.open(out, "w:gz", compresslevel=9) as t:
        t.add(stage, arcname=top, recursive=False)
        for p in sorted(stage.rglob("*")):
            t.add(p, arcname=f"{top}/{p.relative_to(stage).as_posix()}", recursive=False)


MODKIT_BUILD_DIR = ROOT / "build" / "pkg-modkit-exe"
MODKIT_WORK_DIR = ROOT / "build" / "pkg-modkit-work"


def modkit_sources_latest_mtime() -> float:
    candidates = [ROOT / "tools" / "modkit.py"]
    candidates += sorted((ROOT / "tools").glob("*.py"))
    mtimes = [p.stat().st_mtime for p in candidates if p.exists()]
    return max(mtimes) if mtimes else 0.0


def build_modkit_exe() -> Path:
    """Builds (or reuses) the one-file FourSwordsModkit.exe under build/."""
    MODKIT_BUILD_DIR.mkdir(parents=True, exist_ok=True)
    MODKIT_WORK_DIR.mkdir(parents=True, exist_ok=True)
    exe = MODKIT_BUILD_DIR / "FourSwordsModkit.exe"
    if exe.exists() and exe.stat().st_mtime >= modkit_sources_latest_mtime():
        print(f"modkit exe up to date: {exe}", flush=True)
        return exe
    try:
        import PyInstaller  # noqa: F401
    except ImportError:
        run([sys.executable, "-m", "pip", "install", f"pyinstaller=={PYINSTALLER_VERSION}"])
    run([sys.executable, "-m", "PyInstaller", "--onefile", "--name", "FourSwordsModkit",
         "--noconfirm", "--clean",
         "--distpath", MODKIT_BUILD_DIR,
         "--workpath", MODKIT_WORK_DIR,
         "--specpath", MODKIT_WORK_DIR,
         str(ROOT / "tools" / "modkit.py")])
    if not exe.exists():
        sys.exit(f"modkit build did not produce {exe}")
    return exe


def package_windows(args):
    version = resolve_version(args.version)
    build_dir = ROOT / "build" / "pkg-windows"
    llvm = llvm_source("windows", args.llvm_dir)
    check_llvm(llvm, "windows", args.allow_llvm_version)
    if not args.no_build:
        shutil.rmtree(build_dir, ignore_errors=True)  # (a clean configure: nothing cached from another folder or compiler path)
        with neutral_root("windows") as root:
            try:
                tools = root / llvm.relative_to(ROOT)  # (the compiler is seen through the neutral drive too: its path ends up in the PDB)
            except ValueError:
                tools = llvm
            build("windows", root, root / "build" / "pkg-windows", tools)
    else:
        check_build_compiler(build_dir, llvm)  # (--no-build: the exe is already built, so prove it was built by the packaged compiler)
    check_net_switches(build_dir)
    exe = build_dir / "kq9e" / "FourSwordsRecomp.exe"
    if not exe.exists():
        sys.exit(f"{exe} was not built")

    modkit_exe = build_modkit_exe()

    stage = ROOT / "dist" / f"FourSwordsRecomp-{version}-windows-x64"
    shutil.rmtree(stage, ignore_errors=True)
    stage.mkdir(parents=True)
    shutil.copy2(exe, stage / "FourSwordsRecomp.exe")
    shutil.copy2(modkit_exe, stage / "FourSwordsModkit.exe")
    (ROOT / "dist").mkdir(parents=True, exist_ok=True)
    modkit_out = ROOT / "dist" / f"FourSwordsModkit-{version}-windows-x64.exe"
    shutil.copy2(modkit_exe, modkit_out)
    pdb = build_dir / "kq9e" / "FourSwordsRecomp.pdb"
    if pdb.exists() and args.with_pdb:
        shutil.copy2(pdb, stage / "FourSwordsRecomp.pdb")  # (alpha only: crash reports show source lines with it; excluded by default since beta)
    check_no_build_paths(stage)
    copy_llvm(llvm, "windows", stage)
    copy_fonts(stage)
    copy_licenses(build_dir, stage)
    (stage / "README.txt").write_text(README_TXT.format(
        version=version,
        start="Extract this folder somewhere you can write to (not Program Files) and run FourSwordsRecomp.exe.",
        extra="\nThe program is not signed: Windows SmartScreen or your antivirus may warn about it the first time\n(choose More info, then Run anyway).\n",
        modkit=MODKIT_TXT), encoding="utf-8")
    if not (ROOT / "recomplauncher.json").is_file():
        sys.exit("recomplauncher.json is missing from the repo root")
    shutil.copy2(ROOT / "recomplauncher.json", stage / "recomplauncher.json")
    scan(stage)
    out = ROOT / "dist" / f"FourSwordsRecomp-{version}-windows-x64.zip"
    zip_dir(stage, out)
    print(f"\n{out} ({out.stat().st_size / 1e6:.1f} MB)")
    print(f"{modkit_out} ({modkit_out.stat().st_size / 1e6:.1f} MB)")


IMAGE = "kq9e-linux-build"

# The AppImage's desktop entry and launcher. AppRun resolves the mount point itself rather than trusting $APPDIR, so the
# AppDir also runs when it is extracted (--appimage-extract) or started through a symlink.
DESKTOP = """[Desktop Entry]
Type=Application
Name=FourSwordsRecomp
Comment=Four Swords Anniversary Edition, built from your own copy of the game
Exec=FourSwordsRecomp
Icon=FourSwordsRecomp
Categories=Game;
Terminal=false
"""
APPRUN = """#!/bin/sh
HERE="$(dirname "$(readlink -f "$0")")"
export APPDIR="${APPDIR:-$HERE}"
exec "$HERE/usr/bin/FourSwordsRecomp" "$@"
"""


def docker_prepare():
    name, digest, _inner = LLVM_ARCHIVES["linux"]
    run(["docker", "build", "-t", IMAGE, "-f", ROOT / "tools" / "docker" / "linux.Dockerfile",
         "--build-arg", f"LLVM_URL={LLVM_RELEASE}{name}", "--build-arg", f"LLVM_SHA256={digest}", ROOT / "tools" / "docker"])


def package_linux(args):
    """On the host: runs this script inside the build image. In the image (KQ9E_IN_DOCKER): builds and packages."""
    # --setup-only cannot verify a boot, and the app has no scripted exit or writable data-dir override.
    if args.smoke is not None:
        sys.exit("Linux --smoke is disabled: there is no verified boot test")
    version = resolve_version(args.version)
    if not os.environ.get("KQ9E_IN_DOCKER"):
        print("WARNING: Linux packaging is not boot-tested on this machine. One build (console UI by default), "
              "shipped as a portable tar.gz and an AppImage.", file=sys.stderr)
        docker_prepare()
        cmd = ["docker", "run", "--rm", "-v", f"{ROOT}:/src", "-v", f"{IMAGE}-cache:/build", IMAGE,
               "python3", "/src/tools/package.py", "linux", "--version", version]
        if args.no_build:
            cmd.append("--no-build")
        if args.allow_llvm_version:
            cmd.append("--allow-llvm-version")
        run(cmd)
        return

    build_dir = Path("/build/pkg-linux")  # (inside the container: a bind-mounted folder is slow)
    if not args.no_build:
        run(["git", "config", "--global", "--add", "safe.directory", "*"])
        # KQ9E_CONSOLE_UI_DEFAULT is ON in CMakeLists.txt already; passed explicitly so the package does not
        # change meaning if that default ever moves.
        run(["cmake", "--preset", "linux-release", "-S", "/src", "-B", build_dir,
             "-DKQ9E_PACKAGE=ON", "-DKQ9E_DEV_NET_SWITCHES=OFF", "-DKQ9E_ROM=",
             "-DKQ9E_CONSOLE_UI_DEFAULT=ON"], cwd="/src")
        run(["cmake", "--build", build_dir], cwd="/src")
        env = dict(os.environ, LIBGL_ALWAYS_SOFTWARE="1")
        run(["xvfb-run", "-a", "-s", "-screen 0 1280x720x24", "ctest", "--test-dir", build_dir, "--output-on-failure"], cwd="/src", env=env)
    check_net_switches(build_dir)
    exe = build_dir / "kq9e" / "FourSwordsRecomp"
    if not exe.exists():
        sys.exit(f"{exe} was not built")
    llvm = Path("/opt/llvm")
    check_llvm(llvm, "linux", args.allow_llvm_version)

    stage = ROOT / "dist" / f"FourSwordsRecomp-{version}-linux-x64"
    shutil.rmtree(stage, ignore_errors=True)
    stage.mkdir(parents=True)
    shutil.copy2(exe, stage / "FourSwordsRecomp")
    copy_fonts(stage)
    # The compiler: the binaries (clang-22 and lld, with their usual names as links), their shared libraries and clang's headers.
    tc = stage / "toolchain"
    (tc / "bin").mkdir(parents=True)
    (tc / "lib").mkdir()
    for real in ("clang-" + LLVM_MAJOR, "lld"):
        shutil.copy2(llvm / "bin" / real, tc / "bin" / real)
    os.symlink("clang-" + LLVM_MAJOR, tc / "bin" / "clang")
    os.symlink("lld", tc / "bin" / "ld.lld")
    for lib in sorted((llvm / "lib").glob("libLLVM*.so*")) + sorted((llvm / "lib").glob("libclang-cpp*.so*")):
        if lib.is_symlink():
            os.symlink(os.readlink(lib), tc / "lib" / lib.name)
        else:
            shutil.copy2(lib, tc / "lib" / lib.name)
    clang_out = subprocess.run([str(llvm / "bin" / "clang"), "-print-resource-dir"], capture_output=True, text=True)
    inc = Path(clang_out.stdout.strip()) / "include"
    if not inc.is_dir():
        sys.exit(f"{inc} is missing (clang's own headers)")
    shutil.copytree(inc, tc / "lib" / "clang" / inc.parent.name / "include")
    # lld also needs libxml2 (and its libicu and liblzma), which distributions do not all have under that name (Arch has
    # libxml2.so.16): they come along, with a run path of their own, because a run path is not passed on to the libraries
    # a library needs.
    needed = ("libxml2.so.2", "libicuuc.so.70", "libicudata.so.70", "liblzma.so.5")
    ldd = subprocess.run(["ldd", str(tc / "bin" / "lld")], capture_output=True, text=True).stdout
    for soname in needed:
        src = next((Path(l.split("=>")[1].split()[0]) for l in ldd.splitlines() if l.strip().startswith(soname)), None)
        if src is None:
            sys.exit(f"lld does not load {soname} any more: update the list in package.py")
        shutil.copy2(src.resolve(), tc / "lib" / soname)
        if soname.startswith(("libxml2", "libicuuc")):
            run(["patchelf", "--set-rpath", "$ORIGIN", tc / "lib" / soname])
    # (the binaries find the libraries next to them through their $ORIGIN/../lib run path: checked below, that nothing is
    # missing and that the libraries above come from the package and not from the system)
    ldd_debug = subprocess.run([str(tc / "bin" / "lld"), "--version"], capture_output=True, text=True,
                               env=dict(os.environ, LD_DEBUG="libs")).stderr
    for soname in needed:
        if not any("calling init" in l and soname in l and "/toolchain/" in l for l in ldd_debug.splitlines()):
            sys.exit(f"lld does not take {soname} from the package:\n{ldd_debug}")
    for real in ("clang-" + LLVM_MAJOR, "lld"):
        ldd_out = subprocess.run(["ldd", str(tc / "bin" / real)], capture_output=True, text=True).stdout
        if "not found" in ldd_out:
            sys.exit(f"{real} needs a library that is not in the package:\n{ldd_out}")
    copy_licenses(build_dir, stage)
    (stage / "README_linux.txt").write_text(README_TXT.format(
        version=version,
        start="Extract this folder somewhere you can write to and run ./FourSwordsRecomp.",
        extra="\nIt starts in the controller-first console UI. For the windowed desktop interface, turn Console UI off\n"
              "in Preferences > General (or set console_ui = 0 in settings.ini, or run with KQ9E_CONSOLE_UI=0).\n"
              "\nThe same build also ships as a single-file .AppImage. Use this tar.gz to extract into a folder you\n"
              "keep; use the AppImage if you would rather have one file. An AppImage runs from a read-only mount,\n"
              "but it now stores the game, saves and settings in a per-user writable folder\n"
              "($XDG_DATA_HOME/FourSwordsRecomp, or ~/.local/share/FourSwordsRecomp) automatically, so no --data\n"
              "flag is needed. Override it with --data <dir> if you want a different location.\n"
              "(RecompLauncher passes that folder itself.)\n",
        modkit=""), encoding="utf-8")
    if not (ROOT / "recomplauncher.json").is_file():
        sys.exit("recomplauncher.json is missing from the repo root")
    shutil.copy2(ROOT / "recomplauncher.json", stage / "recomplauncher.json")
    scan(stage)
    out = ROOT / "dist" / f"FourSwordsRecomp-{version}-linux-x64.tar.gz"
    targz_dir(stage, out)
    print(f"\n{out} ({out.stat().st_size / 1e6:.1f} MB)")
    appimage = build_appimage(stage, version)
    print(f"\n{appimage} ({appimage.stat().st_size / 1e6:.1f} MB)")


def build_appimage(stage: Path, version: str) -> Path:
    """The same staged build as an AppImage: the program with fonts/ and toolchain/ beside it in usr/bin (it finds
    them from SDL_GetBasePath()), the licences in usr/share/doc/kq9e, and the desktop entry, icon, AppRun and
    recomplauncher.json (which the launcher reads out of the payload) at the AppDir root."""
    appdir = Path("/build") / "AppDir"
    shutil.rmtree(appdir, ignore_errors=True)
    bin_dir = appdir / "usr" / "bin"
    bin_dir.mkdir(parents=True)
    shutil.copy2(stage / "FourSwordsRecomp", bin_dir / "FourSwordsRecomp")
    for sub in ("fonts", "toolchain"):
        shutil.copytree(stage / sub, bin_dir / sub, symlinks=True)
    docs = appdir / "usr" / "share" / "doc" / "kq9e"
    docs.mkdir(parents=True)
    shutil.copytree(stage / "licenses", docs / "licenses")
    for name in ("LICENSE", "NOTICE.md", "README_linux.txt"):
        shutil.copy2(stage / name, docs / name)
    (appdir / "FourSwordsRecomp.desktop").write_text(DESKTOP, encoding="utf-8")
    icon = ROOT / "kq9e" / "res" / "icon256.png"
    if not icon.is_file():
        sys.exit(f"the AppImage icon is missing: {icon}")
    icon_dir = appdir / "usr" / "share" / "icons" / "hicolor" / "256x256" / "apps"
    icon_dir.mkdir(parents=True)
    shutil.copy2(icon, icon_dir / "FourSwordsRecomp.png")
    shutil.copy2(icon, appdir / "FourSwordsRecomp.png")  # (the AppDir root copy appimagetool looks for)
    shutil.copy2(icon, appdir / ".DirIcon")
    apprun = appdir / "AppRun"
    apprun.write_text(APPRUN, encoding="utf-8")
    apprun.chmod(0o755)
    shutil.copy2(ROOT / "recomplauncher.json", appdir / "recomplauncher.json")
    scan(appdir)
    out = ROOT / "dist" / f"FourSwordsRecomp-{version}-linux-x64.AppImage"
    out.parent.mkdir(parents=True, exist_ok=True)
    if out.exists():
        out.unlink()
    run(["/opt/appimagetool", "--appimage-extract-and-run", "--no-appstream", "--runtime-file", "/opt/runtime-x86_64",
         appdir, out], env=dict(os.environ, ARCH="x86_64"))
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("target", choices=["windows", "linux"])
    ap.add_argument("--version", help="development package label on untagged builds only (default: VERSION)")
    ap.add_argument("--llvm-dir", help=f"an installed LLVM {LLVM_VERSION} to take the compiler from (default: download it)")
    ap.add_argument("--no-build", action="store_true", help="package the last build in build/pkg-<target>")
    ap.add_argument("--smoke", metavar="ROM", help="disabled: no verified Linux boot test")
    ap.add_argument("--allow-llvm-version", action="store_true", help="package with an LLVM of a version other than the pinned one (no reproducibility)")
    ap.add_argument("--with-pdb", action="store_true", help="include FourSwordsRecomp.pdb in the package (default: excluded)")
    ap.add_argument("--variant", choices=["desktop", "handheld"],
                    help="accepted and ignored: Linux is one build again (console UI by default), shipped as a tar.gz and an AppImage")
    args = ap.parse_args()
    if args.variant is not None:
        print(f"note: --variant {args.variant} is ignored; Linux is one build (console UI by default), "
              "shipped as a tar.gz and an AppImage", file=sys.stderr)
    if args.target == "windows":
        if platform.system() != "Windows":
            sys.exit("the Windows package is built on Windows")
        package_windows(args)
    else:
        package_linux(args)


if __name__ == "__main__":
    main()
