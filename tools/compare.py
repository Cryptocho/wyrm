#!/usr/bin/env python3
"""Validate Sun Archive A/B/C evidence and build a self-contained offline report."""
from __future__ import annotations

import argparse
import hashlib
import html
import json
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
from datetime import datetime, timezone
from pathlib import Path, PurePosixPath
from typing import Any
from urllib.parse import quote

try:
    from PIL import Image, ImageChops, ImageStat
except ImportError as exc:  # pragma: no cover - the repository uv environment provides Pillow
    raise SystemExit("Pillow is required; run this tool with build/venv/bin/python") from exc
try:
    import numpy as np
except ImportError as exc:  # pragma: no cover - the repository uv environment provides NumPy
    raise SystemExit("NumPy is required; run this tool with build/venv/bin/python") from exc

SCHEMA_VERSION = 1
STAGES = ("A", "B", "C")
BASELINE_A_COMMIT = "c19a934cc6a206b9f3f67ab9df1a6753e5634756"
NATIVE_NUMBER_ABS_TOLERANCE = 5e-8
FINAL_STILLS = {"hero": (1280, 720), "detail": (1280, 720), "ground": (1280, 720), "reverse": (1280, 720)}
PATH_FRAMES = (0, 120, 240, 360, 479)
MOTION_VIDEO_RGB_MAE_TOLERANCE = 3.0
EFFECTS = ("ibl", "ao", "volume", "bloom", "aa")
DEBUG_VIEWS = ("linear", "normal", "roughness", "depth", "shadow", "ao", "bloom", "metallic", "albedo")
TEST_IDS = tuple(f"T{i:02d}" for i in range(1, 9))
ASSET_COMPONENTS = ("meridian", "orbits", "shrine", "arcade", "dressing")
ASSET_STAT_FIELDS = ("nodes", "primitives", "triangles", "materials", "images")
REPOSITORY_ROOT = Path(__file__).resolve().parents[1]
EVALUATIONS = {
    "V01": "暖白核心与交错金环成为第一视觉焦点，环形轮廓清楚可读",
    "V02": "基座、旗帜与残拱能在主体之后被辨认",
    "V03": "远塔与星空维持较弱亮度层级",
    "V04": "金属高光随视角改变，暗面仍可见环境反射",
    "V05": "石材、黄铜与布料通过反光形态区分",
    "V06": "核心亮芯、暖色边缘与克制的溢光层次成立",
    "V07": "环经过核心前方时轮廓仍然可读",
    "V08": "灯座附近地砖可见局部受光",
    "V09": "夜景保留暗部细节，避免过量雾、眩光、纯白和暗角",
}
IGNORE_PATH_PARTS = {"output", "outputs", "screenshot", "screenshots", "file", "path", "log", "logs", "timestamp", "started_utc", "finished_utc", "generated_at"}


class ReportError(Exception):
    pass


def now_utc() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="seconds").replace("+00:00", "Z")


def canonical_json(value: Any) -> bytes:
    return json.dumps(value, sort_keys=True, separators=(",", ":"), ensure_ascii=False, allow_nan=False).encode("utf-8")


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def load_json(path: Path, label: str) -> Any:
    try:
        with path.open("r", encoding="utf-8") as stream:
            return json.load(stream, parse_constant=lambda value: (_ for _ in ()).throw(ValueError(f"invalid numeric constant {value}")))
    except FileNotFoundError as exc:
        raise ReportError(f"missing required input {label}: {path}") from exc
    except (OSError, UnicodeError, json.JSONDecodeError, ValueError) as exc:
        raise ReportError(f"cannot parse {label} {path}: {exc}") from exc


def json_object(value: Any, label: str) -> dict[str, Any]:
    if not isinstance(value, dict):
        raise ReportError(f"{label} must be a JSON object")
    return value


def is_sha(value: Any) -> bool:
    return isinstance(value, str) and re.fullmatch(r"[0-9a-fA-F]{64}", value) is not None


def is_git_commit(value: Any) -> bool:
    return isinstance(value, str) and re.fullmatch(r"[0-9a-fA-F]{40}", value) is not None


def secure_path(base: Path, raw: Any, label: str, *, required: bool = True) -> Path | None:
    if raw is None or raw == "":
        if required:
            raise ReportError(f"{label} must name a relative file")
        return None
    if not isinstance(raw, str):
        raise ReportError(f"{label} must be a relative path string")
    candidate = Path(raw)
    if candidate.is_absolute() or ".." in candidate.parts:
        raise ReportError(f"{label} escapes its evidence root: {raw!r}")
    root = base.resolve()
    resolved = (root / candidate).resolve(strict=False)
    try:
        resolved.relative_to(root)
    except ValueError as exc:
        raise ReportError(f"{label} escapes its evidence root through a symlink: {raw!r}") from exc
    if required and not resolved.is_file():
        raise ReportError(f"{label} does not exist or is not a file: {raw}")
    return resolved

def secure_repository_directory(raw: Any, label: str) -> Path:
    if not isinstance(raw, str) or not raw:
        raise ReportError(f"{label} must be a repository-relative directory")
    candidate = PurePosixPath(raw)
    if candidate.is_absolute() or ".." in candidate.parts or "\\" in raw:
        raise ReportError(f"{label} escapes the repository: {raw!r}")
    root = REPOSITORY_ROOT.resolve()
    current = root
    for part in candidate.parts:
        current = current / part
        if current.is_symlink():
            raise ReportError(f"{label} contains a symlink: {current}")
    try:
        resolved = current.resolve(strict=True)
        resolved.relative_to(root)
    except (OSError, ValueError) as exc:
        raise ReportError(f"{label} is missing or escapes the repository: {raw!r}") from exc
    if not resolved.is_dir():
        raise ReportError(f"{label} is not a directory: {raw!r}")
    return resolved


def validate_asset_evidence(stage: str, manifest: dict[str, Any], output: Path,
                            errors: list[str]) -> list[dict[str, Any]]:
    if stage != "C":
        if manifest.get("asset_identity") not in (None, [], {}):
            errors.append(f"{stage}/manifest.json must not declare C asset_identity")
        return []
    context = "C/manifest.json"
    version = manifest.get("asset_version")
    if not isinstance(version, dict):
        errors.append(f"{context} asset_version must describe the complete C asset tree")
        return []
    if version.get("path") != "build/assets":
        errors.append(f"{context} asset_version.path must be exactly 'build/assets'")
    try:
        assets_dir = secure_repository_directory(version.get("path"), f"{context} asset directory")
    except ReportError as exc:
        errors.append(str(exc))
        return []

    actual_files: list[dict[str, Any]] = []
    for path in sorted(assets_dir.rglob("*")):
        if path.is_symlink():
            errors.append(f"{context} asset tree contains a symlink: {path.relative_to(assets_dir).as_posix()}")
            continue
        if path.is_file():
            actual_files.append({"path": path.relative_to(assets_dir).as_posix(),
                                 "size": path.stat().st_size, "sha256": sha256_file(path)})
    expected_all_files = {
        f"{component}.{suffix}"
        for component in ASSET_COMPONENTS
        for suffix in ("glb", "json")
    }
    listed_files = version.get("files")
    if not isinstance(listed_files, list):
        errors.append(f"{context} asset_version.files must be an array")
        listed_files = []
    seen_paths: set[str] = set()
    clean_listed: list[dict[str, Any]] = []
    for index, item in enumerate(listed_files):
        item_context = f"{context} asset_version.files[{index}]"
        if not isinstance(item, dict) or set(item) != {"path", "size", "sha256"}:
            errors.append(f"{item_context} must contain only path, size and sha256")
            continue
        name = item.get("path")
        if not isinstance(name, str) or PurePosixPath(name).as_posix() != name or "\\" in name or name in ("", ".") or ".." in PurePosixPath(name).parts:
            errors.append(f"{item_context}.path must be a safe relative path")
            continue
        if name in seen_paths:
            errors.append(f"{item_context} duplicates asset path {name!r}")
        seen_paths.add(name)
        size, checksum = item.get("size"), item.get("sha256")
        if not isinstance(size, int) or isinstance(size, bool) or size < 0:
            errors.append(f"{item_context}.size must be a non-negative integer")
        if not is_sha(checksum):
            errors.append(f"{item_context}.sha256 must be a SHA-256 digest")
        clean_listed.append({"path": name, "size": size, "sha256": checksum.lower() if is_sha(checksum) else checksum})
    if manifest.get("status") == "passed" and seen_paths != expected_all_files:
        errors.append(f"{context} formal asset tree must contain exactly the five named GLBs and five JSON sidecars")
    if [row.get("path") for row in clean_listed] != sorted(row.get("path") for row in clean_listed):
        errors.append(f"{context} asset_version.files must be sorted by path")
    if clean_listed != actual_files:
        errors.append(f"{context} asset_version.files do not match actual build/assets bytes")
    tree_hash = sha256_bytes(canonical_json(actual_files)) if actual_files else None
    if not is_sha(version.get("sha256")) or version.get("sha256", "").lower() != tree_hash:
        errors.append(f"{context} asset_version.sha256 does not match the canonical actual asset tree")

    raw_identity = manifest.get("asset_identity")
    if isinstance(raw_identity, list):
        identities = raw_identity
    elif isinstance(raw_identity, dict):
        identities = [raw_identity]
    else:
        identities = []
        errors.append(f"{context} asset_identity must be a canonical array (or one C preview record)")
    identity_components = [
        item.get("component") for item in identities if isinstance(item, dict)
    ]
    if manifest.get("status") == "passed" and identity_components != list(ASSET_COMPONENTS):
        errors.append(f"{context} formal asset_identity must list all five components in canonical order")
    if len(identity_components) != len(set(identity_components)):
        errors.append(f"{context} asset_identity contains duplicate components")
    if any(component not in ASSET_COMPONENTS for component in identity_components):
        errors.append(f"{context} asset_identity contains an unknown component")

    actual_by_path = {item["path"]: item for item in actual_files}
    report_records: list[dict[str, Any]] = []
    for component in ASSET_COMPONENTS:
        glb_name, metadata_name = f"{component}.glb", f"{component}.json"
        glb_record, metadata_record = actual_by_path.get(glb_name), actual_by_path.get(metadata_name)
        if not glb_record or not metadata_record:
            if manifest.get("status") == "passed":
                errors.append(f"{context} asset tree lacks {component}.glb or {component}.json")
            continue
        sidecar_path = assets_dir / metadata_name
        try:
            sidecar = json_object(load_json(sidecar_path, f"C asset metadata {component}"), f"C asset metadata {component}")
        except ReportError as exc:
            errors.append(str(exc))
            continue
        glb_path = assets_dir / glb_name
        textures = sidecar.get("textures")
        if (type(sidecar.get("version")) is not int or sidecar.get("version") != 1
                or sidecar.get("component") != component or sidecar.get("file") != glb_name
                or sidecar.get("sha256") != glb_record["sha256"]
                or sidecar.get("bytes") != glb_record["size"]):
            errors.append(f"C asset metadata {component} does not identify the exact GLB bytes")
        if not isinstance(textures, list):
            errors.append(f"C asset metadata {component}.textures must be an array")
            textures = []
        stats = {key: sidecar.get(key) for key in ASSET_STAT_FIELDS if key != "images"}
        stats["images"] = len(textures)
        if any(not isinstance(value, int) or isinstance(value, bool) or value < 0 for value in stats.values()):
            errors.append(f"C asset metadata {component} has incomplete or invalid statistics")
        for identity in identities:
            if not isinstance(identity, dict) or identity.get("component") != component:
                continue
            if identity.get("path") != f"build/assets/{glb_name}":
                errors.append(f"C asset_identity {component}.path must identify its canonical GLB")
            if identity.get("metadata_path") != f"build/assets/{metadata_name}":
                errors.append(f"C asset_identity {component}.metadata_path must identify its JSON sidecar")
            if identity.get("sha256") != glb_record["sha256"]:
                errors.append(f"C asset_identity {component}.sha256 disagrees with the GLB bytes")
            if identity.get("metadata_sha256") != metadata_record["sha256"]:
                errors.append(f"C asset_identity {component}.metadata_sha256 disagrees with the sidecar bytes")
            identity_stats = identity.get("stats")
            if not isinstance(identity_stats, dict) or set(identity_stats) != set(ASSET_STAT_FIELDS):
                errors.append(f"C asset_identity {component}.stats must contain the five required counts")
            elif identity_stats != stats:
                errors.append(f"C asset_identity {component}.stats disagrees with its JSON sidecar")
            reload_candidates = identity.get("reload_candidates", [])
            if not isinstance(reload_candidates, list):
                errors.append(f"C asset_identity {component}.reload_candidates must be an array")
        report_records.append({
            "component": component,
            "path": f"build/assets/{glb_name}",
            "sha256": glb_record["sha256"],
            "metadata_path": f"build/assets/{metadata_name}",
            "metadata_sha256": metadata_record["sha256"],
            "stats": stats,
            "path_url": rel_url(glb_path, output),
            "metadata_url": rel_url(sidecar_path, output),
        })
    return [item for item in report_records if item["component"] in identity_components]


def validate_native_asset_identity(stage: str, status: Any, metadata: dict[str, Any],
                                   raw_metadata: dict[str, Any], capture: dict[str, Any],
                                   expected_assets: list[dict[str, Any]], context: str,
                                   errors: list[str]) -> None:
    actual = metadata.get("assetIdentity")
    if stage != "C":
        if actual is not None:
            errors.append(f"{context} non-C native metadata unexpectedly reports assetIdentity")
        return
    if raw_metadata.get("assetIdentity") != actual:
        errors.append(f"{context} enriched assetIdentity differs from the untouched native sidecar")
    if capture.get("asset_identity") != actual:
        errors.append(f"{context} captures[].asset_identity disagrees with native assetIdentity")
    if status == "passed":
        if not isinstance(actual, list) or len(actual) != len(ASSET_COMPONENTS):
            errors.append(f"{context} formal C native assetIdentity must be an array of five loaded assets")
            return
        actual_records = actual
    else:
        actual_records = actual if isinstance(actual, list) else [actual] if isinstance(actual, dict) else []
    expected_by_component = {item["component"]: item for item in expected_assets}
    actual_components = []
    for index, record in enumerate(actual_records):
        if not isinstance(record, dict):
            errors.append(f"{context} native assetIdentity[{index}] must be an object")
            continue
        component = record.get("component")
        actual_components.append(component)
        expected = expected_by_component.get(component)
        if expected is None:
            errors.append(f"{context} native assetIdentity names an undeclared component {component!r}")
            continue
        expected_path = str((REPOSITORY_ROOT / expected["path"]).resolve())
        if record.get("path") != expected_path:
            errors.append(f"{context} native assetIdentity {component}.path must be the normalized loaded GLB path")
        if record.get("sha256") != expected["sha256"]:
            errors.append(f"{context} native assetIdentity {component}.sha256 disagrees with manifest asset_identity")
        if record.get("stats") != expected["stats"]:
            errors.append(f"{context} native assetIdentity {component}.stats disagrees with validated asset metadata")
    if status == "passed" and actual_components != list(ASSET_COMPONENTS):
        errors.append(f"{context} native assetIdentity components are not in canonical order")


def rel_url(source: Path, output: Path) -> str:
    return quote(Path(os.path.relpath(source, output)).as_posix(), safe="/._-~:@")

def motion_png_signature(path: Path, label: str, errors: list[str]) -> dict[str, Any] | None:
    try:
        with Image.open(path) as image:
            image_format = image.format
            image.load()
            rgba = image.convert("RGBA")
            signature = {
                "width": rgba.width,
                "height": rgba.height,
                "rgba_sha256": sha256_bytes(rgba.tobytes()),
            }
    except (OSError, ValueError) as exc:
        errors.append(f"{label} is not a readable PNG: {exc}")
        return None
    if image_format != "PNG":
        errors.append(f"{label} is {image_format}, expected PNG")
    if (signature["width"], signature["height"]) != (1280, 720):
        errors.append(f"{label} must be 1280x720")
    return signature


def validate_motion_receipt_identity(stage: str, receipt: dict[str, Any],
                                     manifest_entry: dict[str, Any], errors: list[str]) -> None:
    manifest = manifest_entry["manifest"]
    if receipt.get("schema") != "wyrm.motion-capture.v1" or receipt.get("stage") != stage:
        errors.append(f"{stage} motion capture receipt schema/stage is invalid")
    if receipt.get("status") != "success":
        errors.append(f"{stage} motion capture receipt status must be 'success', got {receipt.get('status')!r}")
    git = receipt.get("git")
    receipt_commit = git.get("commit") if isinstance(git, dict) else None
    for field in ("source_commit", "build_source_commit"):
        expected_commit = manifest.get(field)
        if (not is_git_commit(receipt_commit) or not is_git_commit(expected_commit)
                or receipt_commit.lower() != expected_commit.lower()):
            errors.append(f"{stage} motion receipt commit disagrees with manifest {field}")
    executable = manifest.get("executable") if isinstance(manifest.get("executable"), dict) else {}
    receipt_executable = receipt.get("executable")
    if (not isinstance(receipt_executable, dict)
            or not is_sha(executable.get("sha256"))
            or not is_sha(receipt_executable.get("sha256"))
            or receipt_executable["sha256"].lower() != executable["sha256"].lower()):
        errors.append(f"{stage} motion receipt executable hash disagrees with manifest")
    shots = receipt.get("shots")
    expected_shots = manifest.get("camera_manifest_sha256")
    if not isinstance(shots, dict) or not is_sha(expected_shots):
        errors.append(f"{stage} motion receipt shots identity is missing")
    else:
        before = shots.get("sha256_before", shots.get("sha256"))
        after = shots.get("sha256_after", shots.get("sha256"))
        if not is_sha(before) or before.lower() != expected_shots.lower():
            errors.append(f"{stage} motion receipt shots hash disagrees with manifest")
        if not is_sha(after) or after.lower() != expected_shots.lower():
            errors.append(f"{stage} motion receipt shots after-hash disagrees with manifest")
    if stage in ("B", "C"):
        expected_compiled = (manifest.get("shader_hashes") or {}).get("compiled")
        if receipt.get("compiled_shader_hashes") != expected_compiled:
            errors.append(f"{stage} motion receipt compiled shader hashes disagree with manifest")


