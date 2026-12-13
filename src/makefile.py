#!/usr/bin/env python3
"""Build, test, and install the native GnuChan Desktop Xlib panel."""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCE = Path(__file__).resolve().parent / "gnuchan_desktop_panel.c"
BUILD_DIR = ROOT / "build"
PROGRAM = BUILD_DIR / "GnuChanDesktop"
VERSION = "1.1"


def run(command: list[str], *, cwd: Path = ROOT) -> None:
    try:
        subprocess.run(command, cwd=cwd, check=True)
    except FileNotFoundError as exc:
        raise RuntimeError(f"Required command not found: {command[0]}") from exc
    except subprocess.CalledProcessError as exc:
        raise RuntimeError(f"Command failed with exit status {exc.returncode}: {command[0]}") from exc


def build() -> None:
    compiler = os.environ.get("CC", "cc")
    if not shutil.which(compiler):
        raise RuntimeError(f"C compiler not found: {compiler}")
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    flags = os.environ.get("CFLAGS", "-O2").split()
    lang_source = Path(__file__).resolve().parent / "gnuchan_lang.c"
    run([
        compiler, *flags, "-std=c11", "-Wall", "-Wextra", "-Wpedantic",
        "-Wformat=2", "-o", str(PROGRAM), str(SOURCE), str(lang_source), "-lX11",
    ])
    print(f"Built {PROGRAM}")


def test() -> None:
    build()
    run([str(PROGRAM), "--version"])
    test_program = BUILD_DIR / "test_core"
    compiler = os.environ.get("CC", "cc")
    flags = os.environ.get("CFLAGS", "-O2").split()
    run([
        compiler, *flags, "-std=c11", "-Wall", "-Wextra", "-Wpedantic",
        "-Wformat=2", "-o", str(test_program),
        str(ROOT / "tests" / "test_core.c"),
        str(Path(__file__).resolve().parent / "gnuchan_lang.c"), "-lX11",
    ])
    run([str(test_program)])
    run(["sh", "tests/test_panel.sh", str(PROGRAM)])
    print("C/X11 tests passed.")


def install() -> None:
    build()
    prefix = Path(os.environ.get("PREFIX", "/usr/local"))
    destdir = Path(os.environ.get("DESTDIR", "/"))
    bin_dir = destdir / prefix.relative_to("/") / "bin"
    app_dir_env = Path(os.environ.get("APP_DIR", "/usr/share/applications"))
    app_dir = destdir / app_dir_env.relative_to("/")
    permission_check = bin_dir
    while not permission_check.exists() and permission_check != permission_check.parent:
        permission_check = permission_check.parent
    if not os.access(permission_check, os.W_OK):
        raise RuntimeError(
            f"Cannot install to {bin_dir}; rerun as root (for example: "
            "sudo python3 src/makefile.py install)."
        )
    bin_dir.mkdir(parents=True, exist_ok=True)
    app_dir.mkdir(parents=True, exist_ok=True)
    installed_program = bin_dir / "GnuChanDesktop"
    shutil.copy2(PROGRAM, installed_program)
    installed_program.chmod(0o755)
    desktop = (ROOT / "gnuchan-desktop-panel.desktop").read_text(
        encoding="utf-8"
    )
    executable = str(prefix / "bin" / "GnuChanDesktop")
    desktop = desktop.replace("/usr/local/bin/GnuChanDesktop", executable)
    (app_dir / "gnuchan-desktop-panel.desktop").write_text(
        desktop, encoding="utf-8"
    )
    print(f"Installed GnuChan Desktop to {installed_program}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "action", nargs="?", choices=("install", "build", "test"),
        default="install",
        help="default: install; build compiles, test compiles and validates",
    )
    args = parser.parse_args()
    try:
        if args.action == "build":
            build()
        elif args.action == "test":
            test()
        else:
            install()
    except (RuntimeError, OSError) as exc:
        print(f"GnuChan Desktop: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
