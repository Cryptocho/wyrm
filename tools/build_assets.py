#!/usr/bin/env python3
"""Build the Sun Archive GLBs from source in a clean Blender 4.5 process.

The launcher needs only Python's standard library. Paths are relative to the
repository root. To edit one dial in place for a live reload, use
--component meridian --tick-width 0.036; omit --tick-width to restore it.
"""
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
    parser.add_argument("--blender", default="blender", help="Blender 4.5 executable (also looks for blender-4.5)")
    parser.add_argument("--output", required=True, type=Path, help="directory for component.glb and component.json")
    parser.add_argument("--component", choices=COMPONENTS, help="rebuild only this component (default: all)")
    parser.add_argument("--tick-width", type=float,
                        help="meridian tick width in metres, 0.010 to 0.045 (default: 0.023)")
    args = parser.parse_args()
    if args.tick_width is None:
        args.tick_width = 0.023
    elif args.component not in (None, "meridian"):
        parser.error("--tick-width only applies to meridian")
    if not 0.010 <= args.tick_width <= 0.045:
        parser.error("--tick-width must be between 0.010 and 0.045 metres")
    blender = shutil.which(args.blender)
    if not blender and args.blender == "blender":
        blender = shutil.which("blender-4.5")
    if not blender:
        parser.error(f"--blender {args.blender}: executable not found (requires Blender 4.5)")

    output = (ROOT / args.output).resolve()
    names = (args.component,) if args.component else COMPONENTS
    try:
        output.mkdir(parents=True, exist_ok=True)
        # Never write a partially exported file underneath a running viewer.
        with tempfile.TemporaryDirectory(prefix=".wyrm-", dir=output) as temp:
            stage = Path(temp)
            env = os.environ.copy()
            for key in ("DISPLAY", "WAYLAND_DISPLAY", "WAYLAND_SOCKET", "XDG_RUNTIME_DIR", "PYTHONPATH", "PYTHONHOME"):
                env.pop(key, None)
            for key in ("CONFIG", "SCRIPTS", "EXTENSIONS", "DATAFILES"):
                env["BLENDER_USER_" + key] = str(stage / key)
            # Parallel tangent reduction can straddle Blender's glTF rounding
            # boundary on smooth cloth. Keep this offline build single-threaded.
            env.update(PYTHONHASHSEED="0", OMP_NUM_THREADS="1", OPENBLAS_NUM_THREADS="1")
            cmd = [Path(blender).absolute(), "--background", "--factory-startup", "--disable-autoexec",
                   "--threads", "1",
                   "--python-exit-code", "1", "--python", ROOT / "tools/blender/export.py", "--",
                   stage, str(args.tick_width), *names]
            result = subprocess.run(cmd, cwd=ROOT, env=env)
            if result.returncode:
                parser.error(f"Blender failed building {', '.join(names)} (exit {result.returncode})")
            files = [f"{name}.{ext}" for name in names for ext in ("glb", "json")]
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