def validate_motion_still_receipt(stage: str, stage_dir: Path, receipt: dict[str, Any],
                                  manifest_entry: dict[str, Any], errors: list[str]) -> None:
    if type(receipt.get("frame_count")) is not int or receipt.get("frame_count") != 480:
        errors.append(f"{stage} motion receipt frame_count must be 480")
    frame_size = receipt.get("frame_size")
    if (not isinstance(frame_size, dict) or type(frame_size.get("width")) is not int
            or type(frame_size.get("height")) is not int
            or (frame_size.get("width"), frame_size.get("height")) != (1280, 720)):
        errors.append(f"{stage} motion receipt frame_size must be 1280x720")
    preserved_paths = receipt.get("preserved_landmark_pngs")
    if (not isinstance(preserved_paths, list) or len(preserved_paths) != len(PATH_FRAMES)
            or any(not isinstance(path, str) or not path for path in preserved_paths)):
        errors.append(f"{stage} motion receipt must record all five preserved landmark PNGs")
        preserved_paths = []
    stills = receipt.get("official_still_comparison")
    if not isinstance(stills, dict):
        errors.append(f"{stage} motion receipt official still comparison is missing")
        stills = {}
    if stills.get("status") != "match" or stills.get("missing_capture_ids") != []:
        errors.append(f"{stage} motion receipt official still comparison must match every landmark")
    manifest_path = manifest_entry.get("manifest_path")
    comparison_manifest_sha = stills.get("official_manifest_sha256")
    if (not isinstance(manifest_path, Path) or not manifest_path.is_file()
            or not is_sha(comparison_manifest_sha)
            or sha256_file(manifest_path) != comparison_manifest_sha.lower()):
        errors.append(f"{stage} motion receipt official still comparison manifest hash is invalid")
    rows = stills.get("comparisons")
    row_by_frame: dict[int, dict[str, Any]] = {}
    if not isinstance(rows, list):
        errors.append(f"{stage} motion receipt official still comparisons must be a list")
        rows = []
    for row in rows:
        if not isinstance(row, dict) or type(row.get("frame")) is not int:
            errors.append(f"{stage} motion receipt official still comparison row is invalid")
            continue
        if row["frame"] in row_by_frame:
            errors.append(f"{stage} motion receipt duplicates official still frame {row['frame']}")
        row_by_frame[row["frame"]] = row
    if set(row_by_frame) != set(PATH_FRAMES):
        errors.append(f"{stage} motion receipt official still comparisons must cover frames 0, 120, 240, 360, and 479")

    captures = manifest_entry.get("captures", {})
    for index, frame in enumerate(PATH_FRAMES):
        try:
            frame_path = secure_path(stage_dir, f"motion/frames/frame_{frame:03d}.png",
                                     f"{stage} motion landmark frame {frame}", required=False)
        except ReportError as exc:
            errors.append(str(exc))
            frame_path = None
        if frame_path is None or not frame_path.is_file():
            errors.append(f"{stage} motion landmark frame {frame} is missing")
            continue
        row = row_by_frame.get(frame)
        if index >= len(preserved_paths) or row is None:
            continue
        if row.get("id") != f"path-{frame:03d}" or row.get("preserved_png") != preserved_paths[index]:
            errors.append(f"{stage} motion receipt preserved landmark path is inconsistent at frame {frame}")
        capture = captures.get((f"path-{frame:03d}", "final")) if isinstance(captures, dict) else None
        if not isinstance(capture, dict):
            errors.append(f"{stage} manifest lacks official landmark capture path-{frame:03d}")
            continue
        official_path = capture.get("_image_path")
        expected_sha = capture.get("sha256")
        if not isinstance(official_path, Path) or not official_path.is_file():
            errors.append(f"{stage} official landmark PNG path-{frame:03d} is missing")
            continue
        if (not isinstance(row.get("official_png"), str)
                or Path(row["official_png"]).name != Path(str(capture.get("file", ""))).name):
            errors.append(f"{stage} motion receipt official PNG path disagrees at frame {frame}")
        if (not is_sha(expected_sha)
                or row.get("official_manifest_sha256") != expected_sha.lower()
                or row.get("official_file_sha256") != expected_sha.lower()):
            errors.append(f"{stage} motion receipt official PNG hash disagrees at frame {frame}")
        if row.get("pixel_identical") is not True:
            errors.append(f"{stage} motion receipt official landmark pixels differ at frame {frame}")
        preserved_signature = motion_png_signature(
            frame_path, f"{stage} motion landmark frame {frame}", errors)
        official_signature = motion_png_signature(
            official_path, f"{stage} official landmark PNG path-{frame:03d}", errors)
        for name, actual_signature in (
                ("preserved_pixels", preserved_signature),
                ("official_pixels", official_signature)):
            recorded_signature = row.get(name)
            if (actual_signature is None or not isinstance(recorded_signature, dict)
                    or recorded_signature.get("width") != actual_signature["width"]
                    or recorded_signature.get("height") != actual_signature["height"]
                    or recorded_signature.get("rgba_sha256") != actual_signature["rgba_sha256"]):
                errors.append(f"{stage} motion receipt {name} disagrees with actual PNG at frame {frame}")
        if (preserved_signature is not None and official_signature is not None
                and preserved_signature != official_signature):
            errors.append(f"{stage} motion landmark pixels do not match official frame {frame}")


def validate_motion_video(stage: str, video_path: Path, manifest_entry: dict[str, Any],
                          errors: list[str]) -> None:
    ffprobe = shutil.which("ffprobe")
    if ffprobe is None:
        errors.append(f"{stage} motion validation requires ffprobe")
        return
    try:
        probe_result = subprocess.run(
            [ffprobe, "-v", "error", "-select_streams", "v:0", "-count_frames",
             "-show_entries", "format=format_name:stream=codec_name,width,height,r_frame_rate,nb_read_frames",
             "-of", "json", str(video_path)],
            capture_output=True, text=True, timeout=120, check=False,
        )
    except (OSError, subprocess.TimeoutExpired) as exc:
        errors.append(f"{stage} motion ffprobe could not inspect the MP4: {exc}")
        return
    if probe_result.returncode != 0:
        errors.append(f"{stage} motion ffprobe failed: {probe_result.stderr.strip()[:240]}")
        return
    try:
        actual_probe = json.loads(probe_result.stdout)
    except (json.JSONDecodeError, ValueError) as exc:
        errors.append(f"{stage} motion ffprobe returned invalid JSON: {exc}")
        return
    if not isinstance(actual_probe, dict):
        errors.append(f"{stage} motion ffprobe result must be a JSON object")
        return
    video_streams = actual_probe.get("streams")
    stream = next((item for item in video_streams if isinstance(item, dict)), None) if isinstance(video_streams, list) else None
    format_info = actual_probe.get("format") if isinstance(actual_probe.get("format"), dict) else {}
    format_name = format_info.get("format_name")
    if not isinstance(format_name, str) or "mp4" not in format_name.split(","):
        errors.append(f"{stage} motion video is not an MP4 container")
    if (stream is None or stream.get("codec_name") != "h264"
            or stream.get("width") != 1280 or stream.get("height") != 720
            or stream.get("r_frame_rate") != "60/1"
            or str(stream.get("nb_read_frames")) != "480"):
        errors.append(f"{stage} motion MP4 must probe as H.264, 480 frames at 1280x720 and 60 Hz")

    sidecar_path = video_path.with_name(video_path.name + ".ffprobe.json")
    if sidecar_path.is_file():
        try:
            sidecar = json_object(load_json(sidecar_path, f"{stage} motion ffprobe sidecar"),
                                  f"{stage} motion ffprobe sidecar")
            sidecar_streams = sidecar.get("streams")
            sidecar_stream = next((item for item in sidecar_streams if isinstance(item, dict)), None) if isinstance(sidecar_streams, list) else None
            if stream is not None and sidecar_stream is not None:
                for field in ("codec_name", "width", "height", "r_frame_rate", "nb_read_frames"):
                    if str(sidecar_stream.get(field)) != str(stream.get(field)):
                        errors.append(f"{stage} motion ffprobe sidecar disagrees with the actual MP4 ({field})")
                        break
            else:
                errors.append(f"{stage} motion ffprobe sidecar has no video stream")
        except ReportError as exc:
            errors.append(str(exc))

    ffmpeg = shutil.which("ffmpeg")
    if ffmpeg is None:
        errors.append(f"{stage} motion validation requires ffmpeg")
        return
    capture_records = manifest_entry.get("captures", {})
    with tempfile.TemporaryDirectory(prefix="wyrm-motion-") as temporary:
        output_pattern = str(Path(temporary) / "landmark-%02d.png")
        selection = "select='eq(n,0)+eq(n,120)+eq(n,240)+eq(n,360)+eq(n,479)'"
        try:
            decode_result = subprocess.run(
                [ffmpeg, "-hide_banner", "-loglevel", "error", "-i", str(video_path),
                 "-map", "0:v:0", "-vf", selection, "-vsync", "0", "-start_number", "0",
                 "-frames:v", "5", output_pattern],
                capture_output=True, text=True, timeout=120, check=False,
            )
        except (OSError, subprocess.TimeoutExpired) as exc:
            errors.append(f"{stage} motion landmark frames could not be decoded: {exc}")
            return
        if decode_result.returncode != 0:
            errors.append(f"{stage} motion frame extraction failed: {decode_result.stderr.strip()[:240]}")
            return
        for output_index, frame in enumerate(PATH_FRAMES):
            decoded_path = Path(temporary) / f"landmark-{output_index:02d}.png"
            capture = capture_records.get((f"path-{frame:03d}", "final")) if isinstance(capture_records, dict) else None
            official_path = capture.get("_image_path") if isinstance(capture, dict) else None
            if not decoded_path.is_file() or not isinstance(official_path, Path) or not official_path.is_file():
                errors.append(f"{stage} motion video or official PNG is missing decoded frame {frame}")
                continue
            try:
                with Image.open(decoded_path) as image:
                    decoded = np.asarray(image.convert("RGB"), dtype=np.int16)
                with Image.open(official_path) as image:
                    official = np.asarray(image.convert("RGB"), dtype=np.int16)
            except (OSError, ValueError) as exc:
                errors.append(f"{stage} motion frame {frame} cannot be compared with its official PNG: {exc}")
                continue
            if decoded.shape != (720, 1280, 3) or official.shape != decoded.shape:
                errors.append(f"{stage} motion decoded frame {frame} does not match 1280x720 official PNG")
                continue
            mean_error = float(np.abs(decoded - official).mean(dtype=np.float64))
            if mean_error > MOTION_VIDEO_RGB_MAE_TOLERANCE:
                errors.append(
                    f"{stage} motion video frame {frame} differs from official PNG "
                    f"(RGB mean absolute error {mean_error:.3f} > {MOTION_VIDEO_RGB_MAE_TOLERANCE:.1f})"
                )


def validate_motion_evidence(stage: str, evidence_root: Path, output: Path,
                             manifest_entry: dict[str, Any], errors: list[str]) -> dict[str, Any]:
    stage_dir = evidence_root / stage
    require_c = stage == "C"
    mp4_candidate = secure_path(stage_dir, "motion/path-high-quality.mp4", "motion MP4", required=False)
    mkv_candidate = secure_path(stage_dir, "motion/path-lossless.mkv", "motion FFV1 video", required=False)
    mp4_path = mp4_candidate if mp4_candidate is not None and mp4_candidate.is_file() else None
    mkv_path = mkv_candidate if mkv_candidate is not None and mkv_candidate.is_file() else None
    video_path = mp4_path or mkv_path
    if mp4_path is None:
        errors.append(f"{stage} motion evidence must include path-high-quality.mp4")
    probe_url = None
    video_url = rel_url(video_path, output) if video_path is not None and video_path.is_file() else None
    video_kind = "MP4 · H.264 4:4:4" if mp4_path is not None else "MKV · FFV1" if mkv_path is not None else None
    if video_path is not None:
        probe_name = video_path.name + ".ffprobe.json"
        probe_path = secure_path(stage_dir, f"motion/{probe_name}", "motion ffprobe metadata", required=False)
        if require_c and (probe_path is None or not probe_path.is_file()):
            errors.append("C motion video ffprobe metadata is missing")
        if probe_path is not None and probe_path.is_file():
            probe_url = rel_url(probe_path, output)
    if mp4_path is not None:
        validate_motion_video(stage, mp4_path, manifest_entry, errors)

    receipt_candidate = REPOSITORY_ROOT / "build" / "motion" / stage / "capture.json"
    if any(path.is_symlink() for path in (receipt_candidate, receipt_candidate.parent, receipt_candidate.parent.parent, receipt_candidate.parent.parent.parent)):
        errors.append(f"{stage} motion receipt path contains a symlink")
        receipt_path = Path()
    else:
        receipt_path = receipt_candidate.resolve(strict=False)
    receipt_status = None
    receipt_error = None
    receipt_commit = None
    receipt_url = None
    receipt: dict[str, Any] | None = None
    if receipt_path.is_file() and not receipt_path.is_symlink():
        receipt_url = rel_url(receipt_path, output)
        try:
            receipt = json_object(load_json(receipt_path, f"{stage} motion capture receipt"), f"{stage} motion capture receipt")
            receipt_status = receipt.get("status")
            receipt_error = receipt.get("validation_error")
            receipt_git = receipt.get("git")
            receipt_commit = receipt_git.get("commit") if isinstance(receipt_git, dict) else None
            validate_motion_receipt_identity(stage, receipt, manifest_entry, errors)
            validate_motion_still_receipt(stage, stage_dir, receipt, manifest_entry, errors)
            if require_c:
                manifest = manifest_entry["manifest"]
                asset = receipt.get("asset_version")
                expected_asset = manifest.get("asset_version") or {}
                if (not isinstance(asset, dict) or asset.get("path") != expected_asset.get("path")
                        or asset.get("sha256_before") != expected_asset.get("sha256")
                        or asset.get("sha256_after") != expected_asset.get("sha256")):
                    errors.append("C motion receipt asset tree hash disagrees with C manifest")
                native_path_raw = receipt.get("native_metadata_file")
                try:
                    native_path = secure_path(REPOSITORY_ROOT, Path(native_path_raw).relative_to(REPOSITORY_ROOT).as_posix(),
                                               "C motion native metadata") if isinstance(native_path_raw, str) and Path(native_path_raw).is_absolute() else None
                except (ValueError, ReportError):
                    native_path = None
                native_hash = receipt.get("native_metadata_sha256")
                embedded_native = receipt.get("native_metadata")
                if native_path is None or not native_path.is_file():
                    errors.append("C motion native metadata sidecar is missing or outside the repository")
                elif not is_sha(native_hash) or sha256_file(native_path) != native_hash.lower():
                    errors.append("C motion native metadata sidecar SHA-256 mismatch")
                else:
                    native_sidecar = json_object(load_json(native_path, "C motion native metadata"), "C motion native metadata")
                    if embedded_native != native_sidecar:
                        errors.append("C motion receipt native_metadata differs from the raw native sidecar")
                    validate_native_asset_identity(
                        "C", "passed", embedded_native if isinstance(embedded_native, dict) else {},
                        native_sidecar, {"asset_identity": (embedded_native or {}).get("assetIdentity")},
                        manifest_entry.get("assets", []), "C motion receipt", errors,
                    )
                if video_path is not None:
                    if "artifacts" in receipt and not isinstance(receipt["artifacts"], dict):
                        errors.append("C motion receipt artifacts must be an object when present")
                    artifacts = receipt.get("artifacts")
                    if isinstance(artifacts, dict) and "video" in artifacts:
                        artifact_video = artifacts.get("video")
                        if not isinstance(artifact_video, str):
                            errors.append("C motion receipt artifacts.video must be a path string")
                        else:
                            artifact_path = Path(artifact_video)
                            if not artifact_path.is_absolute():
                                artifact_path = REPOSITORY_ROOT / artifact_path
                            if (not artifact_path.is_file()
                                    or sha256_file(artifact_path) != sha256_file(video_path)):
                                errors.append("C motion receipt artifacts.video does not match the report MP4")
        except ReportError as exc:
            errors.append(str(exc))
            receipt = None
            receipt_status = "invalid"
            receipt_error = str(exc)
    else:
        errors.append(f"{stage} motion capture receipt is missing at build/motion/{stage}/capture.json")

    review_path = secure_path(stage_dir, "motion/review/motion-review.json", "motion review", required=False)
    review_url = rel_url(review_path, output) if review_path is not None and review_path.is_file() else None
    review_index = secure_path(stage_dir, "motion/review/index.html", "motion review page", required=False)
    review_index_url = rel_url(review_index, output) if review_index is not None and review_index.is_file() else None
    contact_path = secure_path(stage_dir, "motion/review/contact-sheet.png", "motion contact sheet", required=False)
    contact_url = rel_url(contact_path, output) if contact_path is not None and contact_path.is_file() else None
    closeups_path = secure_path(stage_dir, "motion/review/fine-line-closeups.png", "motion fine-line closeups", required=False)
    closeups_url = rel_url(closeups_path, output) if closeups_path is not None and closeups_path.is_file() else None
    frame_urls = []
    for frame in PATH_FRAMES:
        frame_path = secure_path(stage_dir, f"motion/frames/frame_{frame:03d}.png",
                                 f"{stage} motion landmark frame {frame}", required=False)
        if frame_path is not None and frame_path.is_file():
            frame_urls.append({"frame": frame, "url": rel_url(frame_path, output)})
    return {
        "stage": stage, "video_url": video_url, "video_kind": video_kind,
        "ffprobe_url": probe_url, "receipt_url": receipt_url,
        "receipt_status": receipt_status, "receipt_error": receipt_error,
        "receipt_commit": receipt_commit,
        "review_url": review_url, "review_index_url": review_index_url,
        "contact_sheet_url": contact_url, "fine_line_closeups_url": closeups_url,
        "frames": frame_urls,
    }


def json_rel_url(base: Path, raw: Any, output: Path, label: str, *, required: bool = True) -> str | None:
    source = secure_path(base, raw, label, required=required)
    return rel_url(source, output) if source else None


def collect_leaf_differences(left: Any, right: Any, prefix: str = "", *, numeric_abs_tolerance: float = 0.0) -> list[dict[str, Any]]:
    differences: list[dict[str, Any]] = []
    if isinstance(left, dict) and isinstance(right, dict):
        for key in sorted(set(left) | set(right), key=str):
            child = f"{prefix}.{key}" if prefix else str(key)
            if key not in left:
                differences.append({"path": child, "left": "<missing>", "right": right[key]})
            elif key not in right:
                differences.append({"path": child, "left": left[key], "right": "<missing>"})
            else:
                differences.extend(collect_leaf_differences(left[key], right[key], child, numeric_abs_tolerance=numeric_abs_tolerance))
    elif isinstance(left, list) and isinstance(right, list):
        if len(left) != len(right):
            differences.append({"path": f"{prefix}.length", "left": len(left), "right": len(right)})
        for index, (lvalue, rvalue) in enumerate(zip(left, right)):
            differences.extend(collect_leaf_differences(lvalue, rvalue, f"{prefix}[{index}]", numeric_abs_tolerance=numeric_abs_tolerance))
    elif numeric_abs_tolerance > 0 and isinstance(left, (int, float)) and not isinstance(left, bool) and isinstance(right, (int, float)) and not isinstance(right, bool) and math.isfinite(float(left)) and math.isfinite(float(right)) and math.isclose(float(left), float(right), rel_tol=0.0, abs_tol=numeric_abs_tolerance):
        pass
    elif left != right:
        differences.append({"path": prefix or "$", "left": left, "right": right})
    return differences


