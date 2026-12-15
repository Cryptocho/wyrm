#!/usr/bin/env python3
"""Export the complete Sun Archive asset set from Blender in a clean process."""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
COMPONENTS = ("meridian", "orbits", "shrine", "arcade", "dressing")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("--blender", default="blender", help="Blender executable (default: blender on PATH)")
    parser.add_argument("--output", required=True, type=Path, help="directory for the exported GLB files")
    args = parser.parse_args()
    blender = shutil.which(str(args.blender))
    if not blender:
        parser.error(f"Blender executable not found: {args.blender!r} (install Blender or pass --blender PATH)")

    output = (ROOT / args.output).resolve()
    try:
        output.mkdir(parents=True, exist_ok=True)
        # Stage a complete export before replacing files in the output directory.
        with tempfile.TemporaryDirectory(prefix=".wyrm-", dir=output) as temp:
            stage = Path(temp)
            env = os.environ.copy()
            for key in ("DISPLAY", "WAYLAND_DISPLAY", "WAYLAND_SOCKET", "XDG_RUNTIME_DIR", "PYTHONPATH", "PYTHONHOME"):
                env.pop(key, None)
            for key in ("CONFIG", "SCRIPTS", "EXTENSIONS", "DATAFILES"):
                env["BLENDER_USER_" + key] = str(stage / key)
            env.update(PYTHONHASHSEED="0", OMP_NUM_THREADS="1", OPENBLAS_NUM_THREADS="1")
            command = [Path(blender).absolute(), "--background", "--factory-startup", "--disable-autoexec",
                       "--threads", "1", "--python-exit-code", "1",
                       "--python", ROOT / "tools/blender/export.py", "--", stage]
            result = subprocess.run(command, cwd=ROOT, env=env)
            if result.returncode:
                parser.error(f"Blender failed exporting the Sun Archive (exit {result.returncode})")
            files = [f"{name}.glb" for name in COMPONENTS]
            for filename in files:
                if not (stage / filename).is_file():
                    parser.error(f"Blender did not produce {filename}")
            for filename in files:
                (stage / filename).replace(output / filename)
        print(f"Sun Archive: {', '.join(files)} -> {output}")
    except OSError as error:
        parser.error(str(error))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
