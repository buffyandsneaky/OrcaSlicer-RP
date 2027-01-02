"""Offline packaged CLI regression. Supply a valid plate and a project rejected after export.

Usage: python check_cli_output.py executable good.3mf rejected.3mf fresh-work-dir
The caller may supply additional CLI options after these four arguments.
"""
import ctypes
import hashlib
from pathlib import Path
import subprocess
import sys


def check(executable, valid, rejected, folder, *options):
    out = Path(folder).resolve()
    out.mkdir(parents=True, exist_ok=False)
    final = out / "plate_1.gcode"

    def run(project, label):
        data = out / label
        data.mkdir()
        args = [Path(executable).resolve(), "--datadir", data, "--outputdir", out, "--slice", "1",
                *options, Path(project).resolve()]
        with (out / (label + ".log")).open("wb") as log:
            rc = subprocess.run(args, cwd=out, stdout=log, stderr=subprocess.STDOUT,
                                creationflags=getattr(subprocess, "BELOW_NORMAL_PRIORITY_CLASS", 0)).returncode
        return ctypes.c_int32(rc).value

    def digest():
        with final.open("rb") as stream:
            return hashlib.file_digest(stream, "sha256").hexdigest()

    if run(valid, "good") or not final.stat().st_size or list(out.glob("*.unvalidated")):
        raise AssertionError("A valid slice must publish just the finished G-code")
    previous = digest()
    rc = run(rejected, "rejected")
    pending = list(out.glob("plate_1.gcode.*.unvalidated"))
    if rc == 0 or len(pending) != 1 or not pending[0].stat().st_size:
        raise AssertionError(f"Expected a post-export rejection, got {rc} and {pending}")
    if digest() != previous or list(out.glob("*.gcode")) != [final]:
        raise AssertionError("Failed slice replaced or added a printable file")
    print(f"Prior output preserved. Rejection {rc}. Diagnostic {pending[0].name}")


if __name__ == "__main__":
    check(*sys.argv[1:])