def flatten_for_compare(value: Any, prefix: str = "") -> dict[str, Any]:
    flattened: dict[str, Any] = {}
    if isinstance(value, dict):
        for key, child in value.items():
            path = f"{prefix}.{key}" if prefix else str(key)
            flattened.update(flatten_for_compare(child, path))
    elif isinstance(value, list):
        for index, child in enumerate(value):
            flattened.update(flatten_for_compare(child, f"{prefix}[{index}]"))
    else:
        flattened[prefix or "$root"] = value
    return flattened


def diff_flattened(left: Any, right: Any) -> list[dict[str, Any]]:
    lflat, rflat = flatten_for_compare(left), flatten_for_compare(right)
    return [{"path": key, "left": lflat.get(key, "<missing>"), "right": rflat.get(key, "<missing>")} for key in sorted(set(lflat) | set(rflat)) if lflat.get(key, "<missing>") != rflat.get(key, "<missing>")]


def metadata_field(metadata: dict[str, Any], name: str) -> Any:
    """Return an agreed native metadata value, supporting the pinned sidecar schema."""
    aliases = {
        "width": (("width",), ("dimensions", "width")),
        "height": (("height",), ("dimensions", "height")),
        "frame": (("frame",), ("frameIndex",), ("frame_index",)),
        "camera": (("camera", "id"), ("cameraId",), ("camera_id",), ("camera",)),
        "shots_hash": (("shotsSha256",), ("cameraManifestSha256",), ("camera_manifest_sha256",)),
        "render_settings": (("renderSettings",), ("render_settings",)),
        "scene_inputs": (("sceneInputs",), ("scene_inputs",)),
        "stage": (("stage",),),
    }
    for path in aliases[name]:
        value: Any = metadata
        found = True
        for part in path:
            if isinstance(value, dict) and part in value:
                value = value[part]
            else:
                found = False
                break
        if found:
            if name == "stage" and value == "current":
                return "current"
            return value
    return None

def expected_variant_settings(variant: str, defaults: dict[str, Any]) -> dict[str, Any] | None:
    """Return the only permitted effective settings for a declared B/C capture variant."""
    expected = dict(defaults)
    if variant == "final":
        return expected
    if variant.startswith("debug:"):
        view = variant.removeprefix("debug:")
        if view not in DEBUG_VIEWS or "debug" not in expected:
            return None
        expected["debug"] = view
        return expected
    match = re.fullmatch(r"effect:([a-z-]+)-(off|on)", variant)
    if match is None:
        return None
    effect, state = match.groups()
    setting = {"point-glow": "point_glow", "volumetric": "volume"}.get(effect, effect)
    if setting not in ("ibl", "ao", "volume", "bloom", "aa", "point_glow", "fog") or setting not in expected:
        return None
    expected[setting] = state == "on"
    return expected




def normalize_capture_key(capture: dict[str, Any]) -> str:
    identity = capture.get("id")
    variant = capture.get("variant", "final")
    if identity in ("hero-2560", "hero"):
        return identity
    if isinstance(identity, str) and (identity.startswith("hero-debug:") or identity.startswith("hero-effect:")):
        return "hero"
    if isinstance(identity, str) and identity.startswith("preview-") and isinstance(capture.get("camera"), str):
        return capture["camera"]
    return identity if isinstance(identity, str) else f"{capture.get('camera')}:{capture.get('frame')}:{variant}"


def capture_display_variant(capture: dict[str, Any]) -> str:
    return str(capture.get("variant") or "final")


def capture_signature(capture: dict[str, Any]) -> tuple[str, str]:
    return (str(normalize_capture_key(capture)), capture_display_variant(capture))


def camera_id_from_metadata(metadata: dict[str, Any]) -> Any:
    camera = metadata.get("camera")
    return camera.get("id") if isinstance(camera, dict) else camera


def validate_manifest(stage: str, evidence_root: Path, output: Path, errors: list[str]) -> dict[str, Any]:
    stage_dir = evidence_root / stage
    try:
        stage_dir.resolve().relative_to(evidence_root.resolve())
    except ValueError as exc:
        raise ReportError(f"{stage} evidence directory escapes the input root") from exc
    manifest_path = secure_path(evidence_root, f"{stage}/manifest.json", f"{stage} manifest")
    assert manifest_path is not None
    manifest = json_object(load_json(manifest_path, f"{stage} manifest"), f"{stage} manifest")
    if manifest.get("schema_version") != SCHEMA_VERSION:
        raise ReportError(f"{stage}/manifest.json schema_version must be {SCHEMA_VERSION}")
    if manifest.get("stage") != stage:
        raise ReportError(f"{stage}/manifest.json stage must be {stage!r}, got {manifest.get('stage')!r}")

    if manifest.get("status") != "passed":
        errors.append(f"{stage}/manifest.json status must be 'passed', got {manifest.get('status')!r}")
    for key in ("baseline_commit", "source_commit", "worktree_diff_sha256", "asset_version", "toolchain"):
        if key == "asset_version" and stage in ("A", "B"):
            if key not in manifest:
                errors.append(f"{stage}/manifest.json is missing required {key}")
        elif manifest.get(key) in (None, "", {}, []):
            errors.append(f"{stage}/manifest.json is missing required {key}")
    source_commit = manifest.get("source_commit")
    build_source_commit = manifest.get("build_source_commit")
    if not is_git_commit(source_commit):
        errors.append(f"{stage}/manifest.json source_commit must be a full Git commit ID")
    if not is_git_commit(build_source_commit):
        errors.append(f"{stage}/manifest.json build_source_commit must be a full Git commit ID")
    elif stage != "C" and source_commit != build_source_commit:
        errors.append(f"{stage}/manifest.json build_source_commit must match source_commit")
    if stage == "A" and manifest.get("baseline_commit") != BASELINE_A_COMMIT:
        errors.append(f"A/manifest.json baseline_commit must be the frozen {BASELINE_A_COMMIT}")
    if not is_sha(manifest.get("worktree_diff_sha256")):
        errors.append(f"{stage}/manifest.json worktree_diff_sha256 must be a SHA-256 digest")
    captures = manifest.get("captures")
    if not isinstance(captures, list):
        raise ReportError(f"{stage}/manifest.json captures must be an array")
    normalized: dict[tuple[str, str], dict[str, Any]] = {}
    equipment = manifest.get("equipment")
    if not isinstance(equipment, dict) or not equipment:
        errors.append(f"{stage}/manifest.json equipment must record device, driver and runtime")
        equipment = {}
    for key in ("gpu", "driver", "icd", "window_backend", "validation", "vulkan"):
        if equipment.get(key) in (None, "", {}, []):
            errors.append(f"{stage}/manifest.json equipment.{key} is missing")
    icd = equipment.get("icd")
    if not isinstance(icd, dict) or not icd.get("path") or not is_sha(icd.get("sha256")):
        errors.append(f"{stage}/manifest.json equipment.icd needs path and SHA-256")
    validation = equipment.get("validation")
    if not isinstance(validation, dict) or not isinstance(validation.get("enabled"), bool) or not isinstance(validation.get("layer_enabled"), bool):
        errors.append(f"{stage}/manifest.json equipment.validation must record enabled/layer_enabled booleans")
    vulkan = equipment.get("vulkan")
    if not isinstance(vulkan, dict) or not vulkan.get("summary"):
        errors.append(f"{stage}/manifest.json equipment.vulkan.summary is missing")
    commands = manifest.get("commands")
    if not isinstance(commands, dict):
        errors.append(f"{stage}/manifest.json commands must contain configure/build/capture commands")
        commands = {}
    for key in ("configure", "build", "capture"):
        if commands.get(key) in (None, "", [], {}):
            errors.append(f"{stage}/manifest.json commands.{key} is missing")
    executable = manifest.get("executable")
    if isinstance(executable, dict):
        exe_path, exe_hash = executable.get("path"), executable.get("sha256")
    else:
        exe_path, exe_hash = manifest.get("executable_path"), manifest.get("executable_sha256")
    if not isinstance(exe_path, str) or not exe_path:
        errors.append(f"{stage}/manifest.json executable path is missing")
    if not is_sha(exe_hash):
        errors.append(f"{stage}/manifest.json executable sha256 is missing or invalid")
    shader_hashes = manifest.get("shader_hashes")
    if not isinstance(shader_hashes, dict) or not shader_hashes:
        errors.append(f"{stage}/manifest.json shader_hashes must be a non-empty object")
        shader_hashes = {}
    if "source" in shader_hashes or "compiled" in shader_hashes:
        for group in ("source", "compiled"):
            hashes = shader_hashes.get(group)
            if not isinstance(hashes, dict) or not hashes or any(not is_sha(value) for value in hashes.values()):
                errors.append(f"{stage}/manifest.json shader_hashes.{group} must map shader paths to SHA-256 digests")
    elif any(not is_sha(value) for value in shader_hashes.values()):
        errors.append(f"{stage}/manifest.json contains an invalid shader hash")
    geometry_hash = manifest.get("geometry_source_sha256")
    if not is_sha(geometry_hash):
        errors.append(f"{stage}/manifest.json geometry_source_sha256 is missing or malformed")

    scene_inputs = manifest.get("scene_inputs")
    if not isinstance(scene_inputs, dict):
        errors.append(f"{stage}/manifest.json scene_inputs must be an object")
        scene_inputs = {}
    else:
        for required in ("scene", "resolution", "cameras", "path", "sky", "lighting"):
            if required not in scene_inputs:
                errors.append(f"{stage}/manifest.json scene_inputs is missing {required}")
    render_settings = manifest.get("render_settings")
    if not isinstance(render_settings, dict):
        errors.append(f"{stage}/manifest.json render_settings must be an object")
        render_settings = {}
    config_hash = manifest.get("config_sha256")
    if not is_sha(config_hash):
        errors.append(f"{stage}/manifest.json config_sha256 is missing or malformed")
    elif sha256_bytes(canonical_json(render_settings)) != config_hash.lower():
        errors.append(f"{stage}/manifest.json config_sha256 does not hash canonical render_settings")

    camera_hash = manifest.get("camera_manifest_sha256")
    if not is_sha(camera_hash):
        errors.append(f"{stage}/manifest.json camera_manifest_sha256 is missing or malformed")
    asset_records = validate_asset_evidence(stage, manifest, output, errors)

    captures = manifest.get("captures")
    if not isinstance(captures, list):
        raise ReportError(f"{stage}/manifest.json captures must be an array")
    normalized: dict[tuple[str, str], dict[str, Any]] = {}
    urls: dict[tuple[str, str], dict[str, Any]] = {}
    for index, raw in enumerate(captures):
        context = f"{stage} captures[{index}]"
        capture = json_object(raw, context)
        required_capture_fields = ("id", "camera", "frame", "width", "height", "kind", "variant", "file", "sha256", "native_metadata", "native_metadata_sha256", "native_raw_metadata", "native_raw_metadata_sha256", "run_log", "run_log_sha256", "config_sha256")
        if stage == "C":
            required_capture_fields += ("asset_identity",)
        for key in required_capture_fields:
            if key not in capture:
                errors.append(f"{context} is missing {key}")
        cap_id = capture.get("id")
        variant = capture.get("variant", "final")
        width, height = capture.get("width"), capture.get("height")
        if not isinstance(cap_id, str) or not cap_id:
            errors.append(f"{context} id must be non-empty")
            continue
        if not isinstance(variant, str) or not variant:
            errors.append(f"{context} variant must be non-empty")
            variant = "final"
        if not isinstance(width, int) or not isinstance(height, int) or width < 1 or height < 1:
            errors.append(f"{context} width/height must be positive integers")
            continue
        signature = capture_signature(capture)
        if signature in normalized:
            errors.append(f"{context} duplicates capture identity {signature}")
        normalized[signature] = capture
        capture["_stage_dir"] = stage_dir
        capture["_metadata"] = None
        capture["_raw_metadata"] = None
        capture["_image_url"] = None
        capture["_metadata_url"] = None
        capture["_raw_metadata_url"] = None
        capture["_log_url"] = None
        image_path = secure_path(stage_dir, capture.get("file"), f"{context} file")
        assert image_path is not None
        if not is_sha(capture.get("sha256")):
            errors.append(f"{context} file sha256 is missing or malformed")
        elif sha256_file(image_path) != capture["sha256"].lower():
            errors.append(f"{context} PNG SHA-256 mismatch: {capture.get('file')}")
        try:
            with Image.open(image_path) as image:
                image_format = image.format
                image.verify()
            if image_format != "PNG":
                errors.append(f"{context} capture file is {image_format}, expected PNG")
            with Image.open(image_path) as image:
                if image.size != (width, height):
                    errors.append(f"{context} manifest size {width}x{height} disagrees with PNG {image.width}x{image.height}")
        except (OSError, ValueError) as exc:
            errors.append(f"{context} is not a readable PNG: {exc}")
        capture["_image_path"] = image_path
        capture["_image_url"] = rel_url(image_path, output)

        metadata_path = secure_path(stage_dir, capture.get("native_metadata"), f"{context} native_metadata")
        assert metadata_path is not None
        metadata = json_object(load_json(metadata_path, f"{context} native metadata"), f"{context} native metadata")
        if metadata.get("schemaVersion") != SCHEMA_VERSION:
            errors.append(f"{context} native metadata schemaVersion must be {SCHEMA_VERSION}")
        if not is_sha(capture.get("config_sha256")):
            errors.append(f"{context} config_sha256 is missing or malformed")
        elif variant == "final" and config_hash and capture["config_sha256"].lower() != config_hash.lower():
            errors.append(f"{context} final config_sha256 disagrees with manifest default settings")
        metadata_hash = capture.get("native_metadata_sha256")
        if not is_sha(metadata_hash):
            errors.append(f"{context} native_metadata_sha256 is missing or malformed")
        elif sha256_file(metadata_path) != metadata_hash.lower():
            errors.append(f"{context} native metadata SHA-256 mismatch")
        capture["_metadata"] = metadata
        capture["_metadata_url"] = rel_url(metadata_path, output)
        raw_metadata_path = secure_path(stage_dir, capture.get("native_raw_metadata"), f"{context} native_raw_metadata")
        assert raw_metadata_path is not None
        raw_metadata = json_object(load_json(raw_metadata_path, f"{context} native raw metadata"), f"{context} native raw metadata")
        raw_hash = capture.get("native_raw_metadata_sha256")
        if not is_sha(raw_hash):
            errors.append(f"{context} native_raw_metadata_sha256 is missing or malformed")
        elif sha256_file(raw_metadata_path) != raw_hash.lower():
            errors.append(f"{context} native raw metadata SHA-256 mismatch")
        wrapper = metadata.get("captureWrapper")
        wrapper_hash = wrapper.get("nativeSidecarSha256") if isinstance(wrapper, dict) else None
        if not is_sha(wrapper_hash) or not is_sha(raw_hash) or wrapper_hash.lower() != raw_hash.lower():
            errors.append(f"{context} captureWrapper.nativeSidecarSha256 disagrees with raw metadata digest")
        if not isinstance(metadata.get("liveSceneParameters"), dict):
            errors.append(f"{context} native metadata lacks liveSceneParameters")
        if not isinstance(raw_metadata.get("liveSceneParameters"), dict):
            errors.append(f"{context} native raw metadata lacks liveSceneParameters")
        expected_raw_stage = stage if stage == "A" else "current"
        if metadata_field(raw_metadata, "stage") != expected_raw_stage:
            errors.append(f"{context} raw metadata stage does not identify {stage}")
        capture["_raw_metadata"] = raw_metadata
        capture["_raw_metadata_url"] = rel_url(raw_metadata_path, output)
        validate_native_asset_identity(stage, manifest.get("status"), metadata, raw_metadata,
                                       capture, asset_records, context, errors)
        raw_enriched_fields = ("camera", "dimensions", "frame", "width", "height", "sceneInputs", "renderSettings", "liveSceneParameters")
        if stage == "C":
            raw_enriched_fields += ("assetIdentity",)
        for field in raw_enriched_fields:
            differences = collect_leaf_differences(raw_metadata.get(field), metadata.get(field), field)
            if differences:
                errors.append(f"{context} enriched metadata differs from native {field}: {differences[:3]}")
        raw_build = raw_metadata.get("buildIdentity")
        enriched_build = metadata.get("buildIdentity")
        if not isinstance(raw_build, dict) or not isinstance(enriched_build, dict):
            errors.append(f"{context} raw/enriched metadata lacks buildIdentity")
        else:
            for field in ("stage", "sourceCommit", "shaderHashes", "geometrySourceSha256"):
                differences = collect_leaf_differences(raw_build.get(field), enriched_build.get(field), f"buildIdentity.{field}")
                if differences:
                    errors.append(f"{context} enriched buildIdentity differs from native: {differences[:3]}")
        native_dimensions = metadata.get("dimensions")
        if not isinstance(native_dimensions, dict):
            errors.append(f"{context} native metadata lacks dimensions object")
        for field, expected in (("width", width), ("height", height), ("frame", capture.get("frame"))):
            actual = metadata_field(metadata, field)
            if actual is None:
                errors.append(f"{context} native metadata lacks {field}")
            elif actual != expected:
                errors.append(f"{context} native metadata {field}={actual!r} does not match manifest {expected!r}")
            if field in ("width", "height") and isinstance(native_dimensions, dict) and native_dimensions.get(field) != expected:
                errors.append(f"{context} native dimensions.{field} does not match manifest {expected!r}")
        if metadata.get("width") != width:
            errors.append(f"{context} native width alias is missing or disagrees with manifest")
        if metadata.get("height") != height:
            errors.append(f"{context} native height alias is missing or disagrees with manifest")
        actual_camera = camera_id_from_metadata(metadata)
        if actual_camera is None:
            errors.append(f"{context} native metadata lacks camera.id")
        elif actual_camera != capture.get("camera"):
            errors.append(f"{context} native metadata camera.id={actual_camera!r} does not match manifest camera {capture.get('camera')!r}")
        if not isinstance(metadata.get("camera"), dict):
            errors.append(f"{context} native metadata camera must include its fixed pose identity")
        shots_hash = metadata_field(metadata, "shots_hash")
        if not is_sha(shots_hash):
            errors.append(f"{context} native metadata lacks a valid shotsSha256/camera_manifest_sha256")
        elif camera_hash and shots_hash.lower() != camera_hash.lower():
            errors.append(f"{context} native shotsSha256 disagrees with manifest camera_manifest_sha256")
        camera_hash_alias = metadata.get("camera_manifest_sha256")
        if not is_sha(camera_hash_alias) or camera_hash_alias.lower() != (camera_hash or "").lower():
            errors.append(f"{context} native camera_manifest_sha256 alias is missing or disagrees with manifest")
        native_stage = metadata_field(metadata, "stage")
        if native_stage is None:
            errors.append(f"{context} native metadata lacks stage")
        elif native_stage not in (stage, "current" if stage in ("B", "C") else stage):
            errors.append(f"{context} native metadata stage {native_stage!r} disagrees with manifest stage {stage}")
        build_identity = metadata.get("buildIdentity")
        if not isinstance(build_identity, dict):
            errors.append(f"{context} native metadata lacks buildIdentity")
        else:
            expected_build_stage = stage if stage == "A" else "current"
            if build_identity.get("stage") != expected_build_stage:
                errors.append(f"{context} native buildIdentity.stage does not identify {stage}")
            expected_native_source = build_source_commit if stage == "C" else source_commit
            if build_identity.get("sourceCommit") != expected_native_source:
                errors.append(f"{context} native buildIdentity.sourceCommit disagrees with build_source_commit")
            if build_identity.get("executableSha256") != exe_hash:
                errors.append(f"{context} native buildIdentity.executableSha256 disagrees with manifest")
            source_shader_hashes = shader_hashes.get("source") if isinstance(shader_hashes, dict) else None
            compiled_shader_hashes = shader_hashes.get("compiled") if isinstance(shader_hashes, dict) else None
            if source_shader_hashes is not None:
                if build_identity.get("shaderHashes") != source_shader_hashes:
                    errors.append(f"{context} native buildIdentity.shaderHashes disagree with manifest source shader hashes")
                if build_identity.get("compiledShaderHashes") != compiled_shader_hashes:
                    errors.append(f"{context} native buildIdentity.compiledShaderHashes disagree with manifest compiled shader hashes")
            elif build_identity.get("shaderHashes") != shader_hashes:
                errors.append(f"{context} native buildIdentity.shaderHashes disagree with manifest")
            if build_identity.get("geometrySourceSha256") != geometry_hash:
                errors.append(f"{context} native buildIdentity.geometrySourceSha256 disagrees with manifest")
        native_scene = metadata_field(metadata, "scene_inputs")
        if native_scene is None:
            errors.append(f"{context} native metadata lacks sceneInputs")
        elif native_scene != scene_inputs:
            differences = collect_leaf_differences(scene_inputs, native_scene, numeric_abs_tolerance=NATIVE_NUMBER_ABS_TOLERANCE)
            if differences:
                errors.append(f"{context} native sceneInputs differs from manifest: {differences[:3]}")
        native_render = metadata_field(metadata, "render_settings")
        native_config_hash = metadata.get("config_sha256")
        if not isinstance(native_render, dict):
            errors.append(f"{context} native metadata lacks renderSettings")
        else:
            calculated_hash = sha256_bytes(canonical_json(native_render))
            if not is_sha(native_config_hash) or native_config_hash.lower() != calculated_hash:
                errors.append(f"{context} native config_sha256 does not hash canonical renderSettings")
            if is_sha(capture.get("config_sha256")) and calculated_hash != capture["config_sha256"].lower():
                errors.append(f"{context} wrapper config_sha256 disagrees with native renderSettings")
            if variant == "final" and native_render != render_settings:
                differences = collect_leaf_differences(render_settings, native_render)
                errors.append(f"{context} final native renderSettings differs from manifest: {differences[:3]}")
            if variant == "final" and is_sha(native_config_hash) and config_hash and native_config_hash.lower() != config_hash.lower():
                errors.append(f"{context} final native config_sha256 disagrees with manifest")
            if stage in ("B", "C") and variant != "final":
                expected_settings = expected_variant_settings(variant, render_settings)
                if expected_settings is None:
                    errors.append(f"{context} has an unsupported effective-settings variant {variant!r}")
                else:
                    differences = collect_leaf_differences(expected_settings, native_render)
                    if differences:
                        errors.append(f"{context} native renderSettings do not match {variant}: {differences[:5]}")
        if is_sha(native_config_hash) and is_sha(capture.get("config_sha256")) and native_config_hash.lower() != capture["config_sha256"].lower():
            errors.append(f"{context} native config_sha256 disagrees with wrapper config_sha256")

        log_path = secure_path(stage_dir, capture.get("run_log"), f"{context} run_log")
        assert log_path is not None
        log_hash = capture.get("run_log_sha256")
        if not is_sha(log_hash):
            errors.append(f"{context} run_log_sha256 is missing or malformed")
        elif sha256_file(log_path) != log_hash.lower():
            errors.append(f"{context} run-log SHA-256 mismatch: {capture.get('run_log')}")
        capture["_log_url"] = rel_url(log_path, output)
        urls[signature] = capture

    runs = manifest.get("runs")
    if not isinstance(runs, list) or not runs:
        errors.append(f"{stage}/manifest.json runs must be a non-empty array")
        runs = []
    run_ids: set[str] = set()
    for index, raw in enumerate(runs):
        context = f"{stage} runs[{index}]"
        run = json_object(raw, context)
        run_id = run.get("id")
        if not isinstance(run_id, str) or not run_id:
            errors.append(f"{context} id must identify its capture")
        elif run_id in run_ids:
            errors.append(f"{context} duplicates run id {run_id}")
        else:
            run_ids.add(run_id)
        if not isinstance(run.get("exit_code"), int) or isinstance(run.get("exit_code"), bool) or run.get("exit_code") != 0:
            errors.append(f"{context} exit_code must be zero, got {run.get('exit_code')!r}")
        for key in ("argv", "log", "log_sha256", "metadata", "native_metadata_sha256", "native_raw_metadata", "native_raw_metadata_sha256", "started_utc", "finished_utc"):
            if key not in run:
                errors.append(f"{context} is missing {key}")
        if run.get("started_utc") in (None, "") or run.get("finished_utc") in (None, ""):
            errors.append(f"{context} must record start and finish timestamps")
        if run.get("argv") is not None and not isinstance(run.get("argv"), (str, list)):
            errors.append(f"{context} argv must be a command string or argument array")
        if isinstance(run.get("argv"), list) and not run.get("argv"):
            errors.append(f"{context} argv cannot be empty")
        resolved_paths = {}
        for field in ("log", "metadata", "native_raw_metadata"):
            if run.get(field):
                path = secure_path(stage_dir, run[field], f"{context} {field}")
                if path:
                    run[f"_{field}_url"] = rel_url(path, output)
                    resolved_paths[field] = path
        capture_for_run = next((capture for capture in captures if capture.get("id") == run_id), None)
        if capture_for_run is None:
            errors.append(f"{context} does not correspond to a declared successful capture")
        else:
            if run.get("metadata") != capture_for_run.get("native_metadata"):
                errors.append(f"{context} metadata path disagrees with captures[].native_metadata")
            if run.get("native_metadata_sha256") != capture_for_run.get("native_metadata_sha256"):
                errors.append(f"{context} native metadata SHA-256 disagrees with captures[].native_metadata_sha256")
            metadata_path = resolved_paths.get("metadata")
            metadata_hash = run.get("native_metadata_sha256")
            if not is_sha(metadata_hash):
                errors.append(f"{context} native_metadata_sha256 is missing or malformed")
            elif metadata_path is None or sha256_file(metadata_path) != metadata_hash.lower():
                errors.append(f"{context} native metadata SHA-256 mismatch")
            if run.get("native_raw_metadata") != capture_for_run.get("native_raw_metadata"):
                errors.append(f"{context} native raw metadata path disagrees with captures[].native_raw_metadata")
            if run.get("native_raw_metadata_sha256") != capture_for_run.get("native_raw_metadata_sha256"):
                errors.append(f"{context} native raw metadata SHA-256 disagrees with captures[].native_raw_metadata_sha256")
            raw_path = resolved_paths.get("native_raw_metadata")
            raw_hash = run.get("native_raw_metadata_sha256")
            if not is_sha(raw_hash):
                errors.append(f"{context} native_raw_metadata_sha256 is missing or malformed")
            elif raw_path is None or sha256_file(raw_path) != raw_hash.lower():
                errors.append(f"{context} native raw metadata SHA-256 mismatch")
            if run.get("log") != capture_for_run.get("run_log"):
                errors.append(f"{context} log path disagrees with captures[].run_log")
            log_hash = run.get("log_sha256")
            if not is_sha(log_hash):
                errors.append(f"{context} log_sha256 is missing or malformed")
            elif log_hash.lower() != str(capture_for_run.get("run_log_sha256", "")).lower():
                errors.append(f"{context} log_sha256 disagrees with captures[].run_log_sha256")
            elif resolved_paths.get("log") is None or sha256_file(resolved_paths["log"]) != log_hash.lower():
                errors.append(f"{context} log SHA-256 mismatch")
    capture_ids = {capture.get("id") for capture in captures if isinstance(capture.get("id"), str)}
    if capture_ids != run_ids:
        errors.append(f"{stage} runs[] do not cover exactly the declared captures")
    required: dict[tuple[str, str], tuple[int, int, int | None]] = {}
    for camera, dimensions in FINAL_STILLS.items():
        required[(camera, "final")] = (*dimensions, None)
    required[("hero-2560", "final")] = (2560, 1440, None)
    for frame in PATH_FRAMES:
        required[(f"path-{frame:03d}", "final")] = (1280, 720, frame)
    for (identity, variant), (width, height, expected_frame) in required.items():
        capture = normalized.get((identity, variant))
        if capture is None:
            errors.append(f"{stage} is missing required capture {identity} ({variant})")
            continue
        if (capture.get("width"), capture.get("height")) != (width, height):
            errors.append(f"{stage}/{identity} must be {width}x{height}")
        if expected_frame is not None and capture.get("frame") != expected_frame:
            errors.append(f"{stage}/{identity} must be frame {expected_frame}")
        is_preview_capture = manifest.get("status") == "preview" and capture.get("kind") == "preview"
        if not is_preview_capture:
            if identity.startswith("path-") and capture.get("kind") != "path":
                errors.append(f"{stage}/{identity} kind must be 'path'")
            if identity == "hero-2560" and capture.get("kind") != "hires":
                errors.append(f"{stage}/hero-2560 kind must be 'hires'")
            if identity in FINAL_STILLS and capture.get("kind") not in ("still", "final"):
                errors.append(f"{stage}/{identity} kind must identify a still capture")
    for key, capture in normalized.items():
        allowed_final_kinds = ("still", "path", "hires", "final", "preview") if manifest.get("status") == "preview" else ("still", "path", "hires", "final")
        if capture.get("variant") == "final" and capture.get("kind") not in allowed_final_kinds:
            errors.append(f"{stage} final capture {capture.get('id')} has unsupported kind {capture.get('kind')!r}")

    if stage == "A":
        extras = [cap.get("id") for cap in captures if cap.get("kind") in ("debug", "effect") or str(cap.get("variant", "")).startswith(("debug:", "effect:"))]
        if extras:
            errors.append(f"A must contain only original outputs; unexpected debug/effect captures: {extras}")
    else:
        for effect in EFFECTS:
            variant = f"effect:{effect}-off"
            capture = normalized.get(("hero", variant))
            if capture is None:
                errors.append(f"{stage} is missing required hero effect toggle {variant}")
            elif capture.get("kind") != "effect":
                errors.append(f"{stage}/{variant} kind must be 'effect'")
        for view in DEBUG_VIEWS:
            variant = f"debug:{view}"
            capture = normalized.get(("hero", variant))
            if capture is None:
                errors.append(f"{stage} is missing required hero debug view {variant}")
            elif capture.get("kind") != "debug":
                errors.append(f"{stage}/{variant} kind must be 'debug'")

    return {"stage": stage, "manifest": manifest, "manifest_path": manifest_path, "source_url": rel_url(manifest_path, output), "captures": normalized, "all_captures": captures, "equipment": manifest.get("equipment", {}), "assets": asset_records, "errors": errors}


