#!/usr/bin/env python3
"""Smoke test for the shipped Four Swords Recomp front end (FourSwordsRecomp.exe).

What it checks
--------------
* The program starts, loads its embedded assets and completes SDL3 + ImGui
  initialisation (a renderer is created and reported on stderr) without crashing.
* It does this with SDL's *dummy* video and audio drivers, so no display and no
  sound hardware are required.

What it does NOT check
----------------------
* Gameplay, rendering correctness, input, netplay, mods applied to a real ROM,
  or anything that needs a ROM or a real display. This checks start-up
  initialization only: reaching/using the "no ROM" setup screen is *not*
  verified (it is interactive). Those are out of scope for an honest smoke
  test of the front end.

How it works
------------
The front end has no headless mode and no ``--help``: with no game files it opens
an SDL window and waits for a ROM; this test only verifies that start-up
initialization completed (it does not reach or exercise the setup screen). We
therefore launch it under ``SDL_VIDEO_DRIVER=dummy`` / ``SDL_AUDIODRIVER=dummy``,
poll stderr for the ``renderer: <name>`` line that ``app.cpp`` emits once the
renderer exists (with a deadline), then terminate it and verify that it also
wrote its startup line to ``logs/log-<pid>.log`` and created ``settings.ini``.

Usage
-----
    python tools/ui_smoke.py [path/to/FourSwordsRecomp.exe]

The binary path may also be supplied through the ``KQ9E_UI_BINARY`` environment
variable. When neither is given, the script looks for the binary in the default
build location relative to this repository.
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

STARTUP_RE = re.compile(r"Four Swords Recomp \S+ started")
RENDERER_MARKER = "renderer:"  # emitted by app.cpp after SDL_CreateRenderer
DEADLINE_SECONDS = 10.0
POLL_INTERVAL = 0.25


def find_binary(arg):
    if arg:
        return Path(arg)
    env = os.environ.get("KQ9E_UI_BINARY")
    if env:
        return Path(env)
    # Default: <repo>/build/release/kq9e/FourSwordsRecomp.exe
    repo = Path(__file__).resolve().parent.parent
    return repo / "build" / "release" / "kq9e" / "FourSwordsRecomp.exe"


def read_text(path):
    try:
        return path.read_text(errors="replace")
    except OSError:
        return ""


def main():
    binary = find_binary(sys.argv[1] if len(sys.argv) > 1 else None)
    if not binary.is_file():
        print(f"ui_smoke: binary not found: {binary}", file=sys.stderr)
        return 2

    # Work in a clean copy so we never disturb a real build/installation and so
    # the "no ROM" setup path is taken (no game/ directory).
    with tempfile.TemporaryDirectory(prefix="kq9e-ui-smoke-") as td:
        work = Path(td)
        dst = work / binary.name
        shutil.copy2(binary, dst)

        # Copy sibling DLLs (e.g. kq9e_game.dll) to keep the layout honest.
        for sibling in binary.parent.iterdir():
            if sibling.is_file() and sibling.name.lower().endswith(".dll"):
                shutil.copy2(sibling, work / sibling.name)

        env = dict(os.environ)
        env["SDL_VIDEO_DRIVER"] = "dummy"
        env["SDL_AUDIODRIVER"] = "dummy"
        # SDL3 also honours this spelling on some builds.
        env["SDL_VIDEODRIVER"] = "dummy"

        def find_log():
            # Logs now live in the logs/ subfolder beside the exe (logs/log-<pid>.log);
            # keep the old root glob as a fallback for older builds.
            cands = list((work / "logs").glob("log*.log")) + list((work / "logs").glob("log*.txt")) + list(work.glob("log*.log")) + list(work.glob("log*.txt"))
            if not cands:
                return work / "log.txt"
            return max(cands, key=lambda p: p.stat().st_mtime)
        err_path = work / "stderr.txt"

        proc = None
        renderer_seen = False
        early_exit_code = None
        try:
            with open(err_path, "wb") as errf:
                proc = subprocess.Popen(
                    [str(dst), "--mods-dir", str(work / "mods")],
                    cwd=str(work),
                    stdout=subprocess.DEVNULL,
                    stderr=errf,
                    env=env,
                )

                deadline = time.monotonic() + DEADLINE_SECONDS
                while time.monotonic() < deadline:
                    if proc.poll() is not None:
                        early_exit_code = proc.returncode
                        break
                    if RENDERER_MARKER in read_text(err_path):
                        renderer_seen = True
                        break
                    time.sleep(POLL_INTERVAL)

                if early_exit_code is not None:
                    print(f"ui_smoke: process exited early with code {early_exit_code}",
                          file=sys.stderr)
                    log_diag = read_text(find_log())
                    if log_diag:
                        print("--- log.txt ---", file=sys.stderr)
                        print(log_diag, file=sys.stderr)
                    diag = read_text(err_path)
                    if diag:
                        print("--- stderr ---", file=sys.stderr)
                        print(diag, file=sys.stderr)
                    return 1

                if not renderer_seen:
                    # Still alive but never reported a renderer -> init hung.
                    print("ui_smoke: renderer line not seen within deadline",
                          file=sys.stderr)
                    print("--- stderr ---", file=sys.stderr)
                    print(read_text(err_path), file=sys.stderr)
                    return 1

                # Terminate. On Windows this is TerminateProcess, not a clean
                # shutdown, but the smoke test only needs the process gone.
                proc.terminate()
                try:
                    proc.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
        finally:
            # Guarantee no child survives on any path (exception, KeyboardInterrupt,
            # early return). A lingering GUI process would also block the
            # TemporaryDirectory cleanup on Windows.
            if proc is not None and proc.poll() is None:
                proc.kill()
                try:
                    proc.wait(timeout=5)
                except Exception:
                    pass

        # Verify it actually started up rather than just hanging in SDL_Init.
        log_text = read_text(find_log())
        if not STARTUP_RE.search(log_text):
            print("ui_smoke: startup line not found in log-*.txt", file=sys.stderr)
            print("--- log-*.txt ---", file=sys.stderr)
            print(log_text, file=sys.stderr)
            print("--- stderr ---", file=sys.stderr)
            print(read_text(err_path), file=sys.stderr)
            return 1

        settings_path = work / "settings.ini"
        if not settings_path.is_file():
            print("ui_smoke: settings.ini was not created", file=sys.stderr)
            return 1

        print("ui_smoke: PASS (front end started, SDL/ImGui init completed, no crash)")
        return 0


if __name__ == "__main__":
    sys.exit(main())
