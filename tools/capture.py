#!/usr/bin/env python3
"""Reproducible Sun Archive capture orchestrator; never builds or touches the desktop."""
from __future__ import annotations

import argparse
import json
import math
import os
import re
import sys
import subprocess
import traceback
from pathlib import Path
from typing import Any

from capture_support import (
    BASELINE_COMMIT, BUILD, ROOT, atomic_json, canonical_json, clean_child_environment,
    equipment_info, git_commit_exists, git_info, inspect_glb,
    parse_cmake_cache, png_dimensions, run_logged, sha256_bytes, sha256_file, sha256_tree,
    shader_hashes, utc_now,
)

SCHEMA_VERSION = 1
FINAL_CAMERAS = ("hero", "detail", "ground", "reverse")
PATH_FRAMES = (0, 120, 240, 360, 479)
DEBUG_VIEWS = ("linear", "normal", "roughness", "depth", "shadow", "ao", "bloom", "metallic", "albedo")
EFFECTS = ("ibl", "ao", "volume", "bloom", "aa")
OPTIONAL_EFFECTS = ("point-glow", "fog")
EFFECT_FIELDS = {"point-glow": "point_glow", "fog": "fog"}
COMPONENTS = ("meridian", "orbits", "shrine", "arcade", "dressing")
ASSET_STATS = ("nodes", "primitives", "triangles", "materials", "images")
RUNTIME_ENVIRONMENT = {
    "DISPLAY": None, "WAYLAND_DISPLAY": None, "WAYLAND_SOCKET": None, "XDG_RUNTIME_DIR": None,
    "XDG_SESSION_TYPE": None, "WYRM_SOURCE_CACHE_DIR": "/var/cache/distfiles",
    "VK_DRIVER_FILES": "/usr/share/vulkan/icd.d/radeon_icd.x86_64.json",
}


class CaptureError(RuntimeError):
    pass


def parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    ap.add_argument("--stage", required=True, choices=("A", "B", "C"))
    ap.add_argument("--output", required=True, type=Path, help="Evidence directory; formal runs use build/evidence/{A,B,C}")
    ap.add_argument("--shots", type=Path, default=Path("examples/archive/shots.json"))
    ap.add_argument("--executable", type=Path, help="Override the stage's canonical Wyrm binary")
    ap.add_argument("--assets", type=Path, help="C asset directory under build/; C requires all five components")
    ap.add_argument("--component", choices=COMPONENTS, help="Preview only this C component; omit to preview the full composition")
    ap.add_argument("--reload", action="append", type=Path, default=[],
                    help="Preview-only GLB path for same-process replacement of --component")
    ap.add_argument("--reload-snapshots", type=Path,
                    help="Preview-only empty directory for before/after frames for each reload")
    ap.add_argument("--baseline-commit", help=f"A baseline (defaults to frozen {BASELINE_COMMIT})")
    ap.add_argument("--preview", action="store_true", help="Write a one-shot or full capture preview under build/previews/")
    ap.add_argument("--camera", choices=(*FINAL_CAMERAS, "path"), help="Single camera; preview-only (omit for all formal views)")
    ap.add_argument("--frame", type=int, help="Single requested frame; preview-only")
    ap.add_argument("--width", type=int, help="Preview width")
    ap.add_argument("--height", type=int, help="Preview height")
    ap.add_argument("--resolution", help="Preview dimensions as WIDTHxHEIGHT")
    ap.add_argument("--debug", choices=("final", *DEBUG_VIEWS), help="Preview debug output; B/C only")
    ap.add_argument("--disable", action="append", choices=(*EFFECTS, *OPTIONAL_EFFECTS), default=[],
                    help="Preview effect toggle (repeatable); B/C only")
    ap.add_argument("--enable", action="append", choices=(*EFFECTS, *OPTIONAL_EFFECTS), default=[],
                    help="Preview effect toggle (repeatable); B/C only")
    ap.add_argument("--exposure", type=float, help="Preview exposure EV; B/C only")
    ap.add_argument("--dry-run", action="store_true", help="Print exact planned argv without creating evidence or launching Wyrm")
    return ap

def parse_resolution(arg: argparse.Namespace, shots: dict[str, Any], *, preview: bool) -> tuple[int, int]:
    configured = shots.get("resolution")
    if isinstance(configured, dict):
        base_w, base_h = configured.get("width"), configured.get("height")
    elif isinstance(configured, (list, tuple)) and len(configured) == 2:
        base_w, base_h = configured
    else:
        raise CaptureError("shots resolution must be {width,height} or [width,height]")
    if not all(isinstance(v, int) and not isinstance(v, bool) and v > 0 for v in (base_w, base_h)):
        raise CaptureError("shots resolution dimensions must be positive integers")
    if not preview and (arg.width is not None or arg.height is not None or arg.resolution):
        raise CaptureError("--width/--height/--resolution are preview-only; formal stages use the frozen shot sizes")
    width, height = base_w, base_h
    if arg.resolution:
        match = re.fullmatch(r"(\d+)x(\d+)", arg.resolution.lower())
        if not match:
            raise CaptureError("--resolution must use WIDTHxHEIGHT, for example 1280x720")
        width, height = map(int, match.groups())
    if arg.width is not None:
        width = arg.width
    if arg.height is not None:
        height = arg.height
    if width <= 0 or height <= 0:
        raise CaptureError("requested width and height must be positive")
    return width, height


def scene_inputs(shots: dict[str, Any]) -> dict[str, Any]:
    keys = ("scene", "resolution", "cameras", "path", "sky", "lighting")
    missing = [key for key in keys if key not in shots]
    if missing:
        raise CaptureError(f"shot manifest is missing required input keys: {', '.join(missing)}")
    return {key: shots[key] for key in keys}


def validate_shots(path: Path) -> tuple[dict[str, Any], str, dict[str, Any]]:
    if path.is_symlink() or not path.is_file():
        raise CaptureError(f"shot manifest must be a regular non-symlink file: {path}")
    raw = path.read_bytes()
    try:
        data = json.loads(raw)
    except (UnicodeDecodeError, json.JSONDecodeError) as exc:
        raise CaptureError(f"invalid JSON in shot manifest {path}: {exc}") from exc
    if not isinstance(data, dict) or data.get("schemaVersion") != 1:
        raise CaptureError("shot manifest must be an object with schemaVersion=1")
    if data.get("stage") != "A":
        raise CaptureError("versioned shot manifest must remain frozen at stage A")
    scene = data.get("scene")
    if not isinstance(scene, dict) or scene.get("geometry") != "procedural":
        raise CaptureError("shot manifest scene.geometry must identify the frozen procedural input")
    if scene.get("geometrySourceRevision") != BASELINE_COMMIT or scene.get("fixedStepHz") != 60:
        raise CaptureError("shot manifest must pin the A source revision and 60 Hz fixed step")
    if not isinstance(scene.get("seed"), int) or isinstance(scene.get("seed"), bool):
        raise CaptureError("shot manifest scene.seed must be an explicit integer")
    cameras = data.get("cameras")
    if not isinstance(cameras, dict):
        raise CaptureError("shot manifest cameras must be an object")
    missing_cameras = [name for name in FINAL_CAMERAS if name not in cameras]
    if missing_cameras:
        raise CaptureError(f"shot manifest is missing camera(s): {', '.join(missing_cameras)}")
    for name in FINAL_CAMERAS:
        camera = cameras[name]
        if not isinstance(camera, dict) or any(key not in camera for key in ("position", "target", "up", "fovDeg", "near", "far")):
            raise CaptureError(f"shot manifest camera {name} is missing pose/FOV/clip planes")
    hero = cameras["hero"]
    if hero["position"] != [3, 4.55, 11] or hero["target"] != [0, 2.64, 0] or hero["up"] != [0, 1, 0] or hero["fovDeg"] != 34:
        raise CaptureError("hero camera differs from the immutable SPEC §2.2 pose")
    path_spec = data.get("path")
    if not isinstance(path_spec, dict) or path_spec.get("frameCount") != 480 or path_spec.get("fps") != 60:
        raise CaptureError("shot manifest path must specify frameCount=480 and fps=60")
    keyframes = path_spec.get("keyframes")
    expected_path_frames = {0, 120, 240, 360, 479}
    if not isinstance(keyframes, list) or not expected_path_frames.issubset({item.get("frame") for item in keyframes if isinstance(item, dict)}):
        raise CaptureError("shot manifest path must define frames 0,120,240,360,479")
    if not isinstance(data.get("sky"), dict) or not isinstance(data.get("lighting"), dict):
        raise CaptureError("shot manifest sky and lighting must be explicit objects")
    inputs = scene_inputs(data)
    return data, sha256_bytes(raw), inputs


def no_symlink_components(path: Path) -> None:
    absolute = path.absolute()
    for parent in (*reversed(absolute.parents), absolute):
        if parent.exists() and parent.is_symlink():
            raise CaptureError(f"path contains a symbolic link; refusing an alias: {parent}")


def official_output_path(stage: str, output: Path, preview: bool) -> Path:
    output = output if output.is_absolute() else ROOT / output
    resolved = output.resolve(strict=False)
    if preview:
        try:
            resolved.relative_to((BUILD / "previews").resolve())
        except ValueError as exc:
            raise CaptureError("--preview output must be inside build/previews/") from exc
        if resolved == (BUILD / "previews").resolve():
            raise CaptureError("preview output must be a unique child directory below build/previews/")
    else:
        expected = (BUILD / "evidence" / stage).resolve()
        if resolved != expected:
            raise CaptureError(f"formal {stage} output is fixed and write-once: use {expected}; previews belong in build/previews/")
    no_symlink_components(output)
    if resolved.exists():
        raise CaptureError(f"refusing to overwrite existing output directory: {resolved}")
    return resolved


def expected_executable(stage: str) -> Path:
    build_dir = BUILD / ("archive-A" if stage == "A" else "archive-current")
    return build_dir / "wyrm_showcase_3d"


def resolve_executable(stage: str, requested: Path | None) -> Path:
    candidate = requested if requested is not None else expected_executable(stage)
    if not candidate.is_absolute():
        candidate = ROOT / candidate
    binary = candidate.resolve()
    if not binary.is_file() or not os.access(binary, os.X_OK):
        raise CaptureError(f"stage {stage} executable is missing or not executable: {binary}; build the canonical archive first")
    return binary