def validate_manifest_consistency(manifests: dict[str, dict[str, Any]], errors: list[str]) -> list[dict[str, Any]]:
    comparisons: list[dict[str, Any]] = []
    a, b, c = (manifests[stage]["manifest"] for stage in STAGES)
    diffs = collect_leaf_differences(a.get("scene_inputs"), b.get("scene_inputs"))
    comparisons.append({"name": "A / B · renderer-only scene inputs", "equal": not diffs, "differences": diffs})
    if diffs:
        errors.append(f"A/B scene_inputs differ ({len(diffs)} fields); see report for full differences")
    c_scene_diffs = collect_leaf_differences(b.get("scene_inputs"), c.get("scene_inputs"))
    comparisons.append({"name": "B / C · shot inputs (informational)", "equal": not c_scene_diffs, "differences": c_scene_diffs})
    diffs = collect_leaf_differences(b.get("render_settings"), c.get("render_settings"))
    hash_diff = b.get("config_sha256") != c.get("config_sha256")
    if hash_diff:
        diffs.append({"path": "config_sha256", "left": b.get("config_sha256"), "right": c.get("config_sha256")})
    comparisons.append({"name": "B / C · renderer settings", "equal": not diffs, "differences": diffs})
    if diffs:
        errors.append(f"B/C render_settings differ ({len(diffs)} fields); see report for full differences")
    camera_hashes = {stage: manifests[stage]["manifest"].get("camera_manifest_sha256") for stage in STAGES}
    same_cameras = len({value for value in camera_hashes.values()}) == 1
    comparisons.append({"name": "A / B / C · versioned camera manifest", "equal": same_cameras, "differences": [] if same_cameras else collect_leaf_differences(camera_hashes["A"], camera_hashes["B"], "A/B") + collect_leaf_differences(camera_hashes["B"], camera_hashes["C"], "B/C")})
    if not same_cameras:
        errors.append("camera_manifest_sha256 differs between A, B and C")
    geometry_hashes = {stage: manifests[stage]["manifest"].get("geometry_source_sha256") for stage in STAGES}
    ab_geometry_diffs = collect_leaf_differences(geometry_hashes["A"], geometry_hashes["B"], "geometry_source_sha256")
    comparisons.append({"name": "A / B · fixed C++ geometry source", "equal": not ab_geometry_diffs, "differences": ab_geometry_diffs})
    if ab_geometry_diffs:
        errors.append("A/B geometry_source_sha256 differs; the renderer-only comparison is invalid")
    comparisons.append({"name": "B / C · geometry source identity", "equal": geometry_hashes["B"] == geometry_hashes["C"], "differences": collect_leaf_differences(geometry_hashes["B"], geometry_hashes["C"], "geometry_source_sha256")})
    build_identity_differences = []
    for field in ("build_source_commit", "executable", "shader_hashes"):
        build_identity_differences.extend(collect_leaf_differences(b.get(field), c.get(field), field))
    comparisons.append({"name": "B / C · frozen compiled source, executable and shaders", "equal": not build_identity_differences, "differences": build_identity_differences})
    if build_identity_differences:
        errors.append("C must use B's compiled source revision, executable and shader binaries")

    device_identity = {}
    for stage, entry in manifests.items():
        equipment = entry["manifest"].get("equipment") or {}
        vulkan = equipment.get("vulkan") if isinstance(equipment.get("vulkan"), dict) else {}
        device_identity[stage] = {
            "gpu": equipment.get("gpu"),
            "driver": equipment.get("driver"),
            "icd": equipment.get("icd"),
            "window_backend": equipment.get("window_backend"),
            "validation": equipment.get("validation"),
            "vulkan.summary": vulkan.get("summary"),
        }
    baseline = device_identity["A"]
    device_diffs = []
    for stage in ("B", "C"):
        device_diffs.extend(collect_leaf_differences(baseline, device_identity[stage], f"A/{stage}"))
    comparisons.append({"name": "A / B / C · capture device and driver", "equal": not device_diffs, "differences": device_diffs})
    if device_diffs:
        errors.append("capture device, driver, ICD, backend or Vulkan summary differs across A/B/C; evidence is not a same-device comparison")
    common_ab_final = {key for key in set(manifests["A"]["captures"]) & set(manifests["B"]["captures"]) if key[1] == "final"}
    ab_live_scene_differences = []
    for key in sorted(common_ab_final):
        a_metadata = manifests["A"]["captures"][key].get("_metadata") or {}
        b_metadata = manifests["B"]["captures"][key].get("_metadata") or {}
        ab_live_scene_differences.extend(collect_leaf_differences(
            a_metadata.get("liveSceneParameters"),
            b_metadata.get("liveSceneParameters"),
            f"{key[0]}.liveSceneParameters",
            numeric_abs_tolerance=NATIVE_NUMBER_ABS_TOLERANCE,
        ))
    comparisons.append({"name": "A / B · actual live scene parameters, counts and material factors", "equal": not ab_live_scene_differences, "differences": ab_live_scene_differences})
    if ab_live_scene_differences:
        errors.append(f"A/B liveSceneParameters differ ({len(ab_live_scene_differences)} fields); see report for material/count differences")

    common_bc_final = {key for key in set(manifests["B"]["captures"]) & set(manifests["C"]["captures"]) if key[1] == "final"}
    bc_scene_differences = []
    bc_material_differences = []
    for key in sorted(common_bc_final):
        b_metadata = manifests["B"]["captures"][key].get("_metadata") or {}
        c_metadata = manifests["C"]["captures"][key].get("_metadata") or {}
        b_scene, c_scene = b_metadata.get("sceneInputs") or {}, c_metadata.get("sceneInputs") or {}
        for field in ("cameras", "sky", "lighting"):
            bc_scene_differences.extend(collect_leaf_differences(
                b_scene.get(field), c_scene.get(field), f"{key[0]}.sceneInputs.{field}", numeric_abs_tolerance=NATIVE_NUMBER_ABS_TOLERANCE,
            ))
        b_live, c_live = b_metadata.get("liveSceneParameters") or {}, c_metadata.get("liveSceneParameters") or {}
        for field in ("sky", "ambientColor", "directional", "pointLights"):
            bc_scene_differences.extend(collect_leaf_differences(
                b_live.get(field), c_live.get(field), f"{key[0]}.liveSceneParameters.{field}", numeric_abs_tolerance=NATIVE_NUMBER_ABS_TOLERANCE,
            ))
        bc_material_differences.extend(collect_leaf_differences(
            b_live.get("materials"), c_live.get("materials"),
            f"{key[0]}.liveSceneParameters.materials", numeric_abs_tolerance=NATIVE_NUMBER_ABS_TOLERANCE,
        ))
    comparisons.append({"name": "B / C · actual camera, sky and lighting values", "equal": not bc_scene_differences, "differences": bc_scene_differences})
    if bc_scene_differences:
        errors.append(f"B/C native camera, sky or lighting values differ ({len(bc_scene_differences)} fields); see report")
    comparisons.append({"name": "B / C · live material values (informational; non-blocking)", "equal": not bc_material_differences, "informational": True, "differences": bc_material_differences})


    # The camera/frame metadata itself is checked, not just the manifest label.
    pose_differences = []
    common_all = set(manifests["A"]["captures"]) & set(manifests["B"]["captures"]) & set(manifests["C"]["captures"])
    for key in sorted(common_all):
        caps = [manifests[stage]["captures"][key] for stage in STAGES]
        identities = [{"camera": cap.get("camera"), "frame": cap.get("frame"), "width": cap.get("width"), "height": cap.get("height")} for cap in caps]
        if identities[0] != identities[1] or identities[1] != identities[2]:
            errors.append(f"capture identity mismatch across A/B/C for {key}: {identities}")
        camera_objects = [(cap.get("_metadata") or {}).get("camera") for cap in caps]
        if camera_objects[0] != camera_objects[1] or camera_objects[1] != camera_objects[2]:
            pose_differences.extend(collect_leaf_differences(camera_objects[0], camera_objects[1], f"{key}.A/B") + collect_leaf_differences(camera_objects[1], camera_objects[2], f"{key}.B/C"))
    common_bc = set(manifests["B"]["captures"]) & set(manifests["C"]["captures"])
    for key in sorted(common_bc - common_all):
        b_camera = (manifests["B"]["captures"][key].get("_metadata") or {}).get("camera")
        c_camera = (manifests["C"]["captures"][key].get("_metadata") or {}).get("camera")
        if b_camera != c_camera:
            pose_differences.extend(collect_leaf_differences(b_camera, c_camera, f"{key}.B/C"))
    comparisons.append({"name": "A / B / C · native camera pose and frame", "equal": not pose_differences, "differences": pose_differences})
    if pose_differences:
        errors.append(f"native camera pose differs across matching captures ({len(pose_differences)} fields)")
    return comparisons


