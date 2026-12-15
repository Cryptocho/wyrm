#!/usr/bin/env python3
"""Unofficial, reproducible Sun Archive image probe; never edits formal evidence."""
from __future__ import annotations
import argparse, hashlib, json, os, re, shlex, subprocess, sys
from pathlib import Path
try:
    import numpy as np
    from PIL import Image, ImageDraw
except ImportError as exc:
    raise SystemExit("NumPy and Pillow are required; run with build/venv/bin/python") from exc

ROOT = Path(__file__).resolve().parents[1]
SHOTS = ROOT / "examples/archive/shots.json"
VIEWS = [(n, n, 0) for n in ("hero", "detail", "ground", "reverse")] + [(f"path-{f}", "path", f) for f in (360, 479)]
STATIC = ("hero", "detail", "ground", "reverse")
ICDS = {"radeon": Path("/usr/share/vulkan/icd.d/radeon_icd.x86_64.json"), "lvp": Path("/usr/share/vulkan/icd.d/lvp_icd.x86_64.json")}
# Fixed source-pixel ROIs; saved crops are direct 1:1 copies.
ROIS = {"detail_rim": ("detail", (300, 80, 980, 680)), "ground_lamp": ("ground", (300, 260, 980, 720)),
        "core": ("detail", (450, 170, 830, 550))}
RESERVED = {"--headless", "--scene", "--shots", "--camera", "--frame", "--frames", "--width", "--height",
            "--screenshot", "--metadata", "--assets", "--component", "--validation", "--no-validation"}

def parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--program", required=True, type=Path, help="current Wyrm 3D executable")
    ap.add_argument("--output", required=True, type=Path, help="new, write-once probe directory")
    ap.add_argument("--assets", type=Path, help="optional native --assets directory")
    ap.add_argument("--reference", type=Path, help="prior capture directory, stage directory, or A/captures")
    ap.add_argument("--validation", action="store_true", help="require Vulkan validation layer")
    ap.add_argument("--cross-icd", action="store_true", help="twice capture each static view on Radeon and lavapipe")
    ap.add_argument("--extra", action="append", default=[], metavar="ARGS", help="native args, shell-quoted as one string (repeatable)")
    ap.add_argument("--shots", type=Path, default=SHOTS, help="shot manifest")
    return ap

def read_image(path: Path) -> np.ndarray:
    with Image.open(path) as image:
        return np.asarray(image.convert("RGB"), dtype=np.uint8).copy()

def luminance_report(path: Path) -> dict:
    rgb = read_image(path).astype(np.float32)
    lum = rgb @ np.array([0.2126, 0.7152, 0.0722], dtype=np.float32)
    pct = np.percentile(lum, [1, 5, 50, 95, 99])
    return {"luminance_p01_p05_p50_p95_p99": [round(float(x), 3) for x in pct],
            "clipped_fraction_rgb_ge_250": round(float(np.any(rgb >= 250, axis=2).mean()), 8),
            "dark_fraction_luminance_le_8": round(float((lum <= 8).mean()), 8)}

def diff_report(left: np.ndarray, right: np.ndarray) -> dict:
    if left.shape != right.shape:
        raise ValueError(f"image dimensions differ: {left.shape} vs {right.shape}")
    delta = np.abs(left.astype(np.int16) - right.astype(np.int16)).astype(np.uint8)
    return {"mae_rgb": round(float(delta.mean()), 6), "p99_abs_rgb": round(float(np.percentile(delta, 99)), 6),
            "max_abs_rgb": int(delta.max())}

def reference_root(path: Path) -> Path:
    path = path.resolve()
    return path / "captures" if (path / "captures").is_dir() else path
def roi_reports(images: dict[str, Path], out: Path) -> dict:
    reports = {}
    for label, (view, box) in ROIS.items():
        source = images.get(view)
        if source is None: continue
        with Image.open(source) as image:
            image.convert("RGB").crop(box).save(out / f"crop-{label}.png")
        reports[label] = {"view": view, "box_xyxy": list(box), "size": [box[2]-box[0], box[3]-box[1]], "file": f"crop-{label}.png"}
    return reports

