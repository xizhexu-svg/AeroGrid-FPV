#!/usr/bin/env python3
"""Create a macOS source zip that can be built into FPV-QuadRX.app on a Mac."""
from __future__ import annotations

import os
import stat
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "dist" / "AeroGrid-FPV-macOS-src.zip"

SKIP_DIR_NAMES = {
    ".git",
    "build",
    "build-macos",
    "dist",
    "__pycache__",
    ".ninja_deps",
    ".ninja_log",
}
SKIP_SUFFIXES = {".exe", ".dll", ".lib", ".pdb", ".obj", ".o", ".ilk", ".exp"}
SKIP_FILE_NAMES = {".ninja_deps", ".ninja_log", "quad_config.ini", ".git"}
EXEC_SUFFIXES = {".sh", ".py", ".command"}


def should_skip_dir(path: Path) -> bool:
    return path.name in SKIP_DIR_NAMES


def should_skip_file(path: Path) -> bool:
    if path.name in SKIP_FILE_NAMES:
        return True
    if path.suffix.lower() in SKIP_SUFFIXES:
        return True
    return False


def add_file(zf: zipfile.ZipFile, path: Path) -> None:
    rel = path.relative_to(ROOT).as_posix()
    arc = f"AeroGrid-FPV-macOS-src/{rel}"
    info = zipfile.ZipInfo.from_file(path, arc)
    mode = path.stat().st_mode
    if path.suffix.lower() in EXEC_SUFFIXES or path.name.endswith(".sh"):
        mode |= stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH
    info.external_attr = (mode & 0xFFFF) << 16
    with path.open("rb") as fh:
        zf.writestr(info, fh.read(), compress_type=zipfile.ZIP_DEFLATED)


def main() -> int:
    OUT.parent.mkdir(parents=True, exist_ok=True)
    if OUT.exists():
        OUT.unlink()
    count = 0
    with zipfile.ZipFile(OUT, "w") as zf:
        for dirpath, dirnames, filenames in os.walk(ROOT):
            current = Path(dirpath)
            dirnames[:] = [d for d in dirnames if not should_skip_dir(current / d)]
            if current == ROOT / "deps":
                dirnames[:] = [d for d in dirnames if d in {"stb", "zlib"}]
            for name in filenames:
                path = current / name
                if should_skip_file(path):
                    continue
                add_file(zf, path)
                count += 1
    print(f"Wrote {OUT} ({count} files, {OUT.stat().st_size} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