def valid_percentiles(value: Any, label: str, errors: list[str], *, nullable: bool = False) -> bool:
    if value is None:
        if not nullable:
            errors.append(f"{label} is missing")
            return False
        return True
    if not isinstance(value, dict):
        errors.append(f"{label} must be an object with p50/p95/p99")
        return False
    good = True
    for key in ("p50", "p95", "p99"):
        item = value.get(key)
        if not isinstance(item, (int, float)) or isinstance(item, bool) or not math.isfinite(float(item)) or item < 0:
            errors.append(f"{label}.{key} must be a finite non-negative number")
            good = False
    return good


def effect_scenario(run: dict[str, Any]) -> str:
    effects = run.get("effects")
    if not isinstance(effects, dict):
        return "default"
    normalized = dict(effects)
    if "volume" not in normalized and "volumetric" in normalized:
        normalized["volume"] = normalized["volumetric"]
    required = ("ibl", "ao", "volume", "bloom", "aa")
    if not all(isinstance(normalized.get(key), bool) for key in required):
        return "incomplete"
    if all(normalized[key] is False for key in required):
        return "off"
    if all(normalized[key] is True for key in required):
        return "default"
    return "mixed"
def vsync_identity(value: Any) -> dict[str, Any] | None:
    if not isinstance(value, dict):
        return None
    return {key: value.get(key) for key in ("enabled", "present_mode", "wait_included")}


def percentile_alias(run: dict[str, Any], name: str) -> Any:
    aliases = {
        "warmup_frames": ("warmup_frames", "warmup_frames_recorded", "warmup_frames_requested"),
        "sample_frames": ("sample_frames", "sample_frames_recorded", "sample_frames_requested"),
    }
    for key in aliases.get(name, (name,)):
        if key in run:
            return run[key]
    return None


def add_raw_file_url(raw: Any, stage_dir: Path, output: Path, context: str, errors: list[str]) -> tuple[str | None, dict[str, Any] | None]:
    if isinstance(raw, str):
        raw_path, expected_hash = raw, None
    elif isinstance(raw, dict):
        raw_path = next((raw.get(key) for key in ("samples_file", "raw_file", "file", "path") if raw.get(key)), None)
        expected_hash = raw.get("sha256")
    else:
        raw_path, expected_hash = None, None
    if not raw_path:
        errors.append(f"{context} raw run must name its original recorder JSON file")
        return None, None
    try:
        resolved = secure_path(stage_dir, raw_path, context)
        if resolved is None:
            return None, None
        if expected_hash is not None and (not is_sha(expected_hash) or sha256_file(resolved) != expected_hash.lower()):
            errors.append(f"{context} raw file SHA-256 mismatch")
        raw_data = json_object(load_json(resolved, context), context)
        return rel_url(resolved, output), raw_data
    except ReportError as exc:
        errors.append(str(exc))
        return None, None
def raw_log_urls(raw: Any, raw_doc: dict[str, Any] | None, stage_dir: Path, output: Path,
                 context: str, errors: list[str]) -> list[dict[str, str]]:
    if isinstance(raw, str):
        raw_path = raw
    elif isinstance(raw, dict):
        raw_path = next((raw.get(key) for key in ("samples_file", "raw_file", "file", "path") if raw.get(key)), None)
    else:
        raw_path = None
    if not isinstance(raw_path, str) or not isinstance(raw_doc, dict):
        errors.append(f"{context} raw timing JSON must preserve its declared recorder run_log")
        return []
    declared = raw_doc.get("run_log")
    expected = PurePosixPath(raw_path).with_suffix(".log").as_posix()
    if declared != expected:
        errors.append(f"{context} run_log must name the adjacent recorder log {expected!r}")
        return []
    try:
        recorder_log = secure_path(stage_dir, declared, f"{context} recorder log")
    except ReportError as exc:
        errors.append(str(exc))
        return []
    result = [{"url": rel_url(recorder_log, output), "label": "原始计时日志",
               "sha256": sha256_file(recorder_log)}]
    stem = PurePosixPath(raw_path).stem
    session_log = secure_path(stage_dir, f"session/{stem}.log", f"{context} session log", required=False)
    if session_log is not None and session_log.is_file():
        result.append({"url": rel_url(session_log, output), "label": "会话日志",
                       "sha256": sha256_file(session_log)})
    return result


def values_distribution(values: list[float]) -> dict[str, float]:
    array = np.asarray(values, dtype=np.float64)
    result = np.percentile(array, [50, 95, 99], method="linear")
    return {"p50": float(result[0]), "p95": float(result[1]), "p99": float(result[2])}


def compare_number(actual: Any, expected: float, label: str, errors: list[str], *, tolerance: float = 1e-6) -> None:
    if not isinstance(actual, (int, float)) or isinstance(actual, bool) or not math.isfinite(float(actual)):
        errors.append(f"{label} must be a finite number independently recomputed from raw samples")
    elif not math.isclose(float(actual), float(expected), rel_tol=1e-9, abs_tol=tolerance):
        errors.append(f"{label} disagrees with raw samples (reported {actual}, recomputed {expected})")


def validate_raw_runs(stage: str, run: dict[str, Any], raw_docs: list[dict[str, Any]], device: dict[str, Any], context: str, errors: list[str], expected_assets: list[dict[str, Any]] | None = None) -> None:
    if len(raw_docs) != 3:
        return
    rounds = []
    aggregate_samples: list[dict[str, Any]] = []
    for index, raw in enumerate(raw_docs):
        raw_context = f"{context} raw round {index + 1}"
        if raw.get("schema_version") != SCHEMA_VERSION:
            errors.append(f"{raw_context} schema_version must be {SCHEMA_VERSION}")
        expected_version = "A" if stage == "A" else "current"
        if raw.get("version") != expected_version:
            errors.append(f"{raw_context} version must identify {expected_version!r}")
        if stage in ("B", "C"):
            raw_settings, aggregate_settings = raw.get("render_settings"), run.get("render_settings")
            if not isinstance(raw_settings, dict) or not isinstance(aggregate_settings, dict):
                errors.append(f"{raw_context} must preserve effective render_settings")
            elif collect_leaf_differences(aggregate_settings, raw_settings):
                errors.append(f"{raw_context} render_settings differ from the benchmark aggregate")
        validate_native_asset_identity(
            stage, "passed", raw, raw, {"asset_identity": raw.get("assetIdentity")},
            expected_assets or [], raw_context, errors,
        )
        if stage != "C" and "assetIdentity" in raw:
            errors.append(f"{raw_context} non-C benchmark raw sidecar must not declare assetIdentity")
        if raw.get("width") != run.get("width") or raw.get("height") != run.get("height"):
            errors.append(f"{raw_context} resolution differs from aggregate")
        if raw.get("resolution_stable") is not True:
            errors.append(f"{raw_context} resolution_stable must be true")
        round_id = raw.get("round")
        rounds.append(round_id)
        if raw.get("warmup_frames_requested") != 120 or raw.get("warmup_frames_recorded") != 120:
            errors.append(f"{raw_context} must record exactly 120 warmup frames")
        if raw.get("sample_frames_requested") != 600 or raw.get("sample_frames_recorded") != 600:
            errors.append(f"{raw_context} must record exactly 600 sampled frames")
        samples = raw.get("samples")
        if not isinstance(samples, list) or len(samples) != 600:
            errors.append(f"{raw_context} must contain exactly 600 measured samples")
            continue
        if raw.get("presented_frames") != 600:
            errors.append(f"{raw_context} presented_frames must be 600")
        for sample_index, sample in enumerate(samples):
            if not isinstance(sample, dict):
                errors.append(f"{raw_context} samples[{sample_index}] must be an object")
                continue
            if sample.get("presented") is not True:
                errors.append(f"{raw_context} samples[{sample_index}] was not presented; invalid benchmark sample")
            if sample.get("width") != run.get("width") or sample.get("height") != run.get("height"):
                errors.append(f"{raw_context} samples[{sample_index}] extent differs from requested resolution")
            aggregate_samples.append(sample)
        raw_device = raw.get("device")
        if not isinstance(raw_device, dict):
            errors.append(f"{raw_context} lacks device metadata")
        else:
            for field in ("gpu", "driver", "api", "timestamp_queries", "memory_stats", "present_blit_timestamp_queries"):
                if raw_device.get(field) != device.get(field):
                    errors.append(f"{raw_context} device.{field} differs from benchmark")
            raw_blit_misses = raw_device.get("present_blit_query_read_misses")
            if not isinstance(raw_blit_misses, int) or isinstance(raw_blit_misses, bool) or raw_blit_misses < 0:
                errors.append(f"{raw_context} device.present_blit_query_read_misses must be a non-negative integer")
            elif raw_device.get("present_blit_timestamp_queries") is True and raw_blit_misses != 0:
                errors.append(f"{raw_context} presenter-blit timestamp query had read misses")
        raw_vsync = raw.get("vsync")
        if not isinstance(raw_vsync, dict):
            errors.append(f"{raw_context} lacks VSync/present metadata")
        elif isinstance(run.get("vsync"), dict) and vsync_identity(raw_vsync) != vsync_identity(run.get("vsync")):
            errors.append(f"{raw_context} VSync metadata differs from aggregate")
    if sorted(rounds) != [1, 2, 3]:
        errors.append(f"{context} raw round IDs must be exactly 1, 2 and 3")
    if len(aggregate_samples) != 1800:
        errors.append(f"{context} aggregate must contain 1800 raw sample records; found {len(aggregate_samples)}")
        return

    cpu_values: list[float] = []
    gpu_values: list[float] = []
    gpu_available = True
    counters: dict[str, list[float]] = {key: [] for key in ("draw_calls", "triangles", "submissions", "waits")}
    wait_components: dict[str, list[float]] = {key: [] for key in ("cpu_submit_ms", "render_wait_ms", "present_wait_ms", "other_wait_ms", "acquire_ms", "present_call_ms", "gpu_render_span_ms")}
    call_counters: dict[str, list[float]] = {key: [] for key in ("acquire_calls", "present_call_calls")}
    gpu_stage_values: dict[str, list[float]] = {}
    gpu_present_blit_values: list[float] = []
    gpu_pass_values: dict[str, list[float]] = {}
    gpu_pass_keys: set[str] | None = None
    for index, sample in enumerate(aggregate_samples):
        cpu = sample.get("cpu_frame_ms")
        if not isinstance(cpu, (int, float)) or isinstance(cpu, bool) or not math.isfinite(float(cpu)) or cpu < 0:
            errors.append(f"{context} sample {index} has invalid cpu_frame_ms")
        else:
            cpu_values.append(float(cpu))
        gpu = sample.get("gpu_frame_ms")
        if gpu is None:
            gpu_available = False
        elif not isinstance(gpu, (int, float)) or isinstance(gpu, bool) or not math.isfinite(float(gpu)) or gpu < 0:
            errors.append(f"{context} sample {index} has invalid gpu_frame_ms")
        else:
            gpu_values.append(float(gpu))
        if device.get("timestamp_queries") is True and gpu is None:
            errors.append(f"{context} sample {index} lacks GPU frame timing despite available timestamp queries")
        if device.get("timestamp_queries") is False and gpu is not None:
            errors.append(f"{context} sample {index} reports GPU frame timing without timestamp capability")
        for key in counters:
            value = sample.get(key)
            if not isinstance(value, (int, float)) or isinstance(value, bool) or not math.isfinite(float(value)) or value < 0:
                errors.append(f"{context} sample {index} has invalid {key}")
            else:
                counters[key].append(float(value))
        for key in wait_components:
            value = sample.get(key)
            if key == "gpu_render_span_ms" and value is None and device.get("timestamp_queries") is False:
                continue
            if not isinstance(value, (int, float)) or isinstance(value, bool) or not math.isfinite(float(value)) or value < 0:
                errors.append(f"{context} sample {index} has invalid {key}")
            else:
                wait_components[key].append(float(value))
        passes = sample.get("gpu_passes_ms")
        stages = sample.get("gpu_stages_ms")
        if isinstance(stages, dict):
            for name, value in stages.items():
                if value is None:
                    continue
                if isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(float(value)) and value >= 0:
                    gpu_stage_values.setdefault(name, []).append(float(value))
                else:
                    errors.append(f"{context} sample {index} has invalid gpu_stages_ms.{name}")
        if device.get("timestamp_queries") is False and isinstance(stages, dict) and any(value is not None for value in stages.values()):
            errors.append(f"{context} sample {index} reports legacy GPU stage timing without timestamp capability")
        if gpu is not None:
            if not isinstance(stages, dict):
                errors.append(f"{context} sample {index} lacks isolated GPU stage measurements")
            else:
                isolated = [stages.get(name) for name in ("clear", "sky", "shadow", "scene")]
                if all(isinstance(value, (int, float)) and math.isfinite(float(value)) and value >= 0 for value in isolated):
                    compare_number(gpu, float(sum(isolated)), f"{context} sample {index} gpu_frame_ms stage sum", errors)
                else:
                    errors.append(f"{context} sample {index} GPU stage timings are incomplete")
        if stage in ("B", "C") and device.get("timestamp_queries") is True and (not isinstance(passes, dict) or not passes):
            errors.append(f"{context} sample {index} lacks dynamic gpu_passes_ms labels")
        if stage in ("B", "C") and device.get("timestamp_queries") is False and passes is not None and not isinstance(passes, dict):
            errors.append(f"{context} sample {index} gpu_passes_ms must be a mapping or null when timestamps are unavailable")
        if isinstance(passes, dict):
            current_keys = set(passes)
            if stage in ("B", "C") and gpu_pass_keys is not None and current_keys != gpu_pass_keys:
                errors.append(f"{context} sample {index} gpu_passes_ms stage labels are inconsistent")
            if gpu_pass_keys is None:
                gpu_pass_keys = current_keys
            for name, value in passes.items():
                if not isinstance(name, str) or not name:
                    errors.append(f"{context} sample {index} has an empty GPU pass name")
                elif value is None:
                    continue
                elif isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(float(value)) and value >= 0:
                    gpu_pass_values.setdefault(name, []).append(float(value))
                else:
                    errors.append(f"{context} sample {index} has invalid gpu_passes_ms.{name}")
        for key in call_counters:
            value = sample.get(key)
            if not isinstance(value, (int, float)) or isinstance(value, bool) or not math.isfinite(float(value)) or value < 0:
                errors.append(f"{context} sample {index} has invalid {key}")
            else:
                call_counters[key].append(float(value))
        blit = sample.get("gpu_present_blit_ms")
        if device.get("present_blit_timestamp_queries") is True:
            if not isinstance(blit, (int, float)) or isinstance(blit, bool) or not math.isfinite(float(blit)) or blit < 0:
                errors.append(f"{context} sample {index} lacks a valid gpu_present_blit_ms timestamp")
            else:
                gpu_present_blit_values.append(float(blit))
        elif blit is not None:
            errors.append(f"{context} sample {index} reports presenter-blit timing without timestamp capability")
    if len(cpu_values) == 1800 and isinstance(run.get("cpu_frame_ms"), dict):
        expected = values_distribution(cpu_values)
        for percentile, value in expected.items():
            compare_number(run["cpu_frame_ms"].get(percentile), value, f"{context} cpu_frame_ms.{percentile}", errors)
    if gpu_available and len(gpu_values) == 1800 and isinstance(run.get("gpu_frame_ms"), dict):
        expected = values_distribution(gpu_values)
        for percentile, value in expected.items():
            compare_number(run["gpu_frame_ms"].get(percentile), value, f"{context} gpu_frame_ms.{percentile}", errors)
    elif not gpu_available and run.get("gpu_frame_ms") is not None:
        errors.append(f"{context} reports GPU timing although raw sample timestamps are unavailable")

    for key, values in counters.items():
        if len(values) != 1800:
            continue
        compare_number(run.get(key), float(np.median(values)), f"{context} {key} median", errors)
        compare_number(run.get(f"{key}_total"), float(np.sum(np.asarray(values, dtype=np.float64))), f"{context} {key}_total", errors)
    run["_wait_distributions"] = {key: values_distribution(values) for key, values in wait_components.items() if len(values) == 1800}
    if device.get("present_blit_timestamp_queries") is True and len(gpu_present_blit_values) == 1800:
        blit_distribution = values_distribution(gpu_present_blit_values)
        reported_blit = run.get("gpu_present_blit_ms")
        if not isinstance(reported_blit, dict):
            errors.append(f"{context} lacks the separate gpu_present_blit_ms distribution")
        else:
            for percentile, value in blit_distribution.items():
                compare_number(reported_blit.get(percentile), value, f"{context} gpu_present_blit_ms.{percentile}", errors)
        run["_present_blit_distribution"] = reported_blit
    elif device.get("present_blit_timestamp_queries") is False:
        if run.get("gpu_present_blit_ms") is not None:
            errors.append(f"{context} presenter-blit distribution must be null when capability is unavailable")
        if not (run.get("gpu_present_blit_unavailable_reason") or run.get("gpu_present_blit_reason")):
            errors.append(f"{context} missing presenter-blit timestamp unavailability reason")
        run["_present_blit_distribution"] = None
    run["_call_counters"] = {key: {"median": float(np.median(values)), "total": float(np.sum(np.asarray(values, dtype=np.float64)))} for key, values in call_counters.items() if len(values) == 1800}
    reported_stages = run.get("gpu_stages_ms")
    if device.get("timestamp_queries") is True:
        if not isinstance(reported_stages, dict):
            errors.append(f"{context} lacks GPU per-stage percentile measurements")
        for required_stage in ("clear", "sky", "shadow", "scene"):
            if len(gpu_stage_values.get(required_stage, [])) != 1800:
                errors.append(f"{context} raw samples lack 1800 {required_stage} GPU timestamps")
            if not isinstance((reported_stages or {}).get(required_stage), dict):
                errors.append(f"{context} aggregate lacks gpu_stages_ms.{required_stage}")
    if isinstance(reported_stages, dict):
        for name, values in gpu_stage_values.items():
            if len(values) == 1800 and isinstance(reported_stages.get(name), dict):
                expected = values_distribution(values)
                for percentile, value in expected.items():
                    compare_number(reported_stages[name].get(percentile), value, f"{context} gpu_stages_ms.{name}.{percentile}", errors)
    if device.get("timestamp_queries") is False and reported_stages is not None:
        if not isinstance(reported_stages, dict):
            errors.append(f"{context} gpu_stages_ms must be null or a mapping when timestamps are unavailable")
        elif any(isinstance(value, dict) and any(value.get(key) is not None for key in ("p50", "p95", "p99")) or isinstance(value, (int, float)) for value in reported_stages.values()):
            errors.append(f"{context} reports legacy GPU stage distributions without timestamp capability")
    reported_passes = run.get("gpu_passes_ms")
    if stage in ("B", "C") and device.get("timestamp_queries") is True and not isinstance(reported_passes, dict):
        errors.append(f"{context} lacks dynamically aggregated gpu_passes_ms")
    if stage in ("B", "C") and device.get("timestamp_queries") is True and not any(gpu_pass_values.values()):
        errors.append(f"{context} has no measured GPU graph-pass intervals")
    if stage in ("B", "C") and device.get("timestamp_queries") is False and any(gpu_pass_values.values()):
        errors.append(f"{context} reports GPU graph-pass intervals although timestamps are unavailable")
    if isinstance(reported_passes, dict):
        if stage in ("B", "C") and gpu_pass_keys is not None and set(reported_passes) != gpu_pass_keys:
            errors.append(f"{context} gpu_passes_ms aggregate labels disagree with raw samples")
        for name in set(reported_passes) | set(gpu_pass_values):
            values = gpu_pass_values.get(name, [])
            reported = reported_passes.get(name)
            if values:
                if not isinstance(reported, dict):
                    errors.append(f"{context} gpu_passes_ms.{name} is missing its measured distribution")
                else:
                    expected = values_distribution(values)
                    for percentile, value in expected.items():
                        compare_number(reported.get(percentile), value, f"{context} gpu_passes_ms.{name}.{percentile}", errors)
            elif reported is not None:
                errors.append(f"{context} gpu_passes_ms.{name} must be null because no raw interval was measured")
    raw_memory = [raw.get("peak_memory_bytes") for raw in raw_docs]
    if raw_memory and all(isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(float(value)) and value >= 0 for value in raw_memory):
        if run.get("peak_memory_bytes") is None or run.get("peak_memory_bytes") != max(raw_memory):
            errors.append(f"{context} peak_memory_bytes disagrees with raw per-round memory measurements")
    elif raw_memory and all(value is None for value in raw_memory):
        if run.get("peak_memory_bytes") is not None:
            errors.append(f"{context} reports peak memory that is absent from all raw rounds")
    else:
        errors.append(f"{context} raw rounds have inconsistent or invalid memory measurements")

