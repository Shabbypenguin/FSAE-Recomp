#!/usr/bin/env python3
"""Guard: third_party/melonds-local.patch must round-trip against the vendored melonDS tree.

The patch is relative to baseline commit 48afbe4 (vendored melonDS snapshot).
It must reverse-apply cleanly against the current third_party/melonDS sources.
Run from the repo root, or pass --repo-root.
"""
import argparse
import subprocess
import sys
from pathlib import Path


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo-root", default=Path(__file__).resolve().parents[1])
    args = ap.parse_args()
    root = Path(args.repo_root)
    patch = root / "third_party" / "melonds-local.patch"
    if not patch.exists():
        print(f"FAIL: missing {patch}", file=sys.stderr)
        return 2

    lines = patch.read_text(encoding="utf-8", errors="replace").splitlines()

    # consistent path convention: every ---/+++ line uses a/third_party/melonDS/ or b/...
    bad = []
    for i, line in enumerate(lines, 1):
        if line.startswith("--- ") or line.startswith("+++ "):
            path = line[4:].split("\t")[0].strip()
            if path != "/dev/null" and not (
                path.startswith("a/third_party/melonDS/") or path.startswith("b/third_party/melonDS/")
            ):
                bad.append(f"  line {i}: {line}")
        elif line.startswith("diff --git "):
            parts = line.split()
            if len(parts) == 4 and not (
                parts[2].startswith("a/third_party/melonDS/") and parts[3].startswith("b/third_party/melonDS/")
            ):
                bad.append(f"  line {i}: {line}")
    if bad:
        print("FAIL: melonds-local.patch has inconsistent path prefixes:", file=sys.stderr)
        print("\n".join(bad[:20]), file=sys.stderr)
        return 1

    # Round-trip check against the vendored tree (baseline 48afbe4 -> current).
    # Note: this proves the patch reverse-applies cleanly (no drift from third_party/melonDS),
    # NOT that the patch is functionally complete or covers every upstream change.
    cmd = ["git", "apply", "--unidiff-zero", "--reverse", "--check", "-p1", "third_party/melonds-local.patch"]
    r = subprocess.run(cmd, cwd=root, capture_output=True, text=True)
    if r.returncode != 0:
        print("FAIL: melonds-local.patch does not reverse-apply cleanly (drifted from vendored tree).", file=sys.stderr)
        print("  command: " + " ".join(cmd), file=sys.stderr)
        if r.stdout.strip():
            print(r.stdout.strip(), file=sys.stderr)
        if r.stderr.strip():
            print(r.stderr.strip(), file=sys.stderr)
        return 1

    n = sum(1 for l in lines if l.startswith("diff --git "))
    print(f"ok: melonds-local.patch reverse-applies cleanly ({n} files, base 48afbe4; applicability only, not completeness)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
