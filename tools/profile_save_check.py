#!/usr/bin/env python3
"""Checks the career save's recovery (`3DS Files/source/profile_save.c`).

tools/src/profile_save_test.c makes a profile in a temporary folder, damages its save as a
power loss would, and checks that it loads from the mirror and that the next save repairs it.

    python tools/profile_save_check.py [-v]
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import hostbuild                        # noqa: E402

SOURCES = ["tools/src/profile_save_test.c", "3DS Files/source/profile_save.c"]
SHIM = hostbuild.ROOT / "tools" / "src" / "shim" / "3ds.h"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-v", action="store_true", help="the game's log lines too")
    args = ap.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        # Copied, as hostbuild's flags cannot hold a path with spaces.
        shutil.copy(SHIM, tmp)
        flags = ["-O2", "-std=gnu11", "-Wall", "-Wno-format-truncation",
                 "-I", Path(tmp).as_posix()]
        exe = hostbuild.build(tmp, SOURCES, name="profile_save_test", flags=flags)
        work = Path(tmp) / "work"
        (work / "save").mkdir(parents=True)
        r = subprocess.run([str(exe)], cwd=work, capture_output=True, text=True)
    lines = r.stdout.splitlines()
    for ln in lines:
        if args.v or not ln.startswith("    "):
            print(ln)
    sys.exit(1 if r.returncode or "faults 0" not in lines else 0)


if __name__ == "__main__":
    main()