def validate_benchmark(stage: str, evidence_root: Path, output: Path, errors: list[str],
                       expected_source_commit: str | None = None,
                       expected_render_settings: dict[str, Any] | None = None,
                       expected_assets: list[dict[str, Any]] | None = None) -> dict[str, Any]:
    stage_dir = evidence_root / stage
    path = secure_path(evidence_root, f"{stage}/benchmark.json", f"{stage} benchmark")
    assert path is not None
    data = json_object(load_json(path, f"{stage} benchmark"), f"{stage} benchmark")
    if data.get("schema_version") != SCHEMA_VERSION:
        errors.append(f"{stage}/benchmark.json schema_version must be {SCHEMA_VERSION}")
    if data.get("stage") != stage:
        errors.append(f"{stage}/benchmark.json stage must be {stage}")
    build = data.get("build")
    if not isinstance(build, dict):
        errors.append(f"{stage}/benchmark.json build must record the measured source identity")
    else:
        build_commit = build.get("git_commit")
        if not is_git_commit(build_commit):
            errors.append(f"{stage}/benchmark.json build.git_commit must be a full Git commit ID")
        elif expected_source_commit is not None and build_commit != expected_source_commit:
            errors.append(f"{stage}/benchmark.json build.git_commit disagrees with manifest source_commit")
        benchmark_executable_sha256 = build.get("executable_sha256")
        if not is_sha(benchmark_executable_sha256):
            errors.append(f"{stage}/benchmark.json build.executable_sha256 must be a SHA-256 digest")
        if not is_sha(build.get("shader_sha256")):
            errors.append(f"{stage}/benchmark.json build.shader_sha256 must be a SHA-256 digest")
    runs = data.get("runs")
    if not isinstance(runs, list) or not runs:
        errors.append(f"{stage}/benchmark.json runs must be non-empty")
        runs = []
    device = data.get("device")
    if not isinstance(device, dict) or not device:
        errors.append(f"{stage}/benchmark.json device must identify the measured device")
        device = {}
    for key in ("gpu", "driver", "api"):
        if device.get(key) in (None, ""):
            errors.append(f"{stage}/benchmark.json device.{key} is required")
    for key in ("timestamp_queries", "memory_stats", "present_blit_timestamp_queries"):
        if not isinstance(device.get(key), bool):
            errors.append(f"{stage}/benchmark.json device.{key} must be a boolean capability")
    blit_misses = device.get("present_blit_query_read_misses")
    if not isinstance(blit_misses, int) or isinstance(blit_misses, bool) or blit_misses < 0:
        errors.append(f"{stage}/benchmark.json device.present_blit_query_read_misses must be a non-negative integer")
    elif device.get("present_blit_timestamp_queries") is True and blit_misses != 0:
        errors.append(f"{stage}/benchmark.json presenter-blit timestamp queries had read misses")
    if device.get("timestamp_queries") is False and not device.get("timestamp_query_reason"):
        errors.append(f"{stage}/benchmark.json lacks reason for unavailable GPU timestamps")
    if device.get("memory_stats") is False and not device.get("memory_stats_reason"):
        errors.append(f"{stage}/benchmark.json lacks reason for unavailable memory statistics")
    path_info = data.get("path")
    if not isinstance(path_info, dict) or path_info.get("frames") != 480 or path_info.get("fixed_hz") != 60:
        errors.append(f"{stage}/benchmark.json path must identify the fixed 480-frame, 60 Hz camera path")
    prepared = []
    scenarios: dict[tuple[int, int, str], list[dict[str, Any]]] = {}
    vsync_global = data.get("vsync")
    for index, raw in enumerate(runs):
        context = f"{stage} benchmark runs[{index}]"
        run = json_object(raw, context)
        width, height = run.get("width"), run.get("height")
        if (width, height) not in ((1280, 720), (2560, 1440)):
            errors.append(f"{context} resolution must be 1280x720 or 2560x1440")
        if run.get("resolution_stable") is False:
            errors.append(f"{context} resolution_stable is false")
        warmup = percentile_alias(run, "warmup_frames")
        samples = percentile_alias(run, "sample_frames")
        if warmup != 120 or run.get("warmup_frames_recorded", warmup) != 120 or run.get("warmup_frames_requested", 120) != 120:
            errors.append(f"{context} must record 120 warmup frames per round")
        if samples != 600 or run.get("sample_frames_recorded", samples) != 600 or run.get("sample_frames_requested", 600) != 600:
            errors.append(f"{context} must record 600 sampled frames per round")
        rounds = run.get("rounds_recorded", run.get("rounds"))
        raw_runs = run.get("raw_runs")
        if rounds != 3:
            errors.append(f"{context} rounds_recorded must be 3")
        if not isinstance(raw_runs, list) or len(raw_runs) != 3:
            errors.append(f"{context} must preserve exactly three raw round files in raw_runs")
            raw_runs = raw_runs if isinstance(raw_runs, list) else []
        run["_raw_run_urls"] = []
        run["_raw_log_urls"] = []
        raw_docs = []
        for raw_index, raw_run in enumerate(raw_runs):
            raw_url, raw_doc = add_raw_file_url(raw_run, stage_dir, output, f"{context} raw_runs[{raw_index}]", errors)
            if raw_url:
                run["_raw_run_urls"].append(raw_url)
            round_logs = raw_log_urls(raw_run, raw_doc, stage_dir, output,
                                      f"{context} raw_runs[{raw_index}]", errors)
            run["_raw_log_urls"].extend(round_logs)
            if raw_doc:
                raw_docs.append(raw_doc)

        effects = run.get("effects")
        scenario = "default" if stage == "A" else effect_scenario(run)
        if stage in ("B", "C") and scenario in ("incomplete", "mixed"):
            errors.append(f"{context} must record all five default effect booleans as true or the combined-off set as false")
        if stage in ("B", "C") and scenario == "off" and any(effects.get(key, effects.get("volumetric")) is not False for key in ("ibl", "ao", "volume", "bloom", "aa")):
            errors.append(f"{context} combined effects-off scenario must disable IBL, AO, volume, Bloom and AA")
        if stage == "B" and not isinstance(effects, dict):
            errors.append(f"{context} must identify actual effect booleans")
        if stage == "B" and scenario not in ("default", "off"):
            errors.append(f"{context} B effects must be all enabled or one combined all-off scenario")
        if stage in ("B", "C"):
            if not isinstance(expected_render_settings, dict):
                errors.append(f"{context} has no manifest render_settings to bind benchmark results")
            else:
                expected_run_settings = dict(expected_render_settings)
                if scenario == "off":
                    for effect in ("ibl", "ao", "volume", "bloom", "aa"):
                        expected_run_settings[effect] = False
                observed_settings = run.get("render_settings")
                if not isinstance(observed_settings, dict):
                    errors.append(f"{context} must preserve its effective render_settings")
                else:
                    settings_differences = collect_leaf_differences(expected_run_settings, observed_settings)
                    if settings_differences:
                        errors.append(f"{context} effective render_settings disagree with the stage manifest: {settings_differences[:5]}")

        cpu = run.get("cpu_frame_ms")
        valid_percentiles(cpu, f"{context} cpu_frame_ms", errors)
        gpu = run.get("gpu_frame_ms")
        if gpu is None:
            if not (run.get("gpu_unavailable_reason") or device.get("timestamp_query_reason") or device.get("timestamp_queries") is False):
                errors.append(f"{context} GPU timing is null without a device capability reason")
        else:
            valid_percentiles(gpu, f"{context} gpu_frame_ms", errors)
        stages_gpu = run.get("gpu_stages_ms")
        if stages_gpu is not None:
            if not isinstance(stages_gpu, dict):
                errors.append(f"{context} gpu_stages_ms must be a mapping of stage names to distributions")
            else:
                for gpu_stage, distribution in stages_gpu.items():
                    valid_percentiles(distribution, f"{context} gpu_stages_ms.{gpu_stage}", errors, nullable=True)
        graph_passes = run.get("gpu_passes_ms")
        if stage in ("B", "C") and device.get("timestamp_queries") is True and not isinstance(graph_passes, dict):
            errors.append(f"{context} gpu_passes_ms must map graph stage names to measured distributions")
        if stage in ("B", "C") and device.get("timestamp_queries") is False and graph_passes is not None and not isinstance(graph_passes, dict):
            errors.append(f"{context} gpu_passes_ms must be a graph-stage map or null when timestamps are unavailable")
        if isinstance(graph_passes, dict):
            for pass_name, distribution in graph_passes.items():
                if not isinstance(pass_name, str) or not pass_name:
                    errors.append(f"{context} gpu_passes_ms contains an empty pass name")
                valid_percentiles(distribution, f"{context} gpu_passes_ms.{pass_name}", errors, nullable=True)
        for key in ("draw_calls", "triangles", "submissions", "waits"):
            value = run.get(key)
            if not isinstance(value, (int, float)) or isinstance(value, bool) or not math.isfinite(float(value)) or value < 0:
                errors.append(f"{context} {key} must be a non-negative per-frame measured count")
            total_key = f"{key}_total"
            total = run.get(total_key)
            if not isinstance(total, (int, float)) or isinstance(total, bool) or not math.isfinite(float(total)) or total < 0:
                errors.append(f"{context} {total_key} must report the aggregate counter")
        if run.get("peak_memory_bytes") is None:
            if not (run.get("memory_metric") or run.get("memory_unavailable_reason")):
                errors.append(f"{context} memory is null without a metric description or unavailable reason")
        elif not isinstance(run.get("peak_memory_bytes"), (int, float)) or run.get("peak_memory_bytes") < 0:
            errors.append(f"{context} peak_memory_bytes must be non-negative or null")

        vsync = run.get("vsync", vsync_global)
        if not isinstance(vsync, dict):
            errors.append(f"{context} must record VSync/present-wait behavior")
            vsync = {}
        if isinstance(vsync_global, dict) and isinstance(run.get("vsync"), dict) and vsync_identity(run.get("vsync")) != vsync_identity(vsync_global):
            errors.append(f"{context} VSync metadata disagrees with benchmark-level VSync settings")
        for key in ("enabled", "present_mode", "wait_included"):
            if key not in vsync:
                errors.append(f"{context} VSync metadata lacks {key}")
        if not isinstance(vsync.get("enabled"), bool) or not isinstance(vsync.get("wait_included"), bool) or not isinstance(vsync.get("present_mode"), str) or not vsync.get("present_mode"):
            errors.append(f"{context} VSync enabled/wait_included must be booleans and present_mode non-empty")
        run["vsync"] = vsync
        run["rounds"] = rounds
        run["warmup_frames"] = warmup
        run["sample_frames"] = samples
        run["effects_label"] = ("combined effects off" if scenario == "off" else "default pipeline" if stage != "A" else "A original")
        validate_raw_runs(stage, run, raw_docs, device, context, errors, expected_assets)
        sample_file = run.get("samples_file")
        if not sample_file:
            errors.append(f"{context} is missing the combined samples_file")
        else:
            sample_path = secure_path(stage_dir, sample_file, f"{context} samples_file")
            if sample_path:
                run["_samples_url"] = rel_url(sample_path, output)
                combined_samples = load_json(sample_path, f"{context} samples_file")
                expected_samples = [sample for raw_doc in raw_docs for sample in raw_doc.get("samples", [])]
                if not isinstance(combined_samples, list) or len(combined_samples) != 1800:
                    errors.append(f"{context} samples_file must contain 1800 frame samples")
                elif combined_samples != expected_samples:
                    errors.append(f"{context} samples_file does not match the raw round files")
        prepared.append(run)
        if isinstance(width, int) and isinstance(height, int):
            scenarios.setdefault((width, height, scenario), []).append(run)

    for size in ((1280, 720), (2560, 1440)):
        expected_scenarios = ("default", "off") if stage == "B" else ("default",)
        for scenario in expected_scenarios:
            group = scenarios.get((size[0], size[1], scenario), [])
            if len(group) != 1 or group[0].get("rounds") != 3:
                errors.append(f"{stage} benchmark needs exactly one 3-round aggregate for {size[0]}x{size[1]} {scenario} (found {len(group)})")
        if stage == "B" and not scenarios.get((size[0], size[1], "off")):
            errors.append(f"B benchmark missing combined added-effects-off run at {size[0]}x{size[1]}")
        if stage == "B":
            default_group = scenarios.get((size[0], size[1], "default"), [])
            off_group = scenarios.get((size[0], size[1], "off"), [])
            if len(default_group) == 1 and len(off_group) == 1 and vsync_identity(default_group[0].get("vsync")) != vsync_identity(off_group[0].get("vsync")):
                errors.append(f"B effects-off and default runs must use identical VSync settings at {size[0]}x{size[1]}")
    vsync_summary = vsync_global or next((run.get("vsync") for run in prepared if isinstance(run.get("vsync"), dict)), None)
    return {"stage": stage, "device": device, "vsync": vsync_summary, "runs": prepared, "source_url": rel_url(path, output), "source": data}


def validate_benchmark_consistency(benchmarks: dict[str, dict[str, Any]], errors: list[str]) -> list[dict[str, Any]]:
    comparisons: list[dict[str, Any]] = []
    identities = {stage: {key: value for key, value in item["device"].items() if key in ("gpu", "driver", "api", "icd", "timestamp_queries", "memory_stats", "present_blit_timestamp_queries")} for stage, item in benchmarks.items()}
    if any(not identities[stage].get("gpu") or not identities[stage].get("driver") for stage in STAGES):
        errors.append("benchmark device metadata must include GPU and driver identity for A, B and C")
    differences = []
    for stage in ("B", "C"):
        differences.extend(collect_leaf_differences(identities["A"], identities[stage], f"A/{stage}"))
    comparisons.append({"name": "A / B / C · benchmark device and driver", "equal": not differences, "differences": differences})
    if differences:
        errors.append("benchmark device or driver differs across A/B/C; hardware timing is not comparable")

    build_rows = {
        stage: ((benchmarks.get(stage, {}).get("source") or {}).get("build") or {})
        for stage in ("B", "C")
    }
    desktop_differences = collect_leaf_differences(
        {key: build_rows["B"].get(key) for key in ("executable_sha256", "shader_sha256")},
        {key: build_rows["C"].get(key) for key in ("executable_sha256", "shader_sha256")},
        "benchmark.desktop",
    )
    comparisons.append({
        "name": "B / C · desktop benchmark executable and shaders",
        "equal": not desktop_differences,
        "differences": desktop_differences,
    })
    if desktop_differences:
        errors.append("B/C benchmark desktop executable or shader digest differs; do not compare timing runs")

    vsync_by_key = {}
    for stage, item in benchmarks.items():
        for run in item["runs"]:
            if stage != "A" and effect_scenario(run) != "default":
                continue
            key = (run.get("width"), run.get("height"))
            vsync_by_key.setdefault(key, {})[stage] = vsync_identity(run.get("vsync"))
    for size, per_stage in vsync_by_key.items():
        if set(per_stage) == set(STAGES) and len({canonical_json(value) for value in per_stage.values()}) != 1:
            errors.append(f"VSync/present-wait settings differ across A/B/C for {size[0]}x{size[1]}")
    return comparisons

def p50(run: dict[str, Any] | None, metric: str) -> float | None:
    distribution = run.get(metric) if isinstance(run, dict) else None
    value = distribution.get("p50") if isinstance(distribution, dict) else None
    return float(value) if isinstance(value, (int, float)) and math.isfinite(float(value)) else None


def relative_delta(new: float | None, baseline: float | None) -> tuple[float | None, float | None]:
    if new is None or baseline is None:
        return None, None
    delta = new - baseline
    return delta, (100.0 * delta / baseline if baseline != 0 else None)