def contact_sheet(images: dict[str, Path], ref: Path | None, out: Path) -> None:
    w, h, head = 1280, 720, 28
    rows = len(VIEWS) if ref else (len(VIEWS)+1)//2
    sheet = Image.new("RGB", (2*w, rows*(h+head)), (28, 30, 35))
    draw = ImageDraw.Draw(sheet)
    for i, (key, _, _) in enumerate(VIEWS):
        y = i*(h+head) if ref else (i//2)*(h+head)
        panels = [(0, ref/f"{key}.png", f"{key} — reference"), (1, images.get(key), f"{key} — current")] if ref else [(i%2, images.get(key), key)]
        for col, path, title in panels:
            x = col*w
            draw.text((x+8, y+7), title, fill="white")
            if path and path.is_file():
                with Image.open(path) as image: sheet.paste(image.convert("RGB"), (x, y+head))
    sheet.save(out / "contact-sheet.png")

def main() -> int:
    argv, trailing = sys.argv[1:], []
    if "--" in argv:
        split = argv.index("--"); trailing, argv = argv[split+1:], argv[:split]
    args = parser().parse_args(argv)
    program, shots = args.program.resolve(), args.shots.resolve()
    assets = args.assets.resolve() if args.assets else None
    output = args.output.absolute()
    if not program.is_file() or not os.access(program, os.X_OK): raise ValueError(f"program must be executable: {program}")
    if not shots.is_file(): raise ValueError(f"shot manifest not found: {shots}")
    if assets and not assets.is_dir(): raise ValueError(f"assets must be a directory: {assets}")
    if output.exists() or output.is_symlink(): raise ValueError(f"output must be fresh (does not exist): {output}")
    extra = [part for value in args.extra for part in shlex.split(value)] + trailing
    if any(token in RESERVED for token in extra): raise ValueError("extra args may not override fixed probe options")
    output.mkdir(parents=True)
    for name in ("captures", "metadata", "logs"): (output/name).mkdir()
    env0 = os.environ.copy()
    for key in ("DISPLAY", "WAYLAND_DISPLAY", "WAYLAND_SOCKET", "XDG_RUNTIME_DIR", "XDG_SESSION_TYPE"): env0.pop(key, None)
    env0["WYRM_SOURCE_CACHE_DIR"] = "/var/cache/distfiles"
    validation = args.validation or args.cross_icd
    base, runs, failures = {}, [], []

    def run(name: str, camera: str, frame: int, image: Path, metadata: Path, driver: str = "radeon") -> dict:
        env, icd = env0.copy(), ICDS[driver]
        if not icd.is_file(): raise ValueError(f"ICD manifest unavailable for {driver}: {icd}")
        env["VK_DRIVER_FILES"] = str(icd)
        command = [str(program), "--headless", "--scene", "3d", "--frames", "2", "--camera", camera,
                   "--frame", str(frame), "--shots", str(shots), "--width", "1280", "--height", "720",
                   "--screenshot", str(image), "--metadata", str(metadata)]
        if assets: command.extend(("--assets", str(assets)))
        if validation: command.append("--validation")
        command.extend(extra)
        try:
            proc = subprocess.run(command, cwd=ROOT, env=env, capture_output=True, text=True, errors="replace", timeout=180)
            rc, stdout, stderr = proc.returncode, proc.stdout, proc.stderr
        except subprocess.TimeoutExpired as exc:
            rc, stdout, stderr = 124, str(exc.stdout or ""), str(exc.stderr or "") + "\nTimed out after 180s.\n"
        log = output / "logs" / f"{name}.log"
        log.write_text("$ "+shlex.join(command)+"\n\n--- stdout ---\n"+stdout+"\n--- stderr ---\n"+stderr, encoding="utf-8")
        record = {"id": name, "driver": driver, "icd_manifest": str(icd), "icd_sha256": hashlib.sha256(icd.read_bytes()).hexdigest(),
                  "argv": command, "exit_code": rc, "validation_requested": validation,
                  "validation_activated": bool(validation and rc == 0), "log": str(log.relative_to(output)),
                  "vuid_hits": sorted(set(re.findall(r"VUID-[A-Za-z0-9_-]+", stdout+"\n"+stderr)))}
        runs.append(record)
        if rc or not image.is_file() or not metadata.is_file(): failures.append(f"{name}: exit={rc}, image={image.is_file()}, metadata={metadata.is_file()}")
        if args.cross_icd and not record["validation_activated"]: failures.append(f"{name}: Vulkan validation was not activated")
        if args.cross_icd and record["vuid_hits"]: failures.append(f"{name}: Vulkan validation reported {record['vuid_hits']}")
        return record

    for key, camera, frame in VIEWS:
        image, metadata = output/"captures"/f"{key}.png", output/"metadata"/f"{key}.json"
        run(key, camera, frame, image, metadata)
        if image.is_file(): base[key] = image
    ref = reference_root(args.reference) if args.reference else None
    brightness = {key: luminance_report(path) for key, path in base.items()}
    reference_diffs = {}
    if ref:
        for key, image in base.items():
            prior = ref/f"{key}.png"
            if prior.is_file(): reference_diffs[key] = diff_report(read_image(prior), read_image(image))
    roi_info = roi_reports(base, output)
    for label, (view, box) in ROIS.items():
        prior = ref/f"{view}.png" if ref else None
        if prior and prior.is_file() and view in base:
            with Image.open(prior) as old: a = np.asarray(old.convert("RGB").crop(box), dtype=np.uint8)
            with Image.open(base[view]) as new: b = np.asarray(new.convert("RGB").crop(box), dtype=np.uint8)
            reference_diffs.setdefault("rois", {})[label] = diff_report(a, b)
    contact_sheet(base, ref, output)
    cross = {}
    if args.cross_icd:
        for driver in ICDS:
            for view in STATIC:
                pair = []
                for repeat in (1, 2):
                    image, metadata = output/"cross-icd"/driver/f"{view}-{repeat}.png", output/"cross-icd"/driver/f"{view}-{repeat}.json"
                    image.parent.mkdir(parents=True, exist_ok=True)
                    run(f"cross-{driver}-{view}-{repeat}", view, 0, image, metadata, driver); pair.append(image)
                if all(path.is_file() for path in pair):
                    equal = pair[0].read_bytes() == pair[1].read_bytes()
                    cross.setdefault(driver, {})[view] = {"byte_equal": equal, "sha256": hashlib.sha256(pair[0].read_bytes()).hexdigest()}
                    if not equal: failures.append(f"{driver}/{view}: independent captures differ byte-for-byte")
        cross_device = {}
        for view in STATIC:
            a, b = output/"cross-icd"/"radeon"/f"{view}-1.png", output/"cross-icd"/"lvp"/f"{view}-1.png"
            if a.is_file() and b.is_file():
                left, right = read_image(a), read_image(b); result = diff_report(left, right); result["rois"] = {}
                for label, (roi_view, box) in ROIS.items():
                    if roi_view == view: result["rois"][label] = diff_report(left[box[1]:box[3],box[0]:box[2]], right[box[1]:box[3],box[0]:box[2]])
                cross_device[view] = result
        cross["radeon_vs_lvp"] = cross_device
    report = {"type": "unofficial_visual_probe", "program": str(program), "program_sha256": hashlib.sha256(program.read_bytes()).hexdigest(),
              "shots": str(shots), "assets": str(assets) if assets else None, "validation_requested": validation,
              "cross_icd": args.cross_icd, "views": [key for key, _, _ in VIEWS], "brightness": brightness,
              "reference": str(ref) if ref else None, "reference_differences": reference_diffs, "rois": roi_info,
              "cross_icd_results": cross, "runs": runs, "failures": failures,
              "interpretation": "Brightness and pixel differences identify luminance changes; no automatic aesthetic pass is claimed."}
    (output/"probe.json").write_text(json.dumps(report, indent=2, ensure_ascii=False, allow_nan=False)+"\n", encoding="utf-8")
    print(json.dumps({"output": str(output), "runs": len(runs), "failures": failures, "report": str(output/"probe.json")}, ensure_ascii=False))
    return 1 if failures else 0

if __name__ == "__main__":
    try: raise SystemExit(main())
    except (OSError, ValueError, subprocess.SubprocessError) as exc:
        print(f"visual_probe: {exc}", file=sys.stderr); raise SystemExit(2)