def validate_args(args: argparse.Namespace) -> None:
    if args.stage == "A":
        if args.baseline_commit is None:
            args.baseline_commit = BASELINE_COMMIT
        if not args.baseline_commit:
            raise CaptureError("--baseline-commit cannot be empty")
        if args.assets:
            raise CaptureError("A is the immutable procedural baseline; --assets is forbidden")
        if args.debug is not None or args.disable or args.enable or args.exposure is not None:
            raise CaptureError("A does not expose debug/effect/exposure switches")
    elif args.baseline_commit:
        raise CaptureError("--baseline-commit is only valid for stage A")
    if args.stage == "C":
        if args.assets is None:
            raise CaptureError("stage C requires --assets DIR")
        if not args.preview and args.component is not None:
            raise CaptureError("--component is preview-only; formal stage C loads all five component assets")
    elif args.assets is not None or args.component is not None:
        raise CaptureError("--assets and --component are only valid for stage C")
    if args.stage != "C" and (args.reload or args.reload_snapshots is not None):
        raise CaptureError("--reload and --reload-snapshots are only valid for a C component preview")
    if args.reload and not args.preview:
        raise CaptureError("--reload is only valid for a C component preview")
    if args.reload and args.component is None:
        raise CaptureError("--reload requires an explicit --component preview so the replacement target is unambiguous")
    if args.reload and args.reload_snapshots is None:
        raise CaptureError("C preview --reload requires --reload-snapshots to preserve before/after screenshots")
    if args.reload_snapshots is not None and (not args.preview or not args.reload):
        raise CaptureError("--reload-snapshots requires a C preview with at least one --reload")
    if args.reload and args.camera is None:
        raise CaptureError("--reload requires a single-camera preview so same-process replacement has one unambiguous capture")
    if args.preview:
        if args.frame is not None and args.frame < 0:
            raise CaptureError("--frame must be a non-negative integer")
        if args.camera is None and args.frame is not None:
            raise CaptureError("--frame requires a single --camera; omit both for the full capture preview")
        if args.camera is None and (args.debug is not None or args.disable or args.enable or args.exposure is not None):
            raise CaptureError("debug/effect/exposure options require a single-camera preview")
        if args.camera != "path" and args.frame not in (None, 0):
            raise CaptureError("fixed-camera preview frame must be 0; only path previews accept frame selection")
    elif any(value is not None for value in (args.camera, args.frame, args.width, args.height, args.resolution,
                                              args.debug, args.exposure)) or args.disable or args.enable:
        raise CaptureError("single camera/frame/resolution/variant selection requires --preview; formal stages are complete and frozen")
    for name, values in (("--disable", args.disable), ("--enable", args.enable)):
        if len(set(values)) != len(values):
            raise CaptureError(f"duplicate {name} values are not allowed")
    conflicts = sorted(set(args.disable) & set(args.enable))
    if conflicts:
        raise CaptureError(f"effects cannot be both enabled and disabled: {', '.join(conflicts)}")
    if args.exposure is not None and not math.isfinite(args.exposure):
        raise CaptureError("--exposure must be finite")


def verify_source_build_stage(stage: str, *, preview: bool) -> tuple[dict[str, Any], dict[str, dict[str, str]]]:
    stage_path = ROOT / "examples/archive/build-stage.txt"
    no_symlink_components(stage_path)
    if not stage_path.is_file():
        raise CaptureError(f"source-controlled archive stage marker is missing: {stage_path}")
    configured = stage_path.read_text(encoding="utf-8").strip()
    expected = "A" if stage == "A" else "current"
    if configured != expected:
        raise CaptureError(f"source archive build-stage is {configured!r}, but capture stage {stage} requires {expected!r}")
    relative = stage_path.relative_to(ROOT).as_posix()
    tracked = subprocess.run(["git", "-C", str(ROOT), "ls-files", "--error-unmatch", "--", relative],
                             capture_output=True, check=False).returncode == 0
    if not preview and not tracked:
        raise CaptureError(f"formal stage requires tracked source build-stage file: {relative}")
    if not preview:
        clean = subprocess.run(["git", "-C", str(ROOT), "diff", "--quiet", "HEAD", "--", relative], check=False)
        if clean.returncode != 0:
            raise CaptureError(f"formal stage source build-stage marker is modified from HEAD: {relative}")
    stage_identity = {"path": relative, "value": configured, "sha256": sha256_file(stage_path), "git_tracked": tracked}
    baseline_sources: dict[str, dict[str, str]] = {}
    if stage == "A":
        for relative_source in ("examples/observatory.cpp", "shaders/render3d/scene.slang", "shaders/render3d/sky.slang"):
            local_path = ROOT / relative_source
            no_symlink_components(local_path)
            if not local_path.is_file():
                raise CaptureError(f"A frozen source is missing: {relative_source}")
            baseline = subprocess.run(["git", "-C", str(ROOT), "show", f"{BASELINE_COMMIT}:{relative_source}"],
                                      capture_output=True, check=False)
            if baseline.returncode != 0:
                raise CaptureError(f"cannot read frozen A source {relative_source} from {BASELINE_COMMIT}")
            expected_sha = sha256_bytes(baseline.stdout)
            actual_sha = sha256_file(local_path)
            if actual_sha != expected_sha:
                raise CaptureError(f"A-protected source differs from First Light {BASELINE_COMMIT}: {relative_source}")
            baseline_sources[relative_source] = {"baseline_sha256": expected_sha, "current_sha256": actual_sha}
    return stage_identity, baseline_sources

def prior_artifact(root: Path, relative: Any, label: str) -> Path:
    if not isinstance(relative, str):
        raise CaptureError(f"prior {label} path must be a relative string")
    rel = Path(relative)
    if rel.is_absolute() or ".." in rel.parts:
        raise CaptureError(f"prior {label} path is unsafe: {relative!r}")
    candidate = root / rel
    no_symlink_components(candidate)
    resolved = candidate.resolve()
    try:
        resolved.relative_to(root.resolve())
    except ValueError as exc:
        raise CaptureError(f"prior {label} escapes its stage directory: {relative!r}") from exc
    if not resolved.is_file():
        raise CaptureError(f"prior {label} is missing: {relative}")
    return resolved