def derive_performance_insights(benchmarks: dict[str, dict[str, Any]]) -> dict[str, Any]:
    def pick(stage: str, width: int, scenario: str = "default") -> dict[str, Any] | None:
        return next((run for run in benchmarks.get(stage, {}).get("runs", []) if run.get("width") == width and run.get("height") == width * 9 // 16 and ("default" if stage == "A" else effect_scenario(run)) == scenario), None)

    b_effect_cost = []
    frame_deltas = []
    for width in (1280, 2560):
        default_b, no_effects = pick("B", width), pick("B", width, "off")
        cpu_delta, cpu_percent = relative_delta(p50(default_b, "cpu_frame_ms"), p50(no_effects, "cpu_frame_ms"))
        gpu_delta, gpu_percent = relative_delta(p50(default_b, "gpu_frame_ms"), p50(no_effects, "gpu_frame_ms"))
        if default_b and no_effects:
            b_effect_cost.append({"width": width, "height": width * 9 // 16, "cpu_delta_ms": cpu_delta, "cpu_delta_percent": cpu_percent, "gpu_delta_ms": gpu_delta, "gpu_delta_percent": gpu_percent})
        for before, after, label in ((pick("A", width), default_b, "A→B"), (default_b, pick("C", width), "B→C")):
            if before and after:
                c_delta, c_percent = relative_delta(p50(after, "cpu_frame_ms"), p50(before, "cpu_frame_ms"))
                g_delta, g_percent = relative_delta(p50(after, "gpu_frame_ms"), p50(before, "gpu_frame_ms"))
                frame_deltas.append({"comparison": label, "width": width, "height": width * 9 // 16, "cpu_delta_ms": c_delta, "cpu_delta_percent": c_percent, "gpu_delta_ms": g_delta, "gpu_delta_percent": g_percent})

    suggestions = {
        "clear": "检查颜色 / 深度目标清理次数与资源复用，避免重复清理并保持帧图读写依赖正确。",
        "sky": "检查天空 / IBL 采样与预过滤环境贴图；优先评估预计算或较低分辨率采样，并在同机位复测。",
        "shadow": "优先检查阴影投射物数量、贴图尺寸与 PCF 采样预算；逐项调整后复测接触阴影质量。",
        "scene": "检查不透明绘制的 overdraw、材质切换和三角形规模；从裁剪 / 批处理入手，保持资产与灯光输入不变。",
        "opaque": "检查不透明图元的 overdraw、材质切换和三角形规模；逐项评估裁剪 / 批处理，并以固定机位复测。",
        "bloom": "检查 Bloom 降采样层级和上采样半径；用单独的效果关闭图确认质量变化。",
        "ao": "检查 AO 采样数、半径和降噪分辨率；优先降低开销而不破坏接触层次。",
        "volumetric": "检查体积光步进数、遮挡采样和低分辨率合成；保持阴影输入一致后对照测量。",
        "volume": "检查体积光步进数、遮挡采样和低分辨率合成；保持阴影输入一致后对照测量。",
        "fog": "检查雾化采样与合成分辨率，避免全屏带宽开销；逐项关闭后复测层次。",
        "post": "检查后处理的采样与目标分辨率；单独测量各阶段并避免额外读回。",
    }
    reference = pick("B", 1280)
    stage_times = (reference.get("gpu_passes_ms") or reference.get("gpu_stages_ms")) if reference else None
    top_gpu_stages = []
    if isinstance(stage_times, dict):
        for stage_name, distribution in stage_times.items():
            value = distribution.get("p50") if isinstance(distribution, dict) else None
            if isinstance(value, (int, float)) and math.isfinite(float(value)):
                lower = stage_name.lower()
                suggestion = next((text for key, text in suggestions.items() if key in lower), "检查该阶段的带宽、采样和分辨率预算；以可复现配置逐项复测。")
                top_gpu_stages.append({"stage": stage_name, "p50_ms": float(value), "suggestion": suggestion})
    top_gpu_stages.sort(key=lambda item: item["p50_ms"], reverse=True)
    return {"b_effect_cost": b_effect_cost, "frame_deltas": frame_deltas, "top_gpu_stages": top_gpu_stages[:3], "gpu_stage_reference": "B default 1280×720 GPU graph-pass P50" if top_gpu_stages else None}


def load_build_metrics(evidence_root: Path, output: Path, errors: list[str]) -> dict[str, Any] | None:
    path = evidence_root / "build_metrics.json"
    if not path.is_file():
        errors.append("missing required build-cost evidence: build_metrics.json")
        return None
    path = secure_path(evidence_root, "build_metrics.json", "build metrics")
    assert path is not None
    data = json_object(load_json(path, "build metrics"), "build_metrics.json")
    if data.get("schema_version") != SCHEMA_VERSION:
        errors.append(f"build_metrics.json schema_version must be {SCHEMA_VERSION}")
    if not isinstance(data.get("environment"), dict) or not data.get("environment"):
        errors.append("build_metrics.json environment must describe the measurement host")
    builds = data.get("builds")
    if not isinstance(builds, list) or not builds:
        errors.append("build_metrics.json builds must be a non-empty array")
        builds = []
    seen_ids: set[str] = set()
    required_fields = (
        "id", "stage", "status", "preset", "configure_command", "build_command",
        "started_utc", "finished_utc", "cold_build_seconds",
        "shader_incremental_seconds", "peak_memory_bytes",
        "build_directory_bytes", "build_directory", "dependencies", "notes",
    )
    metric_fields = ("cold_build_seconds", "shader_incremental_seconds", "peak_memory_bytes", "build_directory_bytes")
    for index, build in enumerate(builds):
        context = f"build_metrics.json builds[{index}]"
        if not isinstance(build, dict):
            errors.append(f"{context} must be an object")
            continue
        for key in required_fields:
            if key not in build:
                errors.append(f"{context} is missing required v1 field {key}")
        identity, stage = build.get("id"), build.get("stage")
        if not isinstance(identity, str) or not identity:
            errors.append(f"{context}.id must be non-empty")
        elif identity in seen_ids:
            errors.append(f"{context} duplicates build id {identity!r}")
        else:
            seen_ids.add(identity)
        if stage not in STAGES:
            errors.append(f"{context}.stage must be A, B or C")
        build_status = build.get("status")
        if build_status not in ("passed", "failed", "not_run"):
            errors.append(f"{context}.status must be passed, failed or not_run")
        if not isinstance(build.get("preset"), str) or not build.get("preset"):
            errors.append(f"{context}.preset must name the actual build preset")
        for key in ("configure_command", "build_command"):
            command = build.get(key)
            if not ((isinstance(command, str) and command.strip())
                    or (isinstance(command, list) and command and all(isinstance(part, str) and part for part in command))):
                errors.append(f"{context}.{key} must preserve the actual command")
        parsed_times: dict[str, datetime] = {}
        for key in ("started_utc", "finished_utc"):
            stamp = build.get(key)
            try:
                parsed_stamp = datetime.fromisoformat(stamp.replace("Z", "+00:00")) if isinstance(stamp, str) else None
                if parsed_stamp is None or parsed_stamp.tzinfo is None or parsed_stamp.utcoffset() is None or parsed_stamp.utcoffset().total_seconds() != 0:
                    raise ValueError("not a UTC timestamp")
                parsed_times[key] = parsed_stamp
            except (TypeError, ValueError):
                errors.append(f"{context}.{key} must be an ISO-8601 UTC timestamp")
        started, finished = parsed_times.get("started_utc"), parsed_times.get("finished_utc")
        if started is not None and finished is not None and finished < started:
            errors.append(f"{context} finished_utc precedes started_utc")
        if not isinstance(build.get("build_directory"), str) or not build.get("build_directory"):
            errors.append(f"{context}.build_directory must record the measured build directory")

        notes = build.get("notes")
        if not isinstance(notes, list) or any(not isinstance(note, str) or not note.strip() for note in notes):
            errors.append(f"{context}.notes must be an array of explanatory strings")
            notes = []
        if build_status == "failed":
            if not notes:
                errors.append(f"{context} failed build must explain the failure in notes")
            errors.append(f"{context} status is failed")
        elif build_status == "not_run" and not notes:
            errors.append(f"{context} not_run build must explain why in notes")
        note_text = " ".join(notes).lower()
        for metric in metric_fields:
            value = build.get(metric)
            if value is None:
                if metric.lower() not in note_text:
                    errors.append(f"{context}.{metric} is null without a specific explanatory notes entry")
            elif not isinstance(value, (int, float)) or isinstance(value, bool) or not math.isfinite(float(value)) or value < 0:
                errors.append(f"{context}.{metric} must be non-negative or explicitly null")

        dependencies = build.get("dependencies")
        if not isinstance(dependencies, list):
            errors.append(f"{context}.dependencies must be an array")
            dependencies = []
        for dep_index, dependency in enumerate(dependencies):
            dep_context = f"{context}.dependencies[{dep_index}]"
            if not isinstance(dependency, dict):
                errors.append(f"{dep_context} must be an object")
                continue
            for key in ("name", "version", "source", "origin", "sha256"):
                if key not in dependency:
                    errors.append(f"{dep_context} is missing {key}")
            name = dependency.get("name")
            if not isinstance(name, str) or not name:
                errors.append(f"{dep_context}.name must be non-empty")
                name = ""
            for key in ("source", "origin"):
                if not isinstance(dependency.get(key), str) or not dependency[key]:
                    errors.append(f"{dep_context}.{key} must identify provenance")
            version_value = dependency.get("version")
            if version_value not in (None, "") and (not isinstance(version_value, str) or not version_value.strip()):
                errors.append(f"{dep_context}.version must be a non-empty string or null")
            if version_value in (None, "") and name and not any(
                    name.lower() in note.lower() and ("version" in note.lower() or "版本" in note)
                    for note in notes):
                errors.append(f"{dep_context} has no version without a dependency-specific explanation in notes")
            checksum = dependency.get("sha256")
            if checksum not in (None, "") and not is_sha(checksum):
                errors.append(f"{dep_context}.sha256 is not a SHA-256 digest")
            if checksum in (None, "") and name and not any(
                    name.lower() in note.lower() and any(word in note.lower() for word in ("sha", "checksum", "digest", "校验", "摘要"))
                    for note in notes):
                errors.append(f"{dep_context} has no checksum without a dependency-specific explanation in notes")
        build["_report_wall_seconds"] = build.get("cold_build_seconds")
        build["_report_shader_seconds"] = build.get("shader_incremental_seconds")
        build["_report_peak_bytes"] = build.get("peak_memory_bytes")
        build["_report_directory_bytes"] = build.get("build_directory_bytes")
    data["source_url"] = rel_url(path, output)
    return data


def sidecar_path_list(root: Path, paths: Any, context: str, output: Path, errors: list[str]) -> list[str]:
    if paths is None:
        return []
    if not isinstance(paths, list):
        errors.append(f"{context} evidence must be an array of relative paths")
        return []
    result = []
    for raw in paths:
        try:
            resolved = secure_path(root, raw, f"{context} evidence")
            assert resolved is not None
            result.append(rel_url(resolved, output))
        except ReportError as exc:
            errors.append(str(exc))
    return result


def load_sidecars(evidence_root: Path, output: Path, errors: list[str]) -> tuple[list[dict[str, Any]], list[dict[str, Any]], list[dict[str, str]]]:
    tests_path = evidence_root / "tests.json"
    test_sources = []
    if tests_path.is_file():
        tests_path = secure_path(evidence_root, "tests.json", "tests sidecar")
        assert tests_path is not None
        tests_data = json_object(load_json(tests_path, "tests sidecar"), "tests.json")
        if tests_data.get("schema_version") != SCHEMA_VERSION:
            errors.append("tests.json schema_version must be 1")
        entries = tests_data.get("tests")
        if not isinstance(entries, list):
            errors.append("tests.json tests must be an array")
            entries = []
        tests_by_id: dict[str, dict[str, Any]] = {}
        for index, raw in enumerate(entries):
            context = f"tests.json tests[{index}]"
            if not isinstance(raw, dict):
                errors.append(f"{context} must be an object")
                continue
            test = dict(raw)
            identity, status = test.get("id"), test.get("status")
            if not isinstance(identity, str) or not identity:
                errors.append(f"{context} id must be non-empty")
                continue
            if status not in ("passed", "failed", "not_run"):
                errors.append(f"{context} status must be passed, failed or not_run")
            if identity in tests_by_id:
                errors.append(f"tests.json contains duplicate test id {identity}")
            if status == "not_run" and not (test.get("summary") or test.get("failure_reason")):
                errors.append(f"{context} not_run must explain why")
            if status == "failed" and not (test.get("failure_reason") or test.get("summary")):
                errors.append(f"{context} failed must include a reason")
            if status in ("passed", "failed") and not test.get("command"):
                errors.append(f"{context} completed result must include its reproduction command")
            log = test.get("log")
            if log:
                try:
                    log_path = secure_path(evidence_root, log, f"{context} log")
                    test["log_url"] = rel_url(log_path, output) if log_path else None
                except ReportError as exc:
                    errors.append(str(exc))
            test["evidence_urls"] = sidecar_path_list(evidence_root, test.get("evidence", []), context, output, errors)
            if status in ("passed", "failed") and not (test.get("log_url") or test.get("evidence_urls")):
                errors.append(f"{context} completed result must link a log or evidence file")
            tests_by_id[identity] = test
        tests = [{"id": identity, "status": tests_by_id[identity].get("status", "not_run"), "summary": tests_by_id[identity].get("summary", ""), "failure_reason": tests_by_id[identity].get("failure_reason"), "command": tests_by_id[identity].get("command"), "log_url": tests_by_id[identity].get("log_url"), "evidence_urls": tests_by_id[identity].get("evidence_urls", []), "metrics": tests_by_id[identity].get("metrics", {})} for identity in TEST_IDS if identity in tests_by_id]
        tests.extend(tests_by_id[identity] for identity in sorted(set(tests_by_id) - set(TEST_IDS)))
        for identity in TEST_IDS:
            if identity not in tests_by_id:
                tests.append({"id": identity, "status": "not_run", "summary": "没有提交该项的测试结果。", "failure_reason": None, "command": None, "log_url": None, "evidence_urls": [], "metrics": {}})
        test_sources.append({"label": "tests.json", "url": rel_url(tests_path, output)})
    else:
        tests = [{"id": identity, "status": "not_run", "summary": "未提供 tests.json；此项未运行，不能视为通过。", "failure_reason": None, "command": None, "log_url": None, "evidence_urls": [], "metrics": {}} for identity in TEST_IDS]

    eval_path = evidence_root / "evaluation.json"
    if eval_path.is_file():
        eval_path = secure_path(evidence_root, "evaluation.json", "visual evaluation sidecar")
        assert eval_path is not None
        evaluation_data = json_object(load_json(eval_path, "visual evaluation sidecar"), "evaluation.json")
        if evaluation_data.get("schema_version") != SCHEMA_VERSION:
            errors.append("evaluation.json schema_version must be 1")
        entries = evaluation_data.get("evaluations")
        evaluator = evaluation_data.get("evaluator")
        evaluated_at = evaluation_data.get("evaluated_at_utc")
        if not isinstance(entries, list):
            errors.append("evaluation.json evaluations must be an array")
            entries = []
        parsed: dict[str, dict[str, Any]] = {}
        for index, raw in enumerate(entries):
            context = f"evaluation.json evaluations[{index}]"
            if not isinstance(raw, dict):
                errors.append(f"{context} must be an object")
                continue
            item = dict(raw)
            identity, status = item.get("id"), item.get("status")
            if identity not in EVALUATIONS:
                errors.append(f"{context} id must be one of {', '.join(EVALUATIONS)}")
                continue
            if identity in parsed:
                errors.append(f"evaluation.json contains duplicate id {identity}")
            if status not in ("passed", "failed", "not_run"):
                errors.append(f"{context} status must be passed, failed or not_run")
            if status == "not_run" and not (item.get("summary") or item.get("failure_reason")):
                errors.append(f"{context} not_run must explain why")
            if status in ("passed", "failed") and not item.get("evidence"):
                errors.append(f"{context} must cite image evidence for a visual judgement")
            if status in ("passed", "failed") and (not evaluator or not evaluated_at):
                errors.append(f"{context} completed visual judgement must identify evaluator and UTC timestamp")
            if status in ("passed", "failed") and not item.get("summary"):
                errors.append(f"{context} completed visual judgement must include observations")
            item["evidence_urls"] = sidecar_path_list(evidence_root, item.get("evidence", []), context, output, errors)
            parsed[identity] = item
        evaluations = []
        for identity, description in EVALUATIONS.items():
            item = parsed.get(identity, {})
            evaluations.append({"id": identity, "description": description, "status": item.get("status", "not_run"), "summary": item.get("summary", "Not visually evaluated."), "failure_reason": item.get("failure_reason"), "evidence": item.get("evidence", []), "evidence_urls": item.get("evidence_urls", []), "evaluator": evaluator, "evaluated_at_utc": evaluated_at})
        test_sources.append({"label": "evaluation.json", "url": rel_url(eval_path, output)})
    else:
        evaluations = [{"id": identity, "description": description, "status": "not_run", "summary": "未提供 evaluation.json；需要人工查看图片后评价。", "failure_reason": None, "evidence": [], "evidence_urls": []} for identity, description in EVALUATIONS.items()]
    return tests, evaluations, test_sources


def image_diff(left: dict[str, Any], right: dict[str, Any], output: Path, key: str) -> tuple[str, dict[str, Any]]:
    left_path, right_path = left["_image_path"], right["_image_path"]
    with Image.open(left_path) as left_image, Image.open(right_path) as right_image:
        a, b = left_image.convert("RGBA"), right_image.convert("RGBA")
        if a.size != b.size:
            raise ReportError(f"B/C image dimensions differ for {key}: {a.size} vs {b.size}")
        difference = ImageChops.difference(a, b)
        array = np.asarray(difference, dtype=np.uint8)
        changed_mask = np.any(array != 0, axis=2)
        changed_pixels = int(np.count_nonzero(changed_mask))
        total_pixels = a.width * a.height
        channel_stats = ImageStat.Stat(difference)
        mean_rgba = channel_stats.mean
        rms_rgba = channel_stats.rms
        extrema = difference.getextrema()
        max_error = max(channel[1] for channel in extrema)
        max_per_pixel = array.max(axis=2)
        diff_gray = Image.fromarray(max_per_pixel).point(lambda value: min(255, value * 5))
        heat = Image.merge("RGB", (diff_gray, diff_gray.point(lambda value: value // 4), diff_gray.point(lambda value: 10 if value else 0)))
        diff_dir = output / "diffs"
        diff_dir.mkdir(parents=True, exist_ok=True)
        basename = re.sub(r"[^A-Za-z0-9_.-]+", "_", key).strip("._") or "capture"
        diff_path = diff_dir / f"{basename}.png"
        heat.save(diff_path, format="PNG", optimize=True)
        return rel_url(diff_path, output), {"changed_pixels": changed_pixels, "changed_fraction": changed_pixels / total_pixels, "mean_absolute_error_rgba": [round(value, 7) for value in mean_rgba], "mean_absolute_error_rgb": [round(value, 7) for value in mean_rgba[:3]], "alpha_mean_absolute_error": round(mean_rgba[3], 7), "rms_error_rgba": [round(value, 7) for value in rms_rgba], "max_channel_error": max_error, "total_pixels": total_pixels}


def metadata_differences(left: dict[str, Any], right: dict[str, Any]) -> list[dict[str, Any]]:
    # Include every actual JSON field difference; this is deliberately broader than the config checks.
    return diff_flattened(left.get("_metadata") or {}, right.get("_metadata") or {})

def split_metadata_differences(left: dict[str, Any], right: dict[str, Any]) -> tuple[list[dict[str, Any]], list[dict[str, Any]]]:
    differences = metadata_differences(left, right)
    material_prefix = "liveSceneParameters.materials"
    material_differences = [item for item in differences if item["path"].startswith(material_prefix)]
    return [item for item in differences if not item["path"].startswith(material_prefix)], material_differences


def assemble_capture_data(manifests: dict[str, dict[str, Any]], output: Path, errors: list[str]) -> tuple[list[dict[str, Any]], list[dict[str, Any]]]:
    keys: set[str] = set()
    for entry in manifests.values():
        for capture in entry["all_captures"]:
            key = normalize_capture_key(capture)
            if isinstance(key, str):
                keys.add(key)
    cameras = []
    key_order = ["hero", "detail", "ground", "reverse", "hero-2560", *(f"path-{frame:03d}" for frame in PATH_FRAMES)]
    labels = {"hero": "主机位", "detail": "细节机位", "ground": "地面机位", "reverse": "反向机位", "hero-2560": "主机位 · 2560×1440", **{f"path-{frame:03d}": f"镜头路径 · 第 {frame} 帧" for frame in PATH_FRAMES}}
    for key in [item for item in key_order if item in keys] + sorted(keys - set(key_order)):
        stages = {}
        for stage in STAGES:
            entries = []
            for capture in manifests[stage]["all_captures"]:
                if normalize_capture_key(capture) != key:
                    continue
                entries.append({"id": capture.get("id"), "camera": capture.get("camera"), "frame": capture.get("frame"), "width": capture.get("width"), "height": capture.get("height"), "kind": capture.get("kind"), "variant": capture_display_variant(capture), "image_url": capture.get("_image_url"), "metadata_url": capture.get("_metadata_url"), "native_raw_metadata_url": capture.get("_raw_metadata_url"), "log_url": capture.get("_log_url"), "sha256": capture.get("sha256")})
            entries.sort(key=lambda entry: (entry["variant"] != "final", entry["variant"]))
            stages[stage] = entries
        cameras.append({"key": key, "label": labels.get(key, key), "stages": stages})

    diffs = []
    for key in sorted(set(manifests["B"]["captures"]) & set(manifests["C"]["captures"])):
        b, c = manifests["B"]["captures"][key], manifests["C"]["captures"][key]
        try:
            image_url, metrics = image_diff(b, c, output, f"{key[0]}-{key[1]}")
            general_differences, material_differences = split_metadata_differences(b, c)
            diffs.append({"camera_key": key[0], "variant": key[1], "width": b.get("width"), "height": b.get("height"), "image_url": image_url, "metrics": metrics, "metadata_differences": general_differences, "live_scene_material_differences": material_differences})
        except (OSError, ReportError) as exc:
            errors.append(f"cannot calculate B/C pixel difference for {key}: {exc}")
    return cameras, diffs


def report_html(payload: dict[str, Any]) -> str:
    serialized = json.dumps(payload, ensure_ascii=False, allow_nan=False, separators=(",", ":"))
    serialized = serialized.replace("<", "\\u003c").replace(">", "\\u003e").replace("&", "\\u0026").replace("\u2028", "\\u2028").replace("\u2029", "\\u2029")
    asset_dir = Path(__file__).resolve().parent / "report"
    css = (asset_dir / "report.css").read_text(encoding="utf-8").replace('@charset "utf-8";', "", 1)
    script = (asset_dir / "report.js").read_text(encoding="utf-8")
    css = css.replace("</style", "<\\/style")
    script = script.replace("</script", "<\\/script")
    return (
        '<!doctype html><html lang="zh-CN"><head><meta charset="utf-8">'
        '<meta name="viewport" content="width=device-width,initial-scale=1">'
        '<meta name="color-scheme" content="dark"><title>Sun Archive · A/B/C 视觉对照</title>'
        f"<style>{css}</style></head><body><main id=\"app\"><p>正在加载离线报告…</p></main>"
        f'<script id="report-data" type="application/json">{serialized}</script>'
        f"<script>{script}</script></body></html>\n"
    )


def base_results(output: Path, errors: list[str]) -> dict[str, Any]:
    tests = [{"id": identity, "status": "not_run", "summary": "输入检查失败或没有提供测试结果。", "failure_reason": None, "command": None, "log_url": None, "evidence_urls": [], "metrics": {}} for identity in TEST_IDS]
    evaluations = [{"id": identity, "description": description, "status": "not_run", "summary": "人工视觉评价尚未运行。", "failure_reason": None, "evidence": [], "evidence_urls": []} for identity, description in EVALUATIONS.items()]
    return {"schema_version": SCHEMA_VERSION, "generated_at": now_utc(), "overall_status": "failed" if errors else "partial", "input_errors": errors, "runs": [], "device": {}, "tests": tests, "evaluations": evaluations, "performance": {}, "resources": {}, "manifest_comparisons": [], "pixel_differences": [], "related_files": {"report": "index.html", "results": "results.json"}}


def partial_manifest_comparisons(manifests: dict[str, dict[str, Any]],
                                 errors: list[str]) -> list[dict[str, Any]]:
    comparisons: list[dict[str, Any]] = []
    if "A" in manifests and "B" in manifests:
        a, b = manifests["A"]["manifest"], manifests["B"]["manifest"]
        scene_diffs = collect_leaf_differences(a.get("scene_inputs"), b.get("scene_inputs"))
        comparisons.append({"name": "A / B · renderer-only scene inputs", "equal": not scene_diffs, "differences": scene_diffs})
        if scene_diffs:
            errors.append(f"A/B scene_inputs differ ({len(scene_diffs)} fields)")
        geometry_diffs = collect_leaf_differences(
            a.get("geometry_source_sha256"), b.get("geometry_source_sha256"), "geometry_source_sha256",
        )
        comparisons.append({"name": "A / B · fixed C++ geometry source", "equal": not geometry_diffs, "differences": geometry_diffs})
        if geometry_diffs:
            errors.append("A/B geometry_source_sha256 differs; renderer-only comparison is invalid")
        camera_diffs = collect_leaf_differences(
            a.get("camera_manifest_sha256"), b.get("camera_manifest_sha256"), "camera_manifest_sha256",
        )
        comparisons.append({"name": "A / B · versioned camera manifest", "equal": not camera_diffs, "differences": camera_diffs})
        if camera_diffs:
            errors.append("A/B camera_manifest_sha256 differs")
        common_final = {
            key for key in set(manifests["A"]["captures"]) & set(manifests["B"]["captures"])
            if key[1] == "final"
        }
        live_diffs = []
        for key in sorted(common_final):
            left = manifests["A"]["captures"][key].get("_metadata") or {}
            right = manifests["B"]["captures"][key].get("_metadata") or {}
            live_diffs.extend(collect_leaf_differences(
                left.get("liveSceneParameters"), right.get("liveSceneParameters"),
                f"{key[0]}.liveSceneParameters",
                numeric_abs_tolerance=NATIVE_NUMBER_ABS_TOLERANCE,
            ))
        comparisons.append({"name": "A / B · actual live scene parameters", "equal": not live_diffs, "differences": live_diffs})
        if live_diffs:
            errors.append(f"A/B liveSceneParameters differ ({len(live_diffs)} fields)")
    missing = [stage for stage in STAGES if stage not in manifests]
    if missing:
        comparisons.append({
            "name": "A / B / C · required manifest coverage",
            "equal": False,
            "missing_stages": missing,
            "differences": [],
        })
    return comparisons


def write_failure_report(output: Path, errors: list[str],
                         payload: dict[str, Any] | None = None) -> None:
    payload = payload or base_results(output, errors)
    payload["overall_status"] = "failed"
    payload["input_errors"] = errors
    output.mkdir(parents=True, exist_ok=True)
    css = Path(__file__).resolve().parent / "report" / "report.css"
    if css.is_file():
        shutil.copy2(css, output / "report.css")
    (output / "results.json").write_text(json.dumps(payload, indent=2, ensure_ascii=False, allow_nan=False) + "\n", encoding="utf-8")
    text = "\n".join(f"<li>{html.escape(error)}</li>" for error in errors)
    comparison_rows = []
    for comparison in payload.get("manifest_comparisons", []):
        name = html.escape(str(comparison.get("name", "comparison")))
        state = "一致" if comparison.get("equal") else "待补充" if comparison.get("missing_stages") else "存在差异"
        missing = comparison.get("missing_stages") or []
        missing_text = f"；缺少阶段 {html.escape(', '.join(map(str, missing)))}" if missing else ""
        differences = comparison.get("differences") or []
        difference_html = "".join(
            f"<li>{html.escape(str(diff.get('path', '$')))}: "
            f"{html.escape(json.dumps({'left': diff.get('left'), 'right': diff.get('right')}, ensure_ascii=False, default=str))}</li>"
            for diff in differences
        )
        comparison_rows.append(f"<li><strong>{name}</strong> · {state}{missing_text}"
                               f"{f'<ul>{difference_html}</ul>' if difference_html else ''}</li>")
    comparison_html = (
        f"<section class=section-heading><h2>已完成的输入比较</h2><ul>{''.join(comparison_rows)}</ul></section>"
        if comparison_rows else ""
    )
    document = f"<!doctype html><html lang=zh-CN><meta charset=utf-8><title>Sun Archive · 输入检查失败</title><link rel=stylesheet href=report.css><body><main id=app><header class=masthead><div><div class=eyebrow>WYRM · SUN ARCHIVE</div><h1>证据输入检查失败</h1><p>未生成完整 A/B/C 报告；已完成的比较和错误仍保存在 results.json。</p></div><a href=results.json>results.json</a></header><section class=alert><ul>{text}</ul></section>{comparison_html}</main></body></html>\n"
    (output / "index.html").write_text(document, encoding="utf-8")


def write_report(output: Path, payload: dict[str, Any]) -> None:
    source_dir = Path(__file__).resolve().parent / "report"
    output.mkdir(parents=True, exist_ok=True)
    for asset in ("report.css", "report.js"):
        source = source_dir / asset
        if not source.is_file():
            raise ReportError(f"missing report UI asset: {source}")
        shutil.copy2(source, output / asset)
    (output / "results.json").write_text(json.dumps(payload, indent=2, ensure_ascii=False, allow_nan=False) + "\n", encoding="utf-8")
    (output / "index.html").write_text(report_html(payload), encoding="utf-8")


def build_report(input_root: Path, output: Path) -> tuple[dict[str, Any], int]:
    evidence_root = input_root.resolve()
    output = output.resolve()
    errors: list[str] = []
    manifests: dict[str, dict[str, Any]] = {}
    for stage in STAGES:
        try:
            manifests[stage] = validate_manifest(stage, evidence_root, output, errors)
        except ReportError as exc:
            errors.append(str(exc))
    if len(manifests) != len(STAGES):
        comparisons = partial_manifest_comparisons(manifests, errors)
        partial = base_results(output, errors)
        partial["manifest_comparisons"] = comparisons
        partial["runs"] = [
            {
                "stage": stage,
                "manifest": entry["source_url"],
                "captures": len(entry["all_captures"]),
                "source_commit": entry["manifest"].get("source_commit"),
                "build_source_commit": entry["manifest"].get("build_source_commit"),
            }
            for stage, entry in manifests.items()
        ]
        partial["related_files"]["source_manifests"] = {
            stage: entry["source_url"] for stage, entry in manifests.items()
        }
        write_failure_report(output, errors, partial)
        return partial, 2

    comparisons = validate_manifest_consistency(manifests, errors)

    motion_evidence = {
        stage: validate_motion_evidence(stage, evidence_root, output, entry, errors)
        for stage, entry in manifests.items()
    }
    benchmarks: dict[str, dict[str, Any]] = {}
    try:
        for stage in STAGES:
            manifest = manifests[stage]["manifest"]
            benchmarks[stage] = validate_benchmark(
                stage, evidence_root, output, errors,
                manifest.get("source_commit"), manifest.get("render_settings"),
                manifests[stage].get("assets", []),
            )
    except ReportError as exc:
        errors.append(str(exc))
        write_failure_report(output, errors)
        return base_results(output, errors), 2
    comparisons.extend(validate_benchmark_consistency(benchmarks, errors))

    build_metrics = load_build_metrics(evidence_root, output, errors)
    tests, evaluations, test_sources = load_sidecars(evidence_root, output, errors)
    cameras, diffs = assemble_capture_data(manifests, output, errors)

    # Any recorded negative result is an overall failure; unrun items make a valid report partial.
    statuses = [item.get("status") for item in tests + evaluations]
    build_statuses = [
        build.get("status") for build in (build_metrics or {}).get("builds", [])
        if isinstance(build, dict)
    ]
    if errors or "failed" in statuses or "failed" in build_statuses:
        overall = "failed"
    elif (statuses and all(status == "passed" for status in statuses)
          and build_statuses and all(status == "passed" for status in build_statuses)):
        overall = "passed"
    else:
        overall = "partial"
    benchmark_data = []
    for stage, entry in benchmarks.items():
        benchmark_data.append({"stage": stage, "device": entry["device"], "vsync": entry["vsync"], "capture_equipment": manifests[stage]["equipment"], "capture_toolchain": manifests[stage]["manifest"].get("toolchain"), "runs": entry["runs"], "source_url": entry["source_url"]})
    performance_insights = derive_performance_insights(benchmarks)
    device = {stage: {"capture": {"equipment": entry["equipment"], "toolchain": entry["manifest"].get("toolchain")}, "benchmark": benchmarks[stage]["device"]} for stage, entry in manifests.items()}
    identities = {
        stage: {
            "stage": stage,
            "baseline_commit": entry["manifest"].get("baseline_commit"),
            "source_commit": entry["manifest"].get("source_commit"),
            "build_source_commit": entry["manifest"].get("build_source_commit"),
            "executable_sha256": (entry["manifest"].get("executable") or {}).get("sha256")
                if isinstance(entry["manifest"].get("executable"), dict) else entry["manifest"].get("executable_sha256"),
            "asset_tree_sha256": (entry["manifest"].get("asset_version") or {}).get("sha256")
                if isinstance(entry["manifest"].get("asset_version"), dict) else None,
            "benchmark_source_commit": (benchmarks[stage]["source"].get("build") or {}).get("git_commit"),
            "benchmark_executable_sha256": (benchmarks[stage]["source"].get("build") or {}).get("executable_sha256"),
            "benchmark_shader_sha256": (benchmarks[stage]["source"].get("build") or {}).get("shader_sha256"),
            "manifest_url": entry["source_url"],
        }
        for stage, entry in manifests.items()
    }
    capture_records = {
        stage: [
            {"id": capture.get("id"), "camera": capture.get("camera"), "frame": capture.get("frame"), "width": capture.get("width"), "height": capture.get("height"), "kind": capture.get("kind"), "variant": capture_display_variant(capture), "file": capture.get("_image_url"), "sha256": capture.get("sha256"), "native_metadata": capture.get("_metadata_url"), "native_metadata_sha256": capture.get("native_metadata_sha256"), "native_raw_metadata": capture.get("_raw_metadata_url"), "native_raw_metadata_sha256": capture.get("native_raw_metadata_sha256"), "run_log": capture.get("_log_url"), "config_sha256": capture.get("config_sha256")}
            for capture in entry["all_captures"]
        ]
        for stage, entry in manifests.items()
    }
    result = {
        "schema_version": SCHEMA_VERSION,
        "generated_at": now_utc(),
        "overall_status": overall,
        "input_errors": errors,
        "runs": [{"stage": stage, "manifest": entry["source_url"], "captures": len(entry["all_captures"]), "capture_records": capture_records[stage], "capture_runs": entry["manifest"].get("runs", []), "commands": entry["manifest"].get("commands"), "benchmark": benchmarks[stage]["source_url"], "device": device[stage], "assets": entry.get("assets", []), "motion": motion_evidence[stage]} for stage, entry in manifests.items()],
        "device": device,
        "identities": identities,
        "asset_identity": {stage: entry.get("assets", []) for stage, entry in manifests.items()},
        "motion": motion_evidence,
        "tests": tests,
        "evaluations": evaluations,
        "performance": {"benchmarks": benchmark_data, "build_metrics": build_metrics, "insights": performance_insights},
        "resources": {"build_metrics": build_metrics, "dependency_sources": [dependency for build in (build_metrics or {}).get("builds", []) if isinstance(build, dict) for dependency in build.get("dependencies", []) if isinstance(dependency, dict)]},
        "manifest_comparisons": comparisons,
        "pixel_differences": diffs,
        "related_files": {"report": "index.html", "results": "results.json", "source_manifests": {stage: entry["source_url"] for stage, entry in manifests.items()}, "benchmarks": {stage: benchmarks[stage]["source_url"] for stage in STAGES}, "build_metrics": (build_metrics or {}).get("source_url"), "tests": test_sources, "motion": motion_evidence},
    }
    # Keep HTML compact; raw per-frame data remains directly linked from the table.
    payload = {"schema_version": SCHEMA_VERSION, "generated_at": result["generated_at"], "overall_status": overall, "input_errors": errors, "cameras": cameras, "diffs": diffs, "benchmarks": benchmark_data, "build_metrics": build_metrics, "performance_insights": performance_insights, "tests": tests, "evaluations": evaluations, "compatibility": comparisons, "test_sources": test_sources, "assets": {stage: entry.get("assets", []) for stage, entry in manifests.items()}, "motion": list(motion_evidence.values()), "identities": list(identities.values())}
    payload["manifest_sources"] = [{"label": f"{stage} manifest.json", "url": entry["source_url"]} for stage, entry in manifests.items()]
    try:
        write_report(output, payload)
        (output / "results.json").write_text(json.dumps(result, indent=2, ensure_ascii=False, allow_nan=False) + "\n", encoding="utf-8")
    except (OSError, TypeError, ValueError, ReportError) as exc:
        errors.append(f"cannot write report: {exc}")
        write_failure_report(output, errors)
        return result, 2
    return result, (2 if overall == "failed" else 0)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Strictly validate A/B/C evidence and create a standalone offline comparison report.")
    parser.add_argument("--input", type=Path, default=Path("build/evidence"), help="Evidence root containing A/, B/, C/ and sidecars")
    parser.add_argument("--output", type=Path, default=Path("build/evidence/report"), help="Report directory (default: build/evidence/report)")
    args = parser.parse_args(argv)
    if not args.input.is_dir():
        print(f"compare: evidence root does not exist: {args.input}", file=sys.stderr)
        return 2
    if args.input.resolve() == args.output.resolve():
        print("compare: --output must not equal --input", file=sys.stderr)
        return 2
    try:
        result, status = build_report(args.input, args.output)
    except ReportError as exc:
        errors = [str(exc)]
        try:
            write_failure_report(args.output.resolve(), errors)
        except OSError as write_exc:
            print(f"compare: {exc}; also failed to write report: {write_exc}", file=sys.stderr)
            return 2
        print(f"compare: {exc}", file=sys.stderr)
        return 2
    except (OSError, ValueError, TypeError) as exc:
        print(f"compare: failed to build report: {exc}", file=sys.stderr)
        return 2
    print(f"Report: {args.output / 'index.html'}")
    print(f"Results: {args.output / 'results.json'}")
    print(f"Status: {result['overall_status']}")
    for error in result.get("input_errors", []):
        print(f"ERROR: {error}", file=sys.stderr)
    return status


if __name__ == "__main__":
    raise SystemExit(main())