def validate_previous_stage(stage: str, inputs: dict[str, Any], shots_hash: str,
                            baseline_commit: str | None) -> dict[str, Any] | None:
    if stage == "A":
        return None
    prior_stage = "A" if stage == "B" else "B"
    prior_path = BUILD / "evidence" / prior_stage / "manifest.json"
    if not prior_path.is_file():
        raise CaptureError(f"stage {stage} requires completed prior evidence: {prior_path}")
    try:
        prior = json.loads(prior_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise CaptureError(f"cannot read prior stage manifest {prior_path}: {exc}") from exc
    if prior.get("status") != "passed" or prior.get("stage") != prior_stage:
        raise CaptureError(f"stage {stage} requires a passed stage {prior_stage} manifest")
    if prior.get("camera_manifest_sha256") != shots_hash:
        raise CaptureError(f"stage {stage} shots manifest SHA differs from completed {prior_stage}")
    if canonical_json(prior.get("scene_inputs")) != canonical_json(inputs):
        raise CaptureError(f"stage {stage} scene_inputs differ from completed {prior_stage}")
    if stage == "C" and (not isinstance(prior.get("render_settings"), dict) or not prior.get("config_sha256")):
        raise CaptureError("stage C requires B render_settings/config_sha256")
    if stage == "B" and prior.get("baseline_commit") != BASELINE_COMMIT:
        raise CaptureError("stage B requires A manifest with the frozen baseline commit")
    if stage == "C" and prior.get("baseline_commit") != BASELINE_COMMIT:
        raise CaptureError("stage C requires B manifest descended from the frozen A baseline")
    captures = prior.get("captures")
    runs = prior.get("runs")
    if not isinstance(captures, list) or not isinstance(runs, list):
        raise CaptureError(f"prior {prior_stage} evidence is missing captures/runs arrays")
    by_id = {item.get("id"): item for item in captures if isinstance(item, dict)}
    if len(by_id) != len(captures):
        raise CaptureError(f"prior {prior_stage} evidence has duplicate/invalid capture IDs")
    required = formal_required_ids(prior_stage, prior.get("render_settings"))
    missing = sorted(required - set(by_id))
    if missing:
        raise CaptureError(f"prior {prior_stage} evidence lacks required captures: {', '.join(missing)}")
    run_by_id = {item.get("id"): item for item in runs if isinstance(item, dict)}
    if len(run_by_id) != len(runs):
        raise CaptureError(f"prior {prior_stage} evidence has duplicate/invalid run IDs")
    stage_root = prior_path.parent
    for capture_id in sorted(required):
        capture = by_id[capture_id]
        run = run_by_id.get(capture_id)
        if run is None or run.get("exit_code") != 0:
            raise CaptureError(f"prior capture {capture_id} has no successful native run")
        image = prior_artifact(stage_root, capture.get("file"), f"{prior_stage}:{capture_id} PNG")
        if sha256_file(image) != capture.get("sha256"):
            raise CaptureError(f"prior capture {capture_id} PNG SHA mismatch")
        if png_dimensions(image) != (capture.get("width"), capture.get("height")):
            raise CaptureError(f"prior capture {capture_id} PNG dimensions mismatch")
        sidecar = prior_artifact(stage_root, capture.get("native_metadata"), f"{prior_stage}:{capture_id} metadata")
        if sha256_file(sidecar) != capture.get("native_metadata_sha256"):
            raise CaptureError(f"prior capture {capture_id} metadata SHA mismatch")
        raw_sidecar = prior_artifact(stage_root, capture.get("native_raw_metadata"), f"{prior_stage}:{capture_id} raw metadata")
        if sha256_file(raw_sidecar) != capture.get("native_raw_metadata_sha256"):
            raise CaptureError(f"prior capture {capture_id} raw metadata SHA mismatch")
        if (run.get("metadata") != capture.get("native_metadata")
                or run.get("native_metadata_sha256") != capture.get("native_metadata_sha256")
                or run.get("native_raw_metadata") != capture.get("native_raw_metadata")
                or run.get("native_raw_metadata_sha256") != capture.get("native_raw_metadata_sha256")):
            raise CaptureError(f"prior capture {capture_id} metadata/run identity mismatch")
        log = prior_artifact(stage_root, capture.get("run_log"), f"{prior_stage}:{capture_id} log")
        log_sha = sha256_file(log)
        if log_sha != capture.get("run_log_sha256") or run.get("log_sha256") != log_sha or run.get("log") != capture.get("run_log"):
            raise CaptureError(f"prior capture {capture_id} log provenance mismatch")
        if prior_stage in ("B", "C"):
            graph = prior_artifact(stage_root, capture.get("render_graph"),
                                   f"{prior_stage}:{capture_id} graph dump")
            graph_sha = sha256_file(graph)
            if graph_sha != capture.get("render_graph_sha256") or run.get("render_graph") != capture.get("render_graph") or run.get("render_graph_sha256") != graph_sha:
                raise CaptureError(f"prior capture {capture_id} render graph provenance mismatch")
            graph_text = graph.read_text(encoding="utf-8")
            try:
                native_metadata = json.loads(raw_sidecar.read_text(encoding="utf-8"))
            except (OSError, json.JSONDecodeError) as exc:
                raise CaptureError(f"cannot read prior native metadata for graph validation: {exc}") from exc
            if not isinstance(native_metadata, dict) or native_metadata.get("renderGraph") != graph_text:
                raise CaptureError(f"prior capture {capture_id} graph dump differs from native renderGraph")
    return prior


def prior_hero_scene_parameters(prior: dict[str, Any]) -> dict[str, Any]:
    capture = next((entry for entry in prior.get("captures", [])
                    if isinstance(entry, dict) and entry.get("id") == "hero"), None)
    if capture is None:
        raise CaptureError(f"prior stage {prior.get('stage')} is missing the hero scene metadata")
    stage_root = BUILD / "evidence" / str(prior.get("stage"))
    sidecar = prior_artifact(stage_root, capture.get("native_raw_metadata"), "prior hero raw native metadata")
    try:
        metadata = json.loads(sidecar.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise CaptureError(f"cannot read prior hero scene metadata: {exc}") from exc
    parameters = metadata.get("liveSceneParameters") if isinstance(metadata, dict) else None
    if not isinstance(parameters, dict):
        raise CaptureError("prior hero metadata lacks actual liveSceneParameters")
    return parameters




def validate_camera_metadata(camera_obj: Any, camera: str, frame: int,
                             expected_spec: dict[str, Any] | None) -> None:
    if not isinstance(camera_obj, dict) or camera_obj.get("id") != camera:
        raise CaptureError(f"native sidecar camera object must identify {camera!r}")
    if camera == "path" and not 0 <= frame < 480:
        raise CaptureError("path frame is outside the frozen 0..479 interval")
    for key in ("position", "target", "up"):
        value = camera_obj.get(key)
        if not isinstance(value, list) or len(value) != 3 or any(
                not isinstance(component, (int, float)) or isinstance(component, bool) or not math.isfinite(component)
                for component in value):
            raise CaptureError(f"native camera.{key} must contain three finite numbers")
    for key in ("fovDeg", "near", "far"):
        value = camera_obj.get(key)
        if not isinstance(value, (int, float)) or isinstance(value, bool) or not math.isfinite(value) or value <= 0:
            raise CaptureError(f"native camera.{key} must be a positive finite number")
    if camera_obj["fovDeg"] >= 180 or camera_obj["far"] <= camera_obj["near"]:
        raise CaptureError("native camera FOV/clip planes are outside valid perspective ranges")
    matrices = camera_obj.get("matricesColumnMajor")
    if not isinstance(matrices, dict):
        raise CaptureError("native camera matricesColumnMajor is required")
    for name in ("view", "projection", "viewProjection"):
        matrix = matrices.get(name)
        if not isinstance(matrix, list) or len(matrix) != 16 or any(
                not isinstance(value, (int, float)) or isinstance(value, bool) or not math.isfinite(value)
                for value in matrix):
            raise CaptureError(f"native camera matrix {name} must contain 16 finite values")
    if expected_spec is not None and not subset_matches(camera_obj, expected_spec):
        raise CaptureError(f"native camera {camera!r} pose differs from the frozen shots manifest")


def preserve_and_enrich_metadata(path: Path, raw_path: Path, *, shots_hash: str, binary_hash: str,
                                compiled_shader_hashes: dict[str, str]) -> str:
    raw_bytes = path.read_bytes()
    raw_path.parent.mkdir(parents=True, exist_ok=True)
    raw_path.write_bytes(raw_bytes)
    try:
        metadata = json.loads(raw_bytes)
    except (UnicodeDecodeError, json.JSONDecodeError) as exc:
        raise CaptureError(f"native application wrote invalid metadata: {exc}") from exc
    if not isinstance(metadata, dict):
        raise CaptureError("native metadata must be a JSON object")
    build = metadata.get("buildIdentity")
    if not isinstance(build, dict):
        raise CaptureError("native metadata is missing buildIdentity")
    for key, value in (("executableSha256", binary_hash), ("compiledShaderHashes", compiled_shader_hashes)):
        if build.get(key) not in (None, value):
            raise CaptureError(f"native buildIdentity.{key} disagrees with capture wrapper")
        build[key] = value
    for key, digest in (("shotsSha256", shots_hash), ("camera_manifest_sha256", shots_hash)):
        if metadata.get(key) not in (None, digest):
            raise CaptureError(f"native {key} disagrees with the exact shots manifest bytes")
        metadata[key] = digest
    for key in ("width", "height"):
        if key not in metadata:
            raise CaptureError(f"native metadata is missing top-level {key}; dimensions must come from Wyrm")
    if not isinstance(metadata.get("renderSettings"), dict):
        raise CaptureError("native metadata is missing renderSettings")
    config_hash = sha256_bytes(canonical_json(metadata["renderSettings"]))
    if metadata.get("config_sha256") not in (None, config_hash):
        raise CaptureError("native config_sha256 disagrees with canonical renderSettings")
    metadata["config_sha256"] = config_hash
    existing = metadata.get("captureWrapper")
    if existing is not None and not isinstance(existing, dict):
        raise CaptureError("native captureWrapper metadata must be an object when present")
    metadata["captureWrapper"] = {
        "schemaVersion": 1,
        "nativeSidecarSha256": sha256_bytes(raw_bytes),
        "computedSha256": {"executable": binary_hash, "shots": shots_hash, "config": config_hash,
                           "compiledShaders": sha256_bytes(canonical_json(compiled_shader_hashes))},
    }
    atomic_json(path, metadata)
    return sha256_bytes(raw_bytes)




def subset_matches(actual: Any, expected: Any) -> bool:
    if isinstance(expected, dict):
        return isinstance(actual, dict) and all(key in actual and subset_matches(actual[key], value)
                                                for key, value in expected.items())
    if isinstance(expected, list):
        return isinstance(actual, list) and len(actual) == len(expected) and all(
            subset_matches(left, right) for left, right in zip(actual, expected))
    if isinstance(expected, bool) or isinstance(actual, bool):
        return actual is expected
    if isinstance(expected, (int, float)) and isinstance(actual, (int, float)):
        return math.isclose(float(actual), float(expected), rel_tol=1e-7, abs_tol=1e-6)
    return actual == expected


def exact_settings_match(actual: Any, expected: Any) -> bool:
    if isinstance(expected, dict):
        return isinstance(actual, dict) and set(actual) == set(expected) and all(
            exact_settings_match(actual[key], value) for key, value in expected.items())
    if isinstance(expected, list):
        return isinstance(actual, list) and len(actual) == len(expected) and all(
            exact_settings_match(left, right) for left, right in zip(actual, expected))
    if isinstance(expected, bool) or isinstance(actual, bool):
        return actual is expected
    if isinstance(expected, (int, float)) and isinstance(actual, (int, float)):
        return math.isclose(float(actual), float(expected), rel_tol=1e-7, abs_tol=1e-6)
    return actual == expected


def validate_render_settings(settings: Any, *, stage: str, debug: str, disabled: list[str],
                             enabled: list[str], exposure: float | None,
                             defaults: dict[str, Any] | None = None) -> dict[str, Any]:
    if not isinstance(settings, dict):
        raise CaptureError("native sidecar renderSettings must be an object")
    if stage in ("B", "C"):
        required = ("ibl", "ao", "volume", "bloom", "aa", "point_glow", "fog", "debug", "exposure_ev")
        missing = [key for key in required if key not in settings]
        if missing:
            raise CaptureError(f"native B/C renderSettings missing effective values: {', '.join(missing)}")
        if not all(isinstance(settings[k], bool) for k in ("ibl", "ao", "volume", "bloom", "aa", "point_glow", "fog")):
            raise CaptureError("native renderSettings effect values must be booleans")
        if settings["debug"] not in ("final", *DEBUG_VIEWS):
            raise CaptureError(f"native renderSettings.debug is unsupported: {settings['debug']!r}")
        if settings["debug"] != debug:
            raise CaptureError(f"native effective debug={settings['debug']!r}, expected {debug!r}")
        actual_exposure = settings["exposure_ev"]
        if isinstance(actual_exposure, bool) or not isinstance(actual_exposure, (int, float)) or not math.isfinite(actual_exposure):
            raise CaptureError("native renderSettings.exposure_ev must be finite")
        if exposure is not None and not math.isclose(float(actual_exposure), exposure, rel_tol=1e-7, abs_tol=1e-6):
            raise CaptureError(f"native effective exposure_ev={actual_exposure!r}, requested {exposure!r}")
        for effect, expected_value in ([(effect, False) for effect in disabled] +
                                      [(effect, True) for effect in enabled]):
            key = EFFECT_FIELDS.get(effect, effect)
            if key not in settings or settings[key] is not expected_value:
                raise CaptureError(f"native effective setting {key!r} did not apply the requested toggle")
        if defaults is not None:
            expected = dict(defaults)
            expected["debug"] = debug
            if exposure is not None:
                expected["exposure_ev"] = exposure
            for effect in disabled:
                key = EFFECT_FIELDS.get(effect, effect)
                if key not in expected:
                    raise CaptureError(f"native defaults do not report effect {effect!r}")
                expected[key] = False
            for effect in enabled:
                key = EFFECT_FIELDS.get(effect, effect)
                if key not in expected:
                    raise CaptureError(f"native defaults do not report effect {effect!r}")
                expected[key] = True
            if not exact_settings_match(settings, expected):
                raise CaptureError("native effective renderSettings differ from requested variant:\n"
                                   f"expected {json.dumps(expected, sort_keys=True)}\n"
                                   f"actual   {json.dumps(settings, sort_keys=True)}")
    return settings


def verify_native_metadata(path: Path, *, stage: str, camera: str, frame: int, width: int, height: int,
                           shots_hash: str, binary_hash: str, source_commit: str,
                           source_shader_hashes: dict[str, str], compiled_shader_hashes: dict[str, str],
                           geometry_source_sha256: str, expected_camera_spec: dict[str, Any] | None,
                           scene_data: dict[str, Any], debug: str, disabled: list[str], enabled: list[str],
                           exposure: float | None, defaults: dict[str, Any] | None,
                           asset_identity: list[dict[str, Any]] | None = None,
                           expected_asset_components: tuple[str, ...] | None = None) -> tuple[dict[str, Any], dict[str, Any], str]:
    if not path.is_file():
        raise CaptureError(f"native application did not write metadata sidecar: {path}")
    try:
        metadata = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as exc:
        raise CaptureError(f"invalid native metadata {path}: {exc}") from exc
    if not isinstance(metadata, dict) or metadata.get("schemaVersion") != 1:
        raise CaptureError("native sidecar schemaVersion must be 1")
    expected_stage = "A" if stage == "A" else "current"
    if metadata.get("stage") != expected_stage:
        raise CaptureError(f"native sidecar stage={metadata.get('stage')!r}, expected {expected_stage!r}")
    if metadata.get("frame") != frame:
        raise CaptureError(f"native sidecar frame={metadata.get('frame')!r}, requested {frame}")
    dims = metadata.get("dimensions")
    if not isinstance(dims, dict) or dims.get("width") != width or dims.get("height") != height:
        raise CaptureError(f"native sidecar dimensions={dims!r}, requested {width}x{height}")
    if metadata.get("width") != width or metadata.get("height") != height:
        raise CaptureError("native sidecar top-level width/height mismatch")
    if metadata.get("shotsSha256") != shots_hash or metadata.get("camera_manifest_sha256") != shots_hash:
        raise CaptureError("native sidecar shots/camera manifest hash mismatch")
    if not subset_matches(metadata.get("sceneInputs"), scene_data):
        raise CaptureError("native sidecar sceneInputs differ from shots manifest inputs")
    validate_camera_metadata(metadata.get("camera"), camera, frame, expected_camera_spec)
    actual_asset = metadata.get("assetIdentity")
    if asset_identity is None:
        if actual_asset is not None:
            raise CaptureError("non-C native sidecar unexpectedly reports an asset replacement")
    else:
        if not expected_asset_components or not asset_identity:
            raise CaptureError("C capture wrapper lacks expected component asset identities")
        if len(expected_asset_components) == 1:
            if not isinstance(actual_asset, dict):
                raise CaptureError("single-component C preview must report object assetIdentity")
            actual_assets = [actual_asset]
        else:
            if not isinstance(actual_asset, list):
                raise CaptureError("full C sidecar must report an assetIdentity array")
            actual_assets = actual_asset
        if len(actual_assets) != len(expected_asset_components):
            raise CaptureError("native assetIdentity component count does not match requested C composition")
        for expected_component, actual in zip(expected_asset_components, actual_assets):
            if not isinstance(actual, dict) or set(actual) != {"component", "path", "sha256", "stats"}:
                raise CaptureError("native assetIdentity entries must contain exactly component/path/sha256/stats")
            if actual.get("component") != expected_component:
                raise CaptureError("native assetIdentity entries are not in canonical component order")
            path_text, digest = actual.get("path"), actual.get("sha256")
            if not isinstance(path_text, str) or not isinstance(digest, str) or re.fullmatch(r"[0-9a-f]{64}", digest) is None:
                raise CaptureError(f"native assetIdentity for {expected_component} has invalid path or SHA-256")
            try:
                actual_path = Path(path_text)
                if not actual_path.is_absolute():
                    raise ValueError("path must be absolute")
                actual_path = actual_path.resolve()
                if path_text != str(actual_path):
                    raise ValueError("path must be normalized")
            except (OSError, TypeError, ValueError) as exc:
                raise CaptureError(f"native assetIdentity path for {expected_component} is invalid: {exc}") from exc
            matched = next((candidate for candidate in asset_identity
                            if actual.get("component") == candidate["component"] and
                            digest == candidate["sha256"] and
                            actual_path == Path(candidate["runtime_path"]).resolve()), None)
            if matched is None:
                raise CaptureError(f"native assetIdentity for {expected_component} is not a requested C input version")
            actual_stats = actual.get("stats")
            expected_stats = matched.get("stats")
            if not isinstance(actual_stats, dict) or set(actual_stats) != set(ASSET_STATS):
                raise CaptureError(f"native assetIdentity statistics for {expected_component} are missing or malformed")
            for key in ASSET_STATS:
                checked_int(actual_stats[key], f"native {expected_component} assetIdentity.stats.{key}", positive=True)
                if actual_stats[key] != expected_stats[key]:
                    raise CaptureError(f"native {expected_component} asset statistics differ from validated GLB at {key}")
    build = metadata.get("buildIdentity")
    if not isinstance(build, dict):
        raise CaptureError("native sidecar is missing buildIdentity")
    if build.get("stage") != expected_stage:
        raise CaptureError(f"binary was built for {build.get('stage')!r}, not {expected_stage!r}")
    if build.get("sourceCommit") != source_commit:
        raise CaptureError(f"binary sourceCommit {build.get('sourceCommit')!r} != required {source_commit!r}")
    if build.get("executableSha256") != binary_hash:
        raise CaptureError("native buildIdentity executable SHA does not match the exact executable bytes")
    if build.get("geometrySourceSha256") != geometry_source_sha256:
        raise CaptureError("native geometrySourceSha256 does not match the current procedural source bytes")
    native_shader_hashes = build.get("shaderHashes")
    if not isinstance(native_shader_hashes, dict) or not native_shader_hashes:
        raise CaptureError("native buildIdentity.shaderHashes must be a non-empty object")
    required_shader_names = ({"shaders/render3d/scene.slang", "shaders/render3d/sky.slang"}
                             if stage == "A" else set(source_shader_hashes))
    if set(native_shader_hashes) != required_shader_names:
        raise CaptureError(f"native shader source identity must contain exactly {sorted(required_shader_names)}")
    if native_shader_hashes != source_shader_hashes:
        mismatches = sorted(name for name in required_shader_names
                            if native_shader_hashes.get(name) != source_shader_hashes.get(name))
        raise CaptureError(f"shader source hash mismatch for {', '.join(mismatches)}")
    if build.get("compiledShaderHashes") != compiled_shader_hashes:
        raise CaptureError("buildIdentity.compiledShaderHashes do not match actual generated SPIR-V bytes")
    settings = validate_render_settings(metadata.get("renderSettings"), stage=stage, debug=debug,
                                        disabled=disabled, enabled=enabled, exposure=exposure, defaults=defaults)
    config_hash = sha256_bytes(canonical_json(settings))
    if metadata.get("config_sha256") != config_hash:
        raise CaptureError("native/wrapper config_sha256 does not hash canonical renderSettings")
    return metadata, settings, config_hash


def make_tasks(stage: str, shots: dict[str, Any], *, preview_camera: str | None,
               preview_frame: int | None, width: int, height: int, preview_debug: str | None,
               preview_disabled: list[str], preview_enabled: list[str],
               preview_exposure: float | None) -> list[dict[str, Any]]:
    if preview_camera is not None:
        camera = preview_camera
        frame = preview_frame if preview_frame is not None else 0
        debug = preview_debug or "final"
        task = {"id": f"preview-{camera}-{frame:03d}", "camera": camera, "frame": frame,
                "width": width, "height": height, "kind": "preview", "variant": "final" if debug == "final" else f"debug:{debug}",
                "debug": debug, "disabled": list(preview_disabled), "enabled": list(preview_enabled),
                "exposure": preview_exposure}
        return [task]
    w, h = width, height
    tasks: list[dict[str, Any]] = []
    for camera in FINAL_CAMERAS:
        tasks.append({"id": camera, "camera": camera, "frame": 0, "width": w, "height": h,
                      "kind": "still", "variant": "final", "debug": "final", "disabled": [], "exposure": None})
    tasks.append({"id": "hero-2560", "camera": "hero", "frame": 0, "width": 2560, "height": 1440,
                  "kind": "hires", "variant": "final", "debug": "final", "disabled": [], "exposure": None})
    for frame in PATH_FRAMES:
        tasks.append({"id": f"path-{frame:03d}", "camera": "path", "frame": frame, "width": w, "height": h,
                      "kind": "path", "variant": "final", "debug": "final", "disabled": [], "exposure": None})
    return tasks


def variant_tasks(defaults: dict[str, Any], *, width: int = 1280, height: int = 720) -> list[dict[str, Any]]:
    tasks: list[dict[str, Any]] = []
    for view in DEBUG_VIEWS:
        tasks.append({"id": f"hero-debug:{view}", "camera": "hero", "frame": 0, "width": width, "height": height,
                      "kind": "debug", "variant": f"debug:{view}", "debug": view, "disabled": [], "exposure": None})
    for effect in EFFECTS:
        tasks.append({"id": f"hero-effect:{effect}-off", "camera": "hero", "frame": 0, "width": width, "height": height,
                      "kind": "effect", "variant": f"effect:{effect}-off", "debug": "final", "disabled": [effect], "exposure": None})
    for effect in OPTIONAL_EFFECTS:
        key = EFFECT_FIELDS[effect]
        if defaults.get(key) is True:
            tasks.append({"id": f"hero-effect:{effect}-off", "camera": "hero", "frame": 0, "width": width, "height": height,
                          "kind": "effect", "variant": f"effect:{effect}-off", "debug": "final", "disabled": [effect], "exposure": None})
    if defaults.get("point_glow") is False:
        # This is an explicitly labeled experiment. Native CLI adds --enable point-glow.
        tasks.append({"id": "hero-effect:point-glow-on", "camera": "hero", "frame": 0, "width": width, "height": height,
                      "kind": "effect", "variant": "effect:point-glow-on", "debug": "final", "disabled": [],
                      "enabled": ["point-glow"], "exposure": None})
    return tasks


def native_argv(binary: Path, stage: str, shots_path: Path, output: Path, task: dict[str, Any],
                assets: Path | None, component: str | None,
                reloads: list[Path] | None = None, reload_snapshots: Path | None = None) -> list[str]:
    slug = task["id"].replace(":", "-")
    image = output / "captures" / f"{slug}.png"
    metadata = output / "metadata" / f"{slug}.json"
    argv = [str(binary), "--headless", "--scene", "3d", "--shots", str(shots_path), "--camera", task["camera"],
            "--frame", str(task["frame"]), "--width", str(task["width"]), "--height", str(task["height"]),
            "--metadata", str(metadata), "--screenshot", str(image)]
    if stage == "C":
        assert assets is not None
        argv.extend(("--assets", str(assets)))
        if component is not None:
            argv.extend(("--component", component))
        for reload_path in reloads or []:
            argv.extend(("--reload", str(reload_path)))
        if reload_snapshots is not None:
            argv.extend(("--reload-snapshots", str(reload_snapshots / slug)))
    if stage in ("B", "C"):
        argv.extend(("--debug", task.get("debug", "final")))
        for effect in task.get("disabled", []):
            argv.extend(("--disable", effect))
        for effect in task.get("enabled", []):
            argv.extend(("--enable", effect))
        if task.get("exposure") is not None:
            argv.extend(("--exposure", str(task["exposure"])))
    return argv


def write_run_log_path(output: Path, index: int, task: dict[str, Any]) -> Path:
    slug = task["id"].replace(":", "-")
    return output / "logs" / f"{index:03d}-{slug}.log"


def verify_prior_render_config(prior: dict[str, Any] | None, current: dict[str, Any], stage: str) -> None:
    if stage != "C" or prior is None:
        return
    if canonical_json(prior.get("render_settings")) != canonical_json(current):
        raise CaptureError("stage C default render_settings differ from frozen B")
    if prior.get("config_sha256") != sha256_bytes(canonical_json(current)):
        raise CaptureError("stage C default config_sha256 differs from frozen B")


def verify_prior_runtime_environment(prior: dict[str, Any], current: dict[str, Any]) -> None:
    previous = prior.get("runtime_environment")
    if not isinstance(previous, dict):
        raise CaptureError("completed B manifest lacks its runtime_environment identity")
    for key in ("DISPLAY", "WAYLAND_DISPLAY", "WAYLAND_SOCKET", "XDG_RUNTIME_DIR",
                "WYRM_SOURCE_CACHE_DIR", "VK_DRIVER_FILES"):
        if key not in previous or previous[key] != current[key]:
            raise CaptureError(f"C runtime environment {key} differs from frozen B")
    if "XDG_SESSION_TYPE" in previous and previous["XDG_SESSION_TYPE"] != current["XDG_SESSION_TYPE"]:
        raise CaptureError("C runtime environment XDG_SESSION_TYPE differs from frozen B")


def command_recipe(stage: str) -> dict[str, list[str]]:
    if stage in ("B", "C"):
        return {"configure": ["cmake", "--preset", "archive-current",
                              "-DWYRM_SOURCE_CACHE_DIR=/var/cache/distfiles"],
                "build": ["cmake", "--build", "--preset", "archive-current", "--target", "wyrm_showcase_3d"]}
    build_dir = "build/archive-A"
    config = ["cmake", "-S", ".", "-B", build_dir, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
              "-DWYRM_BUILD_3D=ON", "-DWYRM_BUILD_DESKTOP=ON", "-DWYRM_ENABLE_VALIDATION=OFF",
              "-DBUILD_TESTING=OFF", "-DWYRM_SOURCE_CACHE_DIR=/var/cache/distfiles"]
    build = ["cmake", "--build", build_dir, "--target", "wyrm_showcase_3d"]
    return {"configure": config, "build": build}


def source_shader_hashes(stage: str) -> dict[str, str]:
    render3d = ROOT / "shaders" / "render3d"
    paths = sorted(render3d.rglob("*.slang")) if stage in ("B", "C") else [
        render3d / "scene.slang", render3d / "sky.slang"]
    return {path.relative_to(ROOT).as_posix(): sha256_file(path)
            for path in paths if path.is_file()}


def validate_build_cache(build_dir: Path, stage: str) -> dict[str, str]:
    cache = parse_cmake_cache(build_dir)
    expected = {"CMAKE_BUILD_TYPE": "Release", "WYRM_BUILD_3D": "ON", "WYRM_BUILD_DESKTOP": "ON",
                "WYRM_ENABLE_VALIDATION": "OFF", "BUILD_TESTING": "OFF",
                "WYRM_SOURCE_CACHE_DIR": "/var/cache/distfiles"}
    if stage in ("B", "C"):
        expected["WYRM_BUILD_MIXED"] = "ON"
        expected["WYRM_BUILD_ASSETS"] = "ON"
    mismatches = [f"{key}={cache.get(key)!r} (expected {value!r})"
                  for key, value in expected.items() if cache.get(key) != value]
    if mismatches:
        raise CaptureError(f"binary build directory does not match canonical Release settings: {'; '.join(mismatches)}")
    return cache


def runtime_equipment_identity(equipment: dict[str, Any]) -> dict[str, Any]:
    return {key: equipment.get(key) for key in ("gpu", "driver", "icd", "window_backend", "validation")} | {
        "vulkan_summary": equipment.get("vulkan", {}).get("summary")}


def build_equipment(output: Path, build_dir: Path) -> dict[str, Any]:
    equipment = equipment_info()
    cache = parse_cmake_cache(build_dir)
    driver_file = Path("/usr/share/vulkan/icd.d/radeon_icd.x86_64.json")
    if not driver_file.is_file():
        raise CaptureError(f"configured Vulkan ICD file is missing: {driver_file}")
    icd = {"path": str(driver_file), "sha256": sha256_file(driver_file)}
    equipment["icd"] = icd
    equipment["window_backend"] = "headless/offscreen"
    equipment["validation"] = {"enabled": cache.get("WYRM_ENABLE_VALIDATION") == "ON",
                               "layer_enabled": cache.get("WYRM_ENABLE_VALIDATION") == "ON"}
    equipment["vulkan"] = {"driver_files": [str(driver_file)], "driver_file_sha256": icd["sha256"],
                           "window_backend": "headless/offscreen"}
    vulkaninfo = Path("/usr/bin/vulkaninfo")
    equipment["vulkan"]["summary_argv"] = [str(vulkaninfo), "--summary"]
    if vulkaninfo.is_file():
        details = run_logged([str(vulkaninfo), "--summary"], output / "logs" / "environment-vulkaninfo.log",
                             env=clean_child_environment(), timeout=20)
        equipment["vulkan"]["summary_log"] = str(Path(details["log"]).relative_to(output))
        if details["exit_code"] != 0:
            raise CaptureError(f"vulkaninfo --summary failed (exit {details['exit_code']}); see {equipment['vulkan']['summary_log']}")
        equipment["vulkan"]["summary_exit_code"] = details["exit_code"]
        if details["exit_code"] == 0:
            try:
                text = Path(details["log"]).read_text(encoding="utf-8", errors="replace")
                summary = text.split("--- stdout ---\n", 1)[-1].split("\n--- stderr ---", 1)[0]
                equipment["vulkan"]["summary"] = summary
                def field(name: str) -> str | None:
                    match = re.search(rf"^\s*{re.escape(name)}\s*=\s*(.*?)\s*$", summary, re.MULTILINE)
                    return match.group(1) if match else None
                equipment["gpu"] = {"name": field("deviceName"), "vendor_id": field("vendorID"),
                                    "device_id": field("deviceID"), "type": field("deviceType")}
                equipment["driver"] = {"name": field("driverName"), "version": field("driverVersion"),
                                       "info": field("driverInfo"), "id": field("driverID")}
                if not equipment["gpu"]["name"] or not equipment["driver"]["name"]:
                    raise CaptureError("vulkaninfo summary did not identify the physical GPU and driver")
            except OSError:
                pass
    if not equipment.get("gpu"):
        equipment["gpu"] = equipment.get("drm_devices", [])
    if not equipment.get("driver"):
        equipment["driver"] = {"name": None, "version": None, "info": None, "id": None}
    if not isinstance(equipment.get("gpu"), dict) or not equipment["gpu"].get("name"):
        raise CaptureError("Vulkan summary did not identify an actual physical GPU")
    if not equipment.get("driver", {}).get("name") or not equipment.get("vulkan", {}).get("summary"):
        raise CaptureError("Vulkan summary did not identify the active GPU driver and device properties")
    if not vulkaninfo.is_file():
        raise CaptureError("cannot record Vulkan device/toolchain: /usr/bin/vulkaninfo is unavailable")
    return equipment


def checked_int(value: Any, label: str, *, positive: bool = False) -> int:
    if isinstance(value, bool) or not isinstance(value, int) or value < (1 if positive else 0):
        raise CaptureError(f"{label} must be a {'positive' if positive else 'non-negative'} integer")
    return value


def validate_component_asset(glb_path: Path, component: str, *, enforce_current_sources: bool = True,
                             source_diagnostics: list[dict[str, Any]] | None = None) -> dict[str, Any]:
    if component not in COMPONENTS:
        raise CaptureError(f"unsupported C component: {component}")
    no_symlink_components(glb_path)
    glb_path = glb_path.resolve()
    try:
        glb_path.relative_to(BUILD.resolve())
    except ValueError as exc:
        raise CaptureError(f"component GLBs must stay under build/: {glb_path}") from exc
    if glb_path.name != f"{component}.glb" or not glb_path.is_file():
        raise CaptureError(f"missing regular component GLB {component}.glb: {glb_path}")
    sidecar_path = glb_path.with_suffix(".json")
    no_symlink_components(sidecar_path)
    if not sidecar_path.is_file():
        raise CaptureError(f"component {component} is missing matching sidecar {sidecar_path.name}")
    try:
        sidecar = json.loads(sidecar_path.read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as exc:
        raise CaptureError(f"invalid component metadata {sidecar_path}: {exc}") from exc
    if not isinstance(sidecar, dict):
        raise CaptureError(f"component metadata root must be an object: {sidecar_path}")
    try:
        actual = inspect_glb(glb_path)
    except ValueError as exc:
        raise CaptureError(f"invalid component GLB {glb_path}: {exc}") from exc
    digest = actual["sha256"]
    version = sidecar.get("version")
    byte_count = sidecar.get("bytes")
    if (isinstance(version, bool) or version != 1 or sidecar.get("component") != component or
            sidecar.get("file") != glb_path.name or sidecar.get("sha256") != digest or
            isinstance(byte_count, bool) or not isinstance(byte_count, int) or byte_count != actual["bytes"]):
        raise CaptureError(f"component {component} sidecar does not match the exact GLB file bytes/version")
    if not isinstance(actual.get("generator"), str) or not actual["generator"] or sidecar.get("generator") != actual["generator"]:
        raise CaptureError(f"component {component} sidecar generator does not match the embedded glTF")
    if not (actual["nodes"] > 0 and actual["meshes"] > 0 and actual["primitives"] > 0 and
            actual["triangles"] > 0 and actual["materials"] > 0 and actual["textures"]):
        raise CaptureError(f"component {component} GLB is missing required mesh/material/texture content")
    for key in ("nodes", "meshes", "primitives", "triangles", "materials"):
        reported = checked_int(sidecar.get(key), f"{component} sidecar {key}", positive=True)
        if reported != actual[key]:
            raise CaptureError(f"component {component} sidecar {key}={reported} differs from GLB content {actual[key]}")
    sidecar_textures = sidecar.get("textures")
    if not isinstance(sidecar_textures, list) or len(sidecar_textures) != len(actual["textures"]):
        raise CaptureError(f"component {component} sidecar textures do not match embedded GLB images")
    for index, (reported, embedded) in enumerate(zip(sidecar_textures, actual["textures"])):
        if not isinstance(reported, dict) or not isinstance(reported.get("name"), str) or not reported["name"]:
            raise CaptureError(f"component {component} sidecar texture {index} has no name")
        for key in ("width", "height", "bytes"):
            value = checked_int(reported.get(key), f"{component} sidecar texture {index} {key}", positive=True)
            if value != embedded[key]:
                raise CaptureError(f"component {component} sidecar texture {index} {key} differs from embedded PNG")
        if reported["name"] != embedded["name"] or reported.get("source") != "tools/blender/finishes.py":
            raise CaptureError(f"component {component} texture {index} name/provenance differs from embedded PNG")
    if sidecar.get("coordinates") != "metres; right-handed, +Y up; world origin at plaza centre":
        raise CaptureError(f"component {component} sidecar coordinate contract is missing or unsupported")
    if sidecar.get("provenance") != "Original procedural artwork for Wyrm Sun Archive; no third-party assets.":
        raise CaptureError(f"component {component} sidecar provenance is missing or unsupported")
    checked_int(sidecar.get("seed"), f"{component} sidecar seed")
    if not isinstance(sidecar.get("parameters"), dict):
        raise CaptureError(f"component {component} sidecar parameters must be an object")
    bounds = sidecar.get("bounds")
    if not isinstance(bounds, dict) or set(bounds) != {"min", "max"}:
        raise CaptureError(f"component {component} sidecar bounds must contain min/max")
    for bound in ("min", "max"):
        values = bounds[bound]
        if (not isinstance(values, list) or len(values) != 3 or
                any(isinstance(value, bool) or not isinstance(value, (int, float)) or not math.isfinite(value)
                    for value in values)):
            raise CaptureError(f"component {component} sidecar bounds.{bound} must contain three finite numbers")
    if any(bounds["min"][axis] >= bounds["max"][axis] for axis in range(3)):
        raise CaptureError(f"component {component} sidecar bounds must have positive extent on all axes")
    blender_version = sidecar.get("blender")
    numpy_version = sidecar.get("numpy")
    if not isinstance(blender_version, str) or not blender_version.startswith("4.5"):
        raise CaptureError(f"component {component} sidecar must record the Blender 4.5 exporter version")
    if not isinstance(numpy_version, str) or not numpy_version.strip():
        raise CaptureError(f"component {component} sidecar numpy version is missing")
    expected_sources = {
        "tools/build_assets.py", "tools/blender/export.py", "tools/blender/atelier.py",
        "tools/blender/finishes.py", f"tools/blender/{component}.py",
    }
    sources = sidecar.get("sources")
    if not isinstance(sources, dict) or set(sources) != expected_sources:
        raise CaptureError(f"component {component} sidecar source list is incomplete or unexpected")
    if any(not isinstance(value, str) or re.fullmatch(r"[0-9a-f]{64}", value) is None
           for value in sources.values()):
        raise CaptureError(f"component {component} sidecar source hashes must be lowercase SHA-256 values")
    current_sources: dict[str, str | None] = {}
    source_drift: dict[str, dict[str, str | None]] = {}
    for relative, expected_hash in sources.items():
        source_path = ROOT / relative
        no_symlink_components(source_path)
        try:
            current_hash = sha256_file(source_path) if source_path.is_file() else None
        except OSError:
            current_hash = None
        current_sources[relative] = current_hash
        if current_hash != expected_hash:
            source_drift[relative] = {"sidecar_sha256": expected_hash, "current_sha256": current_hash}
    if source_drift:
        diagnostic = {
            "component": component, "asset_path": glb_path.relative_to(ROOT).as_posix(),
            "metadata_path": sidecar_path.relative_to(ROOT).as_posix(),
            "sidecar_sources": dict(sources), "current_sources": current_sources,
            "source_drift": source_drift,
        }
        if source_diagnostics is not None:
            source_diagnostics.append(diagnostic)
        if enforce_current_sources:
            first = next(iter(source_drift))
            raise CaptureError(f"component {component} sidecar source hash is stale: {first}; rebuild the GLB")
    stats = {"nodes": actual["nodes"], "primitives": actual["primitives"],
             "triangles": actual["triangles"], "materials": actual["materials"],
             "images": len(actual["textures"])}
    if any(value <= 0 for value in stats.values()):
        raise CaptureError(f"component {component} has non-positive GLB statistics")
    relative_glb = glb_path.relative_to(ROOT).as_posix()
    relative_sidecar = sidecar_path.relative_to(ROOT).as_posix()
    return {
        "component": component, "path": relative_glb, "sha256": digest,
        "metadata_path": relative_sidecar, "metadata_sha256": sha256_file(sidecar_path),
        "stats": stats,
    }


def validate_asset_directory(assets_path: Path, required_components: tuple[str, ...],
                             *, formal: bool,
                             source_diagnostics: list[dict[str, Any]] | None = None) -> tuple[dict[str, dict[str, Any]], dict[str, Any]]:
    if not required_components or len(set(required_components)) != len(required_components) or any(
            component not in COMPONENTS for component in required_components):
        raise CaptureError("requested C component set is empty, duplicated, or unsupported")
    if formal and required_components != COMPONENTS:
        raise CaptureError("formal C must request all five components in canonical order")
    no_symlink_components(assets_path)
    assets_path = assets_path.resolve()
    if not assets_path.is_dir():
        raise CaptureError(f"C asset directory does not exist: {assets_path}")
    try:
        assets_path.relative_to(BUILD.resolve())
    except ValueError as exc:
        raise CaptureError("C assets must be kept under build/ so generated binary assets stay local and are not committed") from exc
    expected_names = {f"{name}.{suffix}" for name in COMPONENTS for suffix in ("glb", "json")}
    present_files: set[str] = set()
    for path in sorted(assets_path.rglob("*")):
        if path.is_symlink():
            raise CaptureError(f"C asset directory contains a symbolic link: {path}")
        if path.is_dir():
            raise CaptureError(f"C asset directory must be flat; unexpected subdirectory: {path}")
        if path.is_file():
            relative = path.relative_to(assets_path)
            if len(relative.parts) != 1 or relative.name not in expected_names:
                raise CaptureError(f"unexpected file in C asset directory: {relative.as_posix()}")
            present_files.add(relative.name)
    present_components = []
    for component in COMPONENTS:
        expected = {f"{component}.glb", f"{component}.json"}
        found = expected & present_files
        if found and found != expected:
            raise CaptureError(f"C component {component} must have both {component}.glb and {component}.json")
        if found:
            present_components.append(component)
    missing = [component for component in required_components if component not in present_components]
    if missing:
        raise CaptureError(f"C asset directory is missing component GLB/sidecar pair(s): {', '.join(missing)}")
    if formal and tuple(present_components) != COMPONENTS:
        raise CaptureError("formal C requires exactly all five components: " + ", ".join(COMPONENTS))
    if formal and present_files != expected_names:
        raise CaptureError("formal C asset directory must contain exactly the five GLBs and their five JSON sidecars")
    identities = {
        component: validate_component_asset(
            assets_path / f"{component}.glb", component, enforce_current_sources=formal,
            source_diagnostics=source_diagnostics)
        for component in required_components
    }
    tree_hash, files = sha256_tree(assets_path)
    return identities, {"path": assets_path.relative_to(ROOT).as_posix(), "sha256": tree_hash, "files": files}


def verify_reload_log(log_path: Path, component: str, initial: dict[str, Any],
                      reload_inputs: list[dict[str, Any]], snapshots_dir: Path) -> dict[str, Any]:
    try:
        text = log_path.read_text(encoding="utf-8")
    except (OSError, UnicodeDecodeError) as exc:
        raise CaptureError(f"cannot read native reload log {log_path}: {exc}") from exc

    def events(marker: str) -> list[dict[str, Any]]:
        parsed: list[dict[str, Any]] = []
        for line in text.splitlines():
            if marker not in line:
                continue
            try:
                value = json.loads(line.split(marker, 1)[1].strip())
            except json.JSONDecodeError as exc:
                raise CaptureError(f"invalid {marker} event in native reload log: {exc}") from exc
            if not isinstance(value, dict):
                raise CaptureError(f"{marker} native reload events must be JSON objects")
            parsed.append(value)
        return parsed

    def event_path(value: Any, label: str) -> Path:
        if not isinstance(value, str) or not value:
            raise CaptureError(f"native reload log {label} path is missing")
        path = Path(value)
        if not path.is_absolute():
            path = ROOT / path
        return path.resolve()

    reload_events = events("ASSET_RELOAD_JSON ")
    if len(reload_events) != len(reload_inputs) + 1:
        raise CaptureError(f"native reload log has {len(reload_events)} asset events, expected {len(reload_inputs) + 1}")
    active = {"component": component, "path": initial["runtime_path"],
              "sha256": initial["sha256"], "stats": initial["stats"]}
    first = reload_events[0]
    if (first.get("status") != "committed" or first.get("component") != component or
            event_path(first.get("path"), "initial asset") != Path(active["path"]).resolve() or
            first.get("sha256") != active["sha256"]):
        raise CaptureError("native reload log initial component identity does not match the validated GLB")
    for index, (item, event) in enumerate(zip(reload_inputs, reload_events[1:])):
        attempted_path = (ROOT / item["path"]).resolve()
        if (event.get("component") != component or
                event_path(event.get("path"), f"reload {index}") != attempted_path):
            raise CaptureError(f"native reload event {index} does not identify the attempted component/path")
        if item["valid_glb"]:
            active = {"component": component, "path": str(attempted_path),
                      "sha256": item["sha256"], "stats": item["stats"]}
            if event.get("status") != "committed":
                raise CaptureError(f"native reload event {index} failed to commit a valid GLB")
        else:
            if event.get("status") != "retained_previous":
                raise CaptureError(f"native reload event {index} did not retain the previous component after corrupt GLB")
            if not isinstance(event.get("error"), str) or not event["error"]:
                raise CaptureError(f"native reload event {index} lacks the failure reason for retained_previous")
        if event.get("sha256") != active["sha256"]:
            raise CaptureError(f"native reload event {index} active SHA does not match the committed/retained component")

    snapshot_events = events("RELOAD_SNAPSHOT_JSON ")
    if len(snapshot_events) != len(reload_inputs):
        raise CaptureError(f"native reload log has {len(snapshot_events)} snapshot events, expected {len(reload_inputs)}")
    for index, event in enumerate(snapshot_events):
        before = snapshots_dir / f"reload-{index:03d}-before.png"
        after = snapshots_dir / f"reload-{index:03d}-after.png"
        if (event.get("attempt") != index or
                event_path(event.get("before"), f"reload {index} before") != before.resolve(strict=False) or
                event_path(event.get("after"), f"reload {index} after") != after.resolve(strict=False)):
            raise CaptureError(f"native reload snapshot event {index} does not match the requested before/after paths")
    return {"component": component, "path": active["path"], "sha256": active["sha256"], "stats": active["stats"]}


def formal_required_ids(stage: str, defaults: dict[str, Any] | None) -> set[str]:
    required = set(FINAL_CAMERAS) | {"hero-2560"} | {f"path-{n:03d}" for n in PATH_FRAMES}
    if stage in ("B", "C"):
        required |= {f"hero-debug:{view}" for view in DEBUG_VIEWS}
        required |= {f"hero-effect:{effect}-off" for effect in EFFECTS}
        if defaults:
            for effect in OPTIONAL_EFFECTS:
                if defaults.get(EFFECT_FIELDS[effect]) is True:
                    required.add(f"hero-effect:{effect}-off")
            if defaults.get("point_glow") is False:
                required.add("hero-effect:point-glow-on")
    return required


def execute(args: argparse.Namespace) -> int:
    validate_args(args)
    build_stage_identity, baseline_source_hashes = verify_source_build_stage(args.stage, preview=args.preview)
    output = official_output_path(args.stage, args.output, args.preview)
    shots_input = (args.shots if args.shots.is_absolute() else ROOT / args.shots).absolute()
    no_symlink_components(shots_input)
    shots_path = shots_input.resolve()
    try:
        shots_path.relative_to(ROOT)
    except ValueError as exc:
        raise CaptureError("shots manifest must reside inside this repository") from exc
    shots, shots_hash, inputs = validate_shots(shots_path)
    geometry_source_relative = inputs["scene"].get("geometrySource")
    if not isinstance(geometry_source_relative, str) or Path(geometry_source_relative).is_absolute() or ".." in Path(geometry_source_relative).parts:
        raise CaptureError("shot scene.geometrySource must be a repository-relative source path")
    geometry_source_input = ROOT / geometry_source_relative
    no_symlink_components(geometry_source_input)
    geometry_source_path = geometry_source_input.resolve()
    try:
        geometry_source_path.relative_to(ROOT)
    except ValueError as exc:
        raise CaptureError("procedural geometry source must reside inside the repository") from exc
    if not geometry_source_path.is_file():
        raise CaptureError(f"procedural geometry source is missing: {geometry_source_path}")
    geometry_source_sha256 = sha256_file(geometry_source_path)
    width, height = parse_resolution(args, shots, preview=args.preview)
    if args.preview and args.camera == "path" and args.frame is not None and args.frame >= shots["path"]["frameCount"]:
        raise CaptureError(f"path frame must be within 0..{shots['path']['frameCount'] - 1}")
    if not args.preview and inputs["resolution"] != {"width": 1280, "height": 720} and inputs["resolution"] != [1280, 720]:
        raise CaptureError("formal frozen shot resolution must be 1280x720")
    binary = resolve_executable(args.stage, args.executable)
    binary_sha = sha256_file(binary)
    build_dir = binary.parent
    build_cache = validate_build_cache(build_dir, args.stage)
    current_git = git_info()
    baseline = None
    if args.stage == "A":
        baseline = git_commit_exists(args.baseline_commit)
        if baseline != args.baseline_commit:
            raise CaptureError("--baseline-commit must be a full 40-character Git id")
        if baseline != BASELINE_COMMIT:
            raise CaptureError(f"stage A is frozen to baseline {BASELINE_COMMIT}, not {baseline}")
    else:
        baseline = None
    assets_path: Path | None = None
    asset_version: dict[str, Any] | None = None
    asset_identity: list[dict[str, Any]] | None = None
    native_asset_identity: list[dict[str, Any]] | None = None
    asset_components: tuple[str, ...] | None = None
    reload_paths: list[Path] = []
    reload_snapshot_path: Path | None = None
    reload_asset_inputs: list[dict[str, Any]] = []
    asset_source_diagnostics: list[dict[str, Any]] = []
    if args.stage == "C":
        assets_input = (args.assets if args.assets.is_absolute() else ROOT / args.assets).absolute()
        no_symlink_components(assets_input)
        assets_path = assets_input.resolve(strict=False)
        if not args.preview and assets_path != (BUILD / "assets").resolve():
            raise CaptureError("formal C assets must use the frozen build/assets directory")
        asset_components = (args.component,) if args.component else COMPONENTS
        component_records, asset_version = validate_asset_directory(
            assets_path, asset_components, formal=not args.preview,
            source_diagnostics=asset_source_diagnostics)
        asset_identity = [component_records[name] for name in asset_components]
        native_asset_identity = [{**record, "runtime_path": str((ROOT / record["path"]).resolve())}
                                 for record in asset_identity]
        initial_identity = {item["component"]: item for item in native_asset_identity}
        for requested in args.reload:
            reload_input = (requested if requested.is_absolute() else ROOT / requested).absolute()
            no_symlink_components(reload_input)
            reload_path = reload_input.resolve(strict=False)
            if reload_path.name != f"{args.component}.glb" or not reload_path.is_file():
                raise CaptureError(f"C reload path must be an existing {args.component}.glb file: {reload_path}")
            try:
                reload_path.relative_to(BUILD.resolve())
            except ValueError as exc:
                raise CaptureError("C reload inputs must be kept under build/") from exc
            reload_sha = sha256_file(reload_path)
            try:
                inspect_glb(reload_path)
            except ValueError as exc:
                reload_record = None
                invalid_reason = str(exc)
            else:
                reload_record = validate_component_asset(
                    reload_path, args.component, enforce_current_sources=False,
                    source_diagnostics=asset_source_diagnostics)
                invalid_reason = None
                native_asset_identity.append({**reload_record, "runtime_path": str(reload_path)})
            reload_paths.append(reload_path)
            reload_asset_inputs.append({
                "component": args.component, "path": reload_path.relative_to(ROOT).as_posix(),
                "sha256": reload_sha, "valid_glb": reload_record is not None,
                "expected_status": "committed" if reload_record is not None else "retained_previous",
                "metadata_path": reload_record["metadata_path"] if reload_record else None,
                "metadata_sha256": reload_record["metadata_sha256"] if reload_record else None,
                "stats": reload_record["stats"] if reload_record else None,
                "invalid_reason": invalid_reason,
            })
        if args.reload_snapshots is not None:
            snapshots_input = (args.reload_snapshots if args.reload_snapshots.is_absolute()
                               else ROOT / args.reload_snapshots).absolute()
            no_symlink_components(snapshots_input)
            reload_snapshot_path = snapshots_input.resolve(strict=False)
            try:
                reload_snapshot_path.relative_to(BUILD.resolve())
            except ValueError as exc:
                raise CaptureError("--reload-snapshots must stay under build/") from exc
            try:
                reload_snapshot_path.relative_to(assets_path)
            except ValueError:
                pass
            else:
                raise CaptureError("--reload-snapshots must not be inside the asset input directory")
            try:
                assets_path.relative_to(reload_snapshot_path)
            except ValueError:
                pass
            else:
                raise CaptureError("--reload-snapshots must not be a parent of the asset input directory")
            try:
                reload_snapshot_path.relative_to(output)
            except ValueError:
                pass
            else:
                raise CaptureError("--reload-snapshots must not be inside the preview output directory")
            try:
                output.relative_to(reload_snapshot_path)
            except ValueError:
                pass
            else:
                raise CaptureError("--reload-snapshots must not be a parent of the preview output directory")
            if reload_snapshot_path.exists():
                if not reload_snapshot_path.is_dir() or any(reload_snapshot_path.iterdir()):
                    raise CaptureError("--reload-snapshots must be missing or an existing empty directory")
    prior = None if args.preview else validate_previous_stage(args.stage, inputs, shots_hash, baseline)
    if args.stage == "C" and prior is not None:
        verify_prior_runtime_environment(prior, RUNTIME_ENVIRONMENT)
    prior_scene_parameters = (prior_hero_scene_parameters(prior)
                              if args.stage == "B" and prior is not None else None)
    if prior is not None and args.stage in ("B", "C"):
        baseline = prior.get("baseline_commit")
    if args.stage == "B" and not args.preview and baseline != BASELINE_COMMIT:
        raise CaptureError("B requires A manifest with the frozen baseline commit")
    expected_binary_commit = current_git["commit"]
    if args.stage == "C" and prior is not None:
        if prior.get("executable", {}).get("sha256") != binary_sha:
            raise CaptureError("C must reuse the same archive-current Release binary as B")
        expected_binary_commit = prior.get("build_source_commit")
        if not isinstance(expected_binary_commit, str):
            raise CaptureError("completed B manifest lacks immutable build_source_commit")
    source_commit = expected_binary_commit
    if args.stage in ("B", "C") and source_commit == BASELINE_COMMIT:
        raise CaptureError("B/C build sourceCommit must identify the current renderer build, not the frozen A baseline label")
    actual_shaders = shader_hashes(build_dir, require_manifest=args.stage in ("B", "C"))
    if not actual_shaders:
        raise CaptureError(f"build contains no compiled SPIR-V shader artifacts: {build_dir / 'shaders'}")
    current_shader_sources = source_shader_hashes(args.stage)
    if args.stage == "C" and prior is not None:
        previous_hashes = prior.get("shader_hashes")
        if not isinstance(previous_hashes, dict) or not isinstance(previous_hashes.get("source"), dict):
            raise CaptureError("completed B manifest lacks source shader hashes")
        if previous_hashes.get("compiled") != actual_shaders:
            raise CaptureError("C compiled shader resources differ from the frozen B build")
        if previous_hashes["source"] != current_shader_sources:
            raise CaptureError("C render3d shader sources differ from the frozen B build")
        previous_geometry_sha = prior.get("geometry_source_sha256")
        if not isinstance(previous_geometry_sha, str):
            raise CaptureError("completed B manifest lacks geometry_source_sha256")
        if geometry_source_sha256 != previous_geometry_sha:
            raise CaptureError("C procedural geometry source differs from the frozen B build")
    recipe = command_recipe(args.stage)
    task_list = make_tasks(args.stage, shots, preview_camera=args.camera if args.preview else None,
                           preview_frame=args.frame, width=width, height=height,
                           preview_debug=args.debug, preview_disabled=args.disable,
                           preview_enabled=args.enable, preview_exposure=args.exposure)
    if args.dry_run:
        plan_tasks = list(task_list)
        conditional: list[dict[str, Any]] = []
        full_preview = args.preview and args.camera is None
        if (not args.preview or full_preview) and args.stage in ("B", "C"):
            plan_tasks.extend(task for task in variant_tasks({"point_glow": False, "fog": False},
                                                             width=width, height=height)
                              if not task["id"].startswith("hero-effect:point-glow-on"))
            for effect in OPTIONAL_EFFECTS:
                key = EFFECT_FIELDS[effect]
                optional = {"id": f"hero-effect:{effect}-off", "camera": "hero", "frame": 0,
                            "width": width, "height": height, "kind": "effect",
                            "variant": f"effect:{effect}-off", "debug": "final", "disabled": [effect], "exposure": None}
                conditional.append({"condition": f"render_settings.{key} is true",
                                    "argv": native_argv(binary, args.stage, shots_path, output, optional, assets_path, args.component,
                                                        reload_paths, reload_snapshot_path)})
            enabled = {"id": "hero-effect:point-glow-on", "camera": "hero", "frame": 0,
                       "width": width, "height": height, "kind": "effect", "variant": "effect:point-glow-on",
                       "debug": "final", "disabled": [], "enabled": ["point-glow"], "exposure": None}
            conditional.append({"condition": "render_settings.point_glow is false",
                                "argv": native_argv(binary, args.stage, shots_path, output, enabled, assets_path, args.component,
                                                    reload_paths, reload_snapshot_path)})
        planned = [native_argv(binary, args.stage, shots_path, output, task, assets_path, args.component,
                               reload_paths, reload_snapshot_path) for task in plan_tasks]
        print(json.dumps({"stage": args.stage, "output": str(output), "executable": str(binary),
                          "executable_sha256": binary_sha, "shots": str(shots_path), "shots_sha256": shots_hash,
                          "baseline_commit": baseline, "source_commit": current_git["commit"],
                          "build_source_commit": source_commit, "build_stage_identity": build_stage_identity,
                          "baseline_source_hashes": baseline_source_hashes,
                          "asset_source_diagnostics": asset_source_diagnostics,
                          "configure": recipe["configure"], "build": recipe["build"],
                          "orchestrator": [sys.executable, *sys.argv], "capture_argv": planned,
                          "conditional_capture_argv": conditional},
                         ensure_ascii=False, indent=2))
        return 0

    output.mkdir(parents=True, exist_ok=False)
    manifest: dict[str, Any] = {
        "schema_version": SCHEMA_VERSION,
        "status": "running",
        "stage": args.stage,
        "preview": bool(args.preview),
        "started_utc": utc_now(),
        "baseline_commit": baseline,
        "source_commit": current_git["commit"],
        "build_source_commit": source_commit,
        "build_stage_identity": build_stage_identity,
        "baseline_source_hashes": baseline_source_hashes,
        "worktree_diff_sha256": current_git["worktree_diff_sha256"],
        "worktree_status": current_git["worktree_status"],
        "executable": {"path": str(binary), "sha256": binary_sha, "build_dir": str(build_dir)},
        "shader_hashes": {},
        "compiled_shader_bytecode_hashes": actual_shaders,
        "geometry_source_sha256": geometry_source_sha256,
        "asset_version": asset_version,
        "asset_identity": asset_identity,
        "reload_asset_inputs": reload_asset_inputs,
        "reload_snapshot_directory": str(reload_snapshot_path.relative_to(ROOT)) if reload_snapshot_path else None,
        "camera_manifest": str(shots_path.relative_to(ROOT)),
        "camera_manifest_sha256": shots_hash,
        "scene_inputs": inputs,
        "render_settings": None,
        "config_sha256": None,
        "dimensions": {"width": width, "height": height},
        "fixed_step_hz": shots["path"]["fps"],
        "random_seed": shots["scene"].get("seed"),
        "equipment": {},
        "toolchain": {},
        "cmake_cache": build_cache,
        "runtime_environment": dict(RUNTIME_ENVIRONMENT),
        "commands": {**recipe, "capture": [], "orchestrator": [sys.executable, *sys.argv]},
        "runs": [],
        "captures": [],
        "unsupported_variants": [],
        "errors": [],
    }
    if args.stage == "C":
        manifest["asset_source_diagnostics"] = asset_source_diagnostics
    manifest_path = output / "manifest.json"
    atomic_json(manifest_path, manifest)
    try:
        manifest["equipment"] = build_equipment(output, build_dir)
        manifest["toolchain"] = manifest["equipment"].get("toolchain", {})
        manifest["equipment"]["validation"]["build_cache"] = manifest["cmake_cache"].get("WYRM_ENABLE_VALIDATION")
        if manifest["equipment"]["validation"]["enabled"]:
            raise CaptureError("official capture requires WYRM_ENABLE_VALIDATION=OFF")
        if prior is not None:
            prior_equipment = prior.get("equipment")
            current_equipment = runtime_equipment_identity(manifest["equipment"])
            if not isinstance(prior_equipment, dict) or canonical_json(runtime_equipment_identity(prior_equipment)) != canonical_json(current_equipment):
                raise CaptureError(f"runtime equipment/driver differs from completed stage {prior['stage']}")
        atomic_json(manifest_path, manifest)
        defaults: dict[str, Any] | None = None
        pending = list(task_list)
        index = 0
        while index < len(pending):
            task = pending[index]
            slug = task["id"].replace(":", "-")
            image = output / "captures" / f"{slug}.png"
            metadata_path = output / "metadata" / f"{slug}.json"
            raw_metadata_path = output / "metadata" / "native" / f"{slug}.json"
            image.parent.mkdir(parents=True, exist_ok=True)
            metadata_path.parent.mkdir(parents=True, exist_ok=True)
            run_index = len(manifest["runs"])
            log_path = write_run_log_path(output, run_index, task)
            argv = native_argv(binary, args.stage, shots_path, output, task, assets_path, args.component,
                               reload_paths, reload_snapshot_path)
            started = utc_now()
            run = run_logged(argv, log_path, env=clean_child_environment(), timeout=180)
            run_entry = {"id": task["id"], "argv": argv, "exit_code": run["exit_code"],
                         "log": str(log_path.relative_to(output)), "metadata": str(metadata_path.relative_to(output)),
                         "native_raw_metadata": str(raw_metadata_path.relative_to(output)),
                         "started_utc": started, "finished_utc": run["finished_utc"], "duration_seconds": run["duration_seconds"],
                         "log_sha256": sha256_file(log_path)}
            manifest["runs"].append(run_entry)
            manifest["commands"]["capture"].append(argv)
            atomic_json(manifest_path, manifest)
            if run["exit_code"] != 0:
                raise CaptureError(f"native capture {task['id']} failed with exit {run['exit_code']}; see {run_entry['log']}")
            expected_reload_identity = None
            if reload_paths:
                assert args.component is not None and reload_snapshot_path is not None
                expected_reload_identity = verify_reload_log(
                    log_path, args.component, initial_identity[args.component], reload_asset_inputs,
                    reload_snapshot_path / slug)
                run_entry["reload_events_verified"] = {
                    "attempts": len(reload_paths), "final_identity": expected_reload_identity,
                }
            raw_sidecar_sha = preserve_and_enrich_metadata(metadata_path, raw_metadata_path,
                                                           shots_hash=shots_hash, binary_hash=binary_sha,
                                                           compiled_shader_hashes=actual_shaders)
            run_entry["native_metadata_sha256"] = sha256_file(metadata_path)
            run_entry["native_raw_metadata_sha256"] = raw_sidecar_sha
            atomic_json(manifest_path, manifest)
            if not image.is_file():
                raise CaptureError(f"native capture {task['id']} exited successfully but did not write {image}")
            actual_dims = png_dimensions(image)
            if actual_dims != (task["width"], task["height"]):
                raise CaptureError(f"PNG dimensions for {task['id']} are {actual_dims}, expected {(task['width'], task['height'])}")
            task_defaults = defaults if args.stage in ("B", "C") and task["id"] != "hero" else None
            expected_camera_spec = shots["cameras"].get(task["camera"])
            if task["camera"] == "path":
                expected_camera_spec = next(
                    ({key: value for key, value in keyframe.items() if key != "frame"}
                     for keyframe in shots["path"]["keyframes"] if keyframe.get("frame") == task["frame"]),
                    None)
            metadata_obj, settings, config_hash = verify_native_metadata(
                metadata_path, stage=args.stage, camera=task["camera"], frame=task["frame"], width=task["width"], height=task["height"],
                shots_hash=shots_hash, binary_hash=binary_sha, source_commit=source_commit,
                source_shader_hashes=current_shader_sources, compiled_shader_hashes=actual_shaders,
                geometry_source_sha256=geometry_source_sha256, expected_camera_spec=expected_camera_spec,
                scene_data=inputs, debug=task.get("debug", "final"), disabled=task.get("disabled", []),
                enabled=task.get("enabled", []), exposure=task.get("exposure"), defaults=task_defaults,
                asset_identity=native_asset_identity, expected_asset_components=asset_components)
            if expected_reload_identity is not None and metadata_obj.get("assetIdentity") != expected_reload_identity:
                raise CaptureError("native assetIdentity does not reflect the ordered committed/retained reload sequence")
            native_geometry_sha = metadata_obj["buildIdentity"]["geometrySourceSha256"]
            if args.stage == "B" and prior_scene_parameters is not None:
                live_scene_parameters = metadata_obj.get("liveSceneParameters")
                if not isinstance(live_scene_parameters, dict) or not subset_matches(live_scene_parameters, prior_scene_parameters):
                    raise CaptureError("B live scene parameters differ from the actual A scene; renderer changes only are allowed")
                wrapper = metadata_obj.get("captureWrapper")
                if not isinstance(wrapper, dict):
                    raise CaptureError("capture wrapper metadata is missing")
                scene_sha = sha256_bytes(canonical_json(live_scene_parameters))
                baseline_scene_sha = sha256_bytes(canonical_json(prior_scene_parameters))
                wrapper["sceneEquivalence"] = {"status": "matched", "comparedStage": "A",
                                               "comparison": "A-fields-subset-equal",
                                               "geometrySourceSha256": native_geometry_sha,
                                               "baselineLiveSceneParametersSha256": baseline_scene_sha,
                                               "liveSceneParametersSha256": scene_sha}
                atomic_json(metadata_path, metadata_obj)
                run_entry["native_metadata_sha256"] = sha256_file(metadata_path)
                manifest["scene_equivalence"] = {"status": "matched", "compared_stage": "A",
                                                 "comparison": "A-fields-subset-equal",
                                                 "baseline_live_scene_parameters_sha256": baseline_scene_sha,
                                                 "live_scene_parameters_sha256": scene_sha,
                                                 "geometry_source_sha256": native_geometry_sha}
                atomic_json(manifest_path, manifest)
            if native_geometry_sha != manifest["geometry_source_sha256"]:
                raise CaptureError("procedural geometry source hash changed during capture")
            if args.stage == "B" and prior is not None and prior.get("geometry_source_sha256") != native_geometry_sha:
                raise CaptureError("B procedural geometry source differs from A; only renderer changes are allowed")
            shader_identity = {"source": current_shader_sources,
                               "compiled": metadata_obj["buildIdentity"]["compiledShaderHashes"]}
            if args.stage in ("B", "C"):
                if task["id"] == "hero":
                    defaults = settings
                    manifest["render_settings"] = settings
                    manifest["config_sha256"] = config_hash
                    manifest["shader_hashes"] = shader_identity
                    verify_prior_render_config(prior, settings, args.stage)
                elif not args.preview and (task["id"] in set(FINAL_CAMERAS) | {"hero-2560"} or task["id"].startswith("path-")):
                    if canonical_json(settings) != canonical_json(defaults):
                        raise CaptureError(f"default render_settings changed for final capture {task['id']}")
            elif task["id"] == "hero":
                manifest["render_settings"] = settings
                manifest["config_sha256"] = config_hash
                manifest["shader_hashes"] = shader_identity
            if args.preview and manifest["render_settings"] is None:
                manifest["render_settings"] = settings
                manifest["config_sha256"] = config_hash
                manifest["shader_hashes"] = shader_identity
            graph_info: dict[str, str] = {}
            if args.stage in ("B", "C"):
                graph_dump = metadata_obj.get("renderGraph")
                if not isinstance(graph_dump, str) or not graph_dump.strip():
                    raise CaptureError(f"native B/C metadata for {task['id']} is missing the actual renderGraph dump")
                try:
                    raw_metadata = json.loads(raw_metadata_path.read_text(encoding="utf-8"))
                except (OSError, UnicodeDecodeError, json.JSONDecodeError) as exc:
                    raise CaptureError(f"cannot read raw native metadata for {task['id']}: {exc}") from exc
                if not isinstance(raw_metadata, dict) or raw_metadata.get("renderGraph") != graph_dump:
                    raise CaptureError(f"renderGraph for {task['id']} differs between native and enriched metadata")
                if args.stage == "C" and raw_metadata.get("assetIdentity") != metadata_obj.get("assetIdentity"):
                    raise CaptureError(f"assetIdentity for {task['id']} differs between raw native and enriched metadata")
                try:
                    graph_obj = json.loads(graph_dump)
                except json.JSONDecodeError as exc:
                    raise CaptureError(f"native renderGraph for {task['id']} is invalid JSON: {exc}") from exc
                passes = graph_obj.get("passes") if isinstance(graph_obj, dict) else None
                if not isinstance(passes, list) or not passes or any(
                    not isinstance(stage, dict) or not isinstance(stage.get("label"), str) or not stage["label"]
                    for stage in passes
                ):
                    raise CaptureError(f"native renderGraph for {task['id']} lacks actual labeled passes")
                graph_path = output / "graphs" / f"{slug}.json"
                graph_path.parent.mkdir(parents=True, exist_ok=True)
                graph_bytes = graph_dump.encode("utf-8")
                graph_path.write_bytes(graph_bytes)
                graph_info = {"render_graph": str(graph_path.relative_to(output)),
                              "render_graph_sha256": sha256_bytes(graph_bytes)}
                run_entry.update(graph_info)
            reload_snapshot_records: list[dict[str, Any]] = []
            if reload_snapshot_path is not None:
                snapshot_dir = reload_snapshot_path / slug
                for attempt in range(len(reload_paths)):
                    for phase_name in ("before", "after"):
                        snapshot = snapshot_dir / f"reload-{attempt:03d}-{phase_name}.png"
                        if not snapshot.is_file():
                            raise CaptureError(f"native process did not write reload snapshot: {snapshot}")
                        snapshot_dims = png_dimensions(snapshot)
                        if snapshot_dims != (task["width"], task["height"]):
                            raise CaptureError(f"reload snapshot {snapshot} is {snapshot_dims}, expected {(task['width'], task['height'])}")
                        reload_snapshot_records.append({
                            "attempt": attempt, "phase": phase_name,
                            "file": str(snapshot.relative_to(ROOT)), "sha256": sha256_file(snapshot),
                        })
            capture = {"id": task["id"], "camera": task["camera"], "frame": task["frame"],
                       "width": task["width"], "height": task["height"], "kind": task["kind"],
                       "variant": task["variant"], "file": str(image.relative_to(output)), "sha256": sha256_file(image),
                       "native_metadata": str(metadata_path.relative_to(output)),
                       "native_metadata_sha256": sha256_file(metadata_path),
                       "native_raw_metadata": str(raw_metadata_path.relative_to(output)),
                       "native_raw_metadata_sha256": raw_sidecar_sha,
                       "run_log": str(log_path.relative_to(output)), "run_log_sha256": sha256_file(log_path),
                       "config_sha256": config_hash, "asset_identity": metadata_obj.get("assetIdentity"),
                       "reload_snapshots": reload_snapshot_records}
            capture.update(graph_info)
            manifest["captures"].append(capture)
            atomic_json(manifest_path, manifest)
            if task["id"] == "hero" and args.stage in ("B", "C") and (not args.preview or args.camera is None):
                assert defaults is not None
                pending.extend(variant_tasks(defaults, width=width, height=height))
            index += 1
        if sha256_file(binary) != binary_sha:
            raise CaptureError("capture executable changed during the stage invocation")
        if sha256_file(shots_path) != shots_hash:
            raise CaptureError("shot manifest changed during the stage invocation")
        after_git = git_info()
        if after_git["commit"] != current_git["commit"] or after_git["worktree_diff_sha256"] != current_git["worktree_diff_sha256"]:
            raise CaptureError("Git revision/worktree changed during the stage invocation")
        if sha256_bytes(canonical_json(shader_hashes(build_dir, require_manifest=args.stage in ("B", "C")))) != sha256_bytes(canonical_json(actual_shaders)):
            raise CaptureError("compiled shader resources changed during the stage invocation")
        if sha256_file(geometry_source_path) != geometry_source_sha256:
            raise CaptureError("procedural geometry source changed during the stage invocation")
        if source_shader_hashes(args.stage) != current_shader_sources:
            raise CaptureError("render3d Slang sources changed during the stage invocation")
        if assets_path is not None:
            after_assets_hash, _ = sha256_tree(assets_path)
            if after_assets_hash != asset_version["sha256"]:
                raise CaptureError("C asset inputs changed during the stage invocation")
        for item in reload_asset_inputs:
            reload_path = ROOT / item["path"]
            no_symlink_components(reload_path)
            if not reload_path.is_file() or sha256_file(reload_path) != item["sha256"]:
                raise CaptureError(f"C reload input changed during capture: {reload_path}")
            if item["valid_glb"]:
                component = item["component"]
                reload_record = validate_component_asset(
                    reload_path, component, enforce_current_sources=False)
                if (reload_record["metadata_sha256"] != item["metadata_sha256"] or
                        reload_record["stats"] != item["stats"]):
                    raise CaptureError(f"C reload metadata changed during capture: {reload_path}")
            else:
                try:
                    inspect_glb(reload_path)
                except ValueError:
                    pass
                else:
                    raise CaptureError(f"corrupt C reload input became a valid GLB during capture: {reload_path}")
        if args.preview:
            # Preview manifests are intentionally noncanonical and never satisfy report coverage.
            manifest["status"] = "preview"
        else:
            required = formal_required_ids(args.stage, defaults)
            present = {entry["id"] for entry in manifest["captures"]}
            missing = sorted(required - present)
            if missing:
                raise CaptureError(f"formal stage is missing required capture IDs: {', '.join(missing)}")
            if args.stage == "C" and prior is not None:
                if prior.get("executable", {}).get("sha256") != binary_sha:
                    raise CaptureError("C must reuse the same archive-current Release binary as B")
                if canonical_json(prior.get("shader_hashes")) != canonical_json(manifest.get("shader_hashes")):
                    raise CaptureError("C shader hashes differ from B")
            manifest["status"] = "passed"
        manifest["finished_utc"] = utc_now()
        atomic_json(manifest_path, manifest)
        return 0
    except Exception as exc:
        manifest["status"] = "failed"
        manifest["finished_utc"] = utc_now()
        manifest["errors"].append({"type": type(exc).__name__, "message": str(exc)})
        atomic_json(manifest_path, manifest)
        if isinstance(exc, CaptureError):
            raise
        raise CaptureError(f"capture pipeline failed: {exc}\n{traceback.format_exc()}") from exc


def main(argv: list[str] | None = None) -> int:
    ap = parser()
    args = ap.parse_args(argv)
    try:
        return execute(args)
    except CaptureError as exc:
        print(f"capture.py: error: {exc}", file=sys.stderr)
        return 2
    except Exception as exc:
        print(f"capture.py: unexpected error: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
