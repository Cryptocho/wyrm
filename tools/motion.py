#!/usr/bin/env python3
"""固定 8 秒相机路径的捕获、人工运动 QA 辅助与视频封装。

在仓库根目录运行：
  build/venv/bin/python tools/motion.py stage --stage A
  build/venv/bin/python tools/motion.py stage --stage B
  build/venv/bin/python tools/motion.py stage --stage C --assets build/assets

每次只写入 build/motion/<stage>/ 和 build/evidence/<stage>/motion/；已存在的帧、
清单、报告或视频一律拒绝覆盖。序列命令固定为 --camera path --frames 480，60 Hz，
保存 0、120、240、360、479 帧原始 PNG 的独立副本，并生成 FFV1 无损 MKV、联系表
及可供人工检查的差异/计时报告。脚本本身不会自动给画面审美打分。
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import platform
import shutil
import subprocess
import sys
import time
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

from PIL import Image

from capture import scene_inputs, subset_matches, validate_camera_metadata, validate_render_settings
from capture_support import clean_child_environment, sha256_tree, shader_hashes
from motion_review import FRAME_COUNT, FPS, LANDMARKS, review_sequence, _frame_paths

ROOT = Path(__file__).resolve().parents[1]
WIDTH, HEIGHT, STILL_FRAME = 1280, 720, 0
DEFAULT_SHOTS = "examples/archive/shots.json"
ASSET_COMPONENTS = ("meridian", "orbits", "shrine", "arcade", "dressing")


def _repo_path(value: str | Path) -> Path:
    path = Path(value).expanduser()
    return (ROOT / path).resolve() if not path.is_absolute() else path.resolve()


def _sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for block in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def _probe(command: list[str], *, env: dict[str, str] | None = None, timeout: int = 8) -> dict[str, Any]:
    try:
        result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                text=True, errors="replace", timeout=timeout, env=env, check=False)
        return {"command": command, "return_code": result.returncode, "output": result.stdout[-20000:].strip()}
    except (OSError, subprocess.TimeoutExpired) as error:
        return {"command": command, "error": str(error)}


def _cpu_model() -> str | None:
    if platform.system() != "Linux":
        return platform.processor() or None
    try:
        for line in Path("/proc/cpuinfo").read_text(encoding="utf-8", errors="replace").splitlines():
            if line.lower().startswith(("model name", "hardware")) and ":" in line:
                return line.split(":", 1)[1].strip()
    except OSError:
        pass
    return platform.processor() or None


def _device_metadata(env: dict[str, str]) -> dict[str, Any]:
    safe_loader_env = {key: env[key] for key in ("VULKAN_SDK", "VK_ICD_FILENAMES", "VK_DRIVER_FILES", "VK_LAYER_PATH", "WYRM_SOURCE_CACHE_DIR") if env.get(key)}
    vulkaninfo = shutil.which("vulkaninfo")
    nvidia_smi = shutil.which("nvidia-smi")
    return {
        "api": "Vulkan",
        "render_mode": "headless offscreen; validation disabled",
        "host": {"platform": platform.platform(), "system": platform.system(), "release": platform.release(),
                 "machine": platform.machine(), "cpu_model": _cpu_model(), "python": sys.version.split()[0]},
        "loader_environment": safe_loader_env,
        "physical_device_selection": "This application initializes LVK's first enumerated device (devices[0]); the wrapper cannot identify the selected model. Probes below record available device/driver details where installed.",
        "vulkaninfo_summary": _probe([vulkaninfo, "--summary"], env=env) if vulkaninfo else {"status": "vulkaninfo not installed"},
        "nvidia_smi": _probe([nvidia_smi, "--query-gpu=name,driver_version", "--format=csv,noheader"], env=env)
            if nvidia_smi else {"status": "nvidia-smi not installed"},
    }


def _git_metadata() -> dict[str, Any]:
    def query(args: list[str]) -> str | None:
        try:
            result = subprocess.run(["git", *args], cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                    text=True, timeout=5, check=False)
            return result.stdout.strip() if result.returncode == 0 else None
        except (OSError, subprocess.TimeoutExpired):
            return None
    return {"commit": query(["rev-parse", "HEAD"]), "working_tree_dirty": bool(query(["status", "--porcelain"]))}


def _clean_headless_env() -> dict[str, str]:
    env = clean_child_environment()
    env.pop("XDG_SESSION_TYPE", None)
    env["LC_ALL"] = "C"
    env["LANG"] = "C"
    return env


def _assert_new_outputs(paths: list[Path]) -> None:
    existing = [str(path) for path in paths if path.exists()]
    if existing:
        raise FileExistsError("拒绝覆盖已存在的产物：" + ", ".join(existing))


def _write_json(path: Path, value: dict[str, Any]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


def _metadata_path(sequence_dir: Path) -> Path:
    return sequence_dir.parent / "capture.json"


def _pixel_signature(path: Path) -> dict[str, Any]:
    with Image.open(path) as image:
        pixels = image.convert("RGBA")
        return {"width": pixels.width, "height": pixels.height,
                "rgba_sha256": hashlib.sha256(pixels.tobytes()).hexdigest()}


def _validate_assets_directory(assets_path: Path) -> None:
    missing = [str(assets_path / f"{name}.glb") for name in ASSET_COMPONENTS
               if not (assets_path / f"{name}.glb").is_file()]
    if missing:
        raise ValueError("C full asset set is missing required GLBs: " + ", ".join(missing))


def _validate_asset_identity(native: dict[str, Any], *, stage: str,
                             assets_path: Path | None) -> list[dict[str, Any]]:
    if stage != "C":
        if "assetIdentity" in native:
            raise ValueError(f"stage {stage} native metadata unexpectedly reports C asset replacements")
        return []
    if assets_path is None:
        raise ValueError("C native metadata validation requires --assets")
    _validate_assets_directory(assets_path)
    identities = native.get("assetIdentity")
    if not isinstance(identities, list) or len(identities) != len(ASSET_COMPONENTS):
        raise ValueError("C native metadata must report exactly five loaded component assets")
    for identity, component in zip(identities, ASSET_COMPONENTS, strict=True):
        if not isinstance(identity, dict) or identity.get("component") != component:
            raise ValueError(f"C assetIdentity must list {component!r} in canonical order")
        runtime_path = identity.get("path")
        if not isinstance(runtime_path, str) or not Path(runtime_path).is_absolute():
            raise ValueError(f"C {component} assetIdentity path must be absolute")
        expected_path = (assets_path / f"{component}.glb").resolve(strict=True)
        try:
            resolved_path = Path(runtime_path).resolve(strict=True)
        except OSError as error:
            raise ValueError(f"C {component} assetIdentity path is unavailable") from error
        if runtime_path != str(resolved_path) or resolved_path != expected_path:
            raise ValueError(f"C {component} assetIdentity path differs from requested GLB")
        sha256 = identity.get("sha256")
        if not isinstance(sha256, str) or len(sha256) != 64 or any(c not in "0123456789abcdef" for c in sha256):
            raise ValueError(f"C {component} assetIdentity SHA-256 is malformed")
        if sha256 != _sha256_file(expected_path):
            raise ValueError(f"C {component} loaded SHA differs from the requested GLB")
        stats = identity.get("stats")
        if not isinstance(stats, dict):
            raise ValueError(f"C {component} assetIdentity has no importer statistics")
        for key in ("nodes", "primitives", "triangles", "materials", "images"):
            value = stats.get(key)
            if not isinstance(value, int) or isinstance(value, bool) or value < 0:
                raise ValueError(f"C {component} assetIdentity stats.{key} is invalid")
        if any(stats[key] == 0 for key in ("nodes", "primitives", "triangles", "materials")):
            raise ValueError(f"C {component} assetIdentity reports an empty asset")
    return identities


def _validate_native_metadata(path: Path, *, stage: str, shots: dict[str, Any],
                              program_sha256: str, source_commit: str,
                              assets_path: Path | None) -> dict[str, Any]:
    native = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(native, dict) or native.get("schemaVersion") != 1:
        raise ValueError(f"native metadata must be schema v1 JSON: {path}")
    expected_stage = "A" if stage == "A" else "current"
    dims = native.get("dimensions")
    if (native.get("stage") != expected_stage or native.get("frame") != STILL_FRAME
            or native.get("width") != WIDTH or native.get("height") != HEIGHT
            or dims != {"width": WIDTH, "height": HEIGHT}):
        raise ValueError("native stage/frame/dimensions differ from the requested motion capture")
    try:
        if not subset_matches(native.get("sceneInputs"), scene_inputs(shots)):
            raise ValueError("native sceneInputs differ from the current shots manifest")
        frame_spec = next(({key: value for key, value in item.items() if key != "frame"}
                           for item in shots["path"]["keyframes"] if item.get("frame") == STILL_FRAME), None)
        validate_camera_metadata(native.get("camera"), "path", STILL_FRAME, frame_spec)
        validate_render_settings(native.get("renderSettings"), stage=stage, debug="final", disabled=[],
                                 enabled=[], exposure=None, defaults=None)
    except RuntimeError as error:
        raise ValueError(str(error)) from error
    build = native.get("buildIdentity")
    if not isinstance(build, dict) or build.get("stage") != expected_stage:
        raise ValueError("native buildIdentity stage is missing or incorrect")
    if build.get("sourceCommit") != source_commit:
        raise ValueError(f"native sourceCommit {build.get('sourceCommit')!r} differs from captured source {source_commit!r}")
    if build.get("executableSha256") not in (None, program_sha256):
        raise ValueError("native executable identity differs from the wrapper's executable hash")
    geometry_sha = build.get("geometrySourceSha256")
    if not isinstance(geometry_sha, str) or len(geometry_sha) != 64:
        raise ValueError("native geometry source identity is missing")
    native_shaders = build.get("shaderHashes")
    if (not isinstance(native_shaders, dict) or not native_shaders
            or any(not isinstance(value, str) or len(value) != 64 for value in native_shaders.values())):
        raise ValueError("native shader source identity is missing or malformed")
    _validate_asset_identity(native, stage=stage, assets_path=assets_path)
    return native


def _compare_official_stills(preserved: list[Path], official_dir: Path, *, stage: str,
                             shots_sha256: str, program_sha256: str, native: dict[str, Any],
                             shots: dict[str, Any], compiled_shader_hashes: dict[str, str],
                             require_all: bool = False, assets_path: Path | None = None) -> dict[str, Any]:
    manifest_path = official_dir / "manifest.json"
    if not manifest_path.is_file():
        if require_all:
            raise FileNotFoundError(f"official capture manifest is required: {manifest_path}")
        return {"status": "not_present", "official_directory": str(official_dir), "comparisons": []}
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    if not isinstance(manifest, dict) or not isinstance(manifest.get("captures"), list):
        raise ValueError(f"invalid official capture manifest: {manifest_path}")
    identity = native.get("buildIdentity", {})
    if (manifest.get("stage") != stage or manifest.get("status") != "passed"
            or manifest.get("camera_manifest_sha256") != shots_sha256
            or manifest.get("executable", {}).get("sha256") != program_sha256
            or manifest.get("build_source_commit") != identity.get("sourceCommit")
            or manifest.get("geometry_source_sha256") != identity.get("geometrySourceSha256")
            or not subset_matches(manifest.get("scene_inputs"), scene_inputs(shots))):
        raise ValueError(f"official manifest identity/input mismatch: {manifest_path}")
    shader_identity = manifest.get("shader_hashes")
    if not isinstance(shader_identity, dict):
        raise ValueError("official manifest has no shader identity")
    shader_sources, compiled_expected = shader_identity.get("source"), shader_identity.get("compiled")
    native_sources = identity.get("shaderHashes")
    if not isinstance(shader_sources, dict) or native_sources != shader_sources:
        raise ValueError("native shader source hashes differ from the complete stage manifest list")
    if not isinstance(compiled_expected, dict) or compiled_shader_hashes != compiled_expected:
        raise ValueError("actual compiled shader hashes differ from the complete stage manifest list")
    if identity.get("compiledShaderHashes") not in (None, compiled_shader_hashes):
        raise ValueError("native compiled shader identity differs from the actual stage build")
    if stage == "C":
        if assets_path is None:
            raise ValueError("C 阶段官方对照必须使用 --assets")
        asset_hash, _ = sha256_tree(assets_path)
        asset = manifest.get("asset_version")
        if (not isinstance(asset, dict) or asset.get("path") != assets_path.relative_to(ROOT).as_posix()
                or asset.get("sha256") != asset_hash):
            raise ValueError("C 阶段资产目录与官方 manifest 不一致")
    entries = {item.get("id"): item for item in manifest["captures"] if isinstance(item, dict)}
    comparisons, missing = [], []
    for index, preserved_png in zip(LANDMARKS, preserved, strict=True):
        capture_id = f"path-{index:03d}"
        item = entries.get(capture_id)
        if not isinstance(item, dict) or not isinstance(item.get("file"), str):
            missing.append(capture_id)
            continue
        official = (official_dir / item["file"]).resolve()
        try:
            official.relative_to(official_dir.resolve())
        except ValueError as error:
            raise ValueError(f"official manifest path escapes its evidence directory: {item['file']}") from error
        if not official.is_file():
            missing.append(capture_id)
            continue
        actual_sha = _sha256_file(official)
        if actual_sha != item.get("sha256"):
            raise ValueError(f"official PNG bytes disagree with manifest for {capture_id}")
        actual_pixels, official_pixels = _pixel_signature(preserved_png), _pixel_signature(official)
        comparisons.append({
            "id": capture_id,
            "frame": index,
            "preserved_png": str(preserved_png),
            "official_png": str(official),
            "official_manifest_sha256": item["sha256"],
            "official_file_sha256": actual_sha,
            "pixel_identical": actual_pixels == official_pixels,
            "preserved_pixels": actual_pixels,
            "official_pixels": official_pixels,
        })
    if require_all and missing:
        raise ValueError(f"official manifest lacks required path captures: {', '.join(missing)}")
    return {
        "status": "not_present" if not comparisons else ("match" if all(c["pixel_identical"] for c in comparisons) else "mismatch"),
        "official_directory": str(official_dir),
        "official_manifest": str(manifest_path),
        "official_manifest_sha256": _sha256_file(manifest_path),
        "missing_capture_ids": missing,
        "comparisons": comparisons,
        "shader_identity": {"source": shader_sources, "compiled": compiled_shader_hashes},
    }


def _native_sequence_command(program: Path, sequence_dir: Path, metadata_path: Path,
                             shots_path: Path, assets_path: Path | None) -> list[str]:
    command = [str(program), "--headless", "--no-validation", "--scene", "3d", "--shots", str(shots_path),
               "--camera", "path", "--frame", str(STILL_FRAME), "--width", str(WIDTH), "--height", str(HEIGHT),
               "--frames", str(FRAME_COUNT), "--sequence-dir", str(sequence_dir), "--metadata", str(metadata_path)]
    if assets_path is not None:
        command.extend(["--assets", str(assets_path)])
    return command


def _capture(stage: str, program: Path, sequence_dir: Path, preserve_dir: Path,
             shots_path: Path, assets_path: Path | None) -> Path:
    if stage == "C" and assets_path is None:
        raise ValueError("C 阶段必须提供 --assets DIR")
    if stage != "C" and assets_path is not None:
        raise ValueError(f"{stage} 阶段不接受 --assets")
    asset_sha_before = None
    if assets_path is not None:
        assets_path = assets_path.resolve()
        if not assets_path.is_dir() or not assets_path.is_relative_to((ROOT / "build").resolve()):
            raise ValueError("C 阶段资产必须是 build/ 下的现存目录")
        _validate_assets_directory(assets_path)
        asset_sha_before, _ = sha256_tree(assets_path)
    if not program.is_file() or not os.access(program, os.X_OK):
        raise FileNotFoundError(f"可执行程序不存在或不可执行：{program}")
    if sequence_dir.exists() and (not sequence_dir.is_dir() or any(sequence_dir.iterdir())):
        raise FileExistsError(f"--sequence-dir 只能不存在或为空；拒绝覆盖：{sequence_dir}")
    if not shots_path.is_file():
        raise FileNotFoundError(f"shots 清单不存在：{shots_path}")
    shots = json.loads(shots_path.read_text(encoding="utf-8"))
    if not isinstance(shots, dict):
        raise ValueError(f"shots 清单必须是 JSON 对象：{shots_path}")
    path_spec = shots.get("path", {})
    if not isinstance(path_spec, dict) or path_spec.get("frameCount") != FRAME_COUNT or path_spec.get("fps") != FPS:
        raise ValueError(f"shots 清单路径必须是 {FRAME_COUNT} 帧、{FPS} Hz：{shots_path}")
    sequence_dir.parent.mkdir(parents=True, exist_ok=True)
    shots_sha_before = _sha256_file(shots_path)
    source_info = _git_metadata()
    program_sha_before = _sha256_file(program)
    compiled_shader_hashes_before = shader_hashes(program.parent)
    if not compiled_shader_hashes_before:
        raise ValueError(f"no compiled shader artifacts found in {program.parent}")
    preserve_dir.mkdir(parents=True, exist_ok=True)
    metadata_path = _metadata_path(sequence_dir)
    native_metadata_path = sequence_dir.parent / "native-sequence.json"
    log_path = sequence_dir.parent / "capture.log"
    preserved = [preserve_dir / f"frame_{index:03d}.png" for index in LANDMARKS]
    _assert_new_outputs([metadata_path, native_metadata_path, log_path, *preserved])

    command = _native_sequence_command(program, sequence_dir, native_metadata_path, shots_path, assets_path)
    env = _clean_headless_env()
    started = datetime.now(timezone.utc).isoformat()
    started_clock = time.monotonic()
    metadata: dict[str, Any] = {
        "schema": "wyrm.motion-capture.v1",
        "status": "running",
        "stage": stage,
        "command": command,
        "executable": {"path": str(program), "sha256": program_sha_before},
        "compiled_shader_hashes": compiled_shader_hashes_before,
        "git": source_info,
        "shots": {"path": str(shots_path), "sha256": shots_sha_before, "sha256_before": shots_sha_before,
                  "scene": shots.get("scene"), "resolution": shots.get("resolution")},
        "assets_directory": str(assets_path) if assets_path is not None else None,
        "asset_version": {"path": assets_path.relative_to(ROOT).as_posix(), "sha256_before": asset_sha_before}
            if assets_path is not None else None,
        "camera": {"id": "path", "path": path_spec, "frames": FRAME_COUNT, "fps": FPS,
                   "duration_seconds": FRAME_COUNT / FPS, "metadata_frame": STILL_FRAME,
                   "designated_frame_indices": list(LANDMARKS),
                   "reference_hero_pose": shots.get("cameras", {}).get("hero")},
        "device": _device_metadata(env),
        "started_utc": started,
        "sequence_directory": str(sequence_dir),
        "display_environment": "DISPLAY, WAYLAND_DISPLAY, WAYLAND_SOCKET and XDG_RUNTIME_DIR removed",
        "vulkan_driver_files": env.get("VK_DRIVER_FILES"),
        "frame_timing": "Only total wall time is recorded; per-frame timings require separate telemetry.",
    }
    _write_json(metadata_path, metadata)
    try:
        with log_path.open("x", encoding="utf-8") as log:
            log.write("$ " + " ".join(command) + "\n")
            log.flush()
            result = subprocess.run(command, cwd=ROOT, env=env, stdout=log, stderr=subprocess.STDOUT, check=False)
    except BaseException:
        metadata["status"] = "failed"
        metadata["elapsed_seconds"] = time.monotonic() - started_clock
        metadata["finished_utc"] = datetime.now(timezone.utc).isoformat()
        _write_json(metadata_path, metadata)
        raise
    metadata["elapsed_seconds"] = time.monotonic() - started_clock
    metadata["finished_utc"] = datetime.now(timezone.utc).isoformat()
    metadata["return_code"] = result.returncode
    shots_sha_after = _sha256_file(shots_path)
    program_sha_after = _sha256_file(program)
    asset_sha_after = sha256_tree(assets_path)[0] if assets_path is not None else None
    compiled_shader_hashes_after = shader_hashes(program.parent)
    metadata["compiled_shader_hashes_after"] = compiled_shader_hashes_after
    metadata["shots"]["sha256_after"] = shots_sha_after
    metadata["executable"]["sha256_after"] = program_sha_after
    if assets_path is not None:
        metadata["asset_version"]["sha256_after"] = asset_sha_after
    if (shots_sha_after != shots_sha_before or program_sha_after != program_sha_before
            or asset_sha_after != asset_sha_before or compiled_shader_hashes_after != compiled_shader_hashes_before):
        metadata["status"] = "input_changed_during_capture"
        _write_json(metadata_path, metadata)
        raise RuntimeError("shots、可执行文件、编译着色器或 C 资产在捕获期间发生变化")
    if result.returncode != 0:
        metadata["status"] = "failed"
        _write_json(metadata_path, metadata)
        raise RuntimeError(f"相机路径捕获失败，退出码 {result.returncode}；日志：{log_path}")
    try:
        native = _validate_native_metadata(native_metadata_path, stage=stage, shots=shots,
                                            program_sha256=program_sha_before,
                                            source_commit=source_info.get("commit"),
                                            assets_path=assets_path)
        frames = _frame_paths(sequence_dir)
        dimensions = set()
        for path in frames:
            with Image.open(path) as image:
                image.load()
                dimensions.add(image.size)
        if dimensions != {(WIDTH, HEIGHT)}:
            raise ValueError(f"序列帧尺寸必须一致且为 {WIDTH}x{HEIGHT}，实际：{sorted(dimensions)}")
    except (OSError, json.JSONDecodeError, ValueError, RuntimeError) as error:
        metadata["status"] = "invalid_sequence_or_metadata"
        metadata["validation_error"] = str(error)
        _write_json(metadata_path, metadata)
        raise
    for index, path in zip(LANDMARKS, preserved, strict=True):
        shutil.copy2(frames[index], path)
    try:
        comparison = _compare_official_stills(
            preserved, ROOT / "build" / "evidence" / stage, stage=stage, shots_sha256=shots_sha_before,
            program_sha256=program_sha_before, native=native, shots=shots,
            compiled_shader_hashes=compiled_shader_hashes_before, require_all=True, assets_path=assets_path,
        )
    except (OSError, ValueError, RuntimeError) as error:
        metadata["status"] = "official_still_compare_failed"
        metadata["validation_error"] = str(error)
        _write_json(metadata_path, metadata)
        raise
    metadata["native_metadata_file"] = str(native_metadata_path)
    metadata["native_metadata_sha256"] = _sha256_file(native_metadata_path)
    metadata["native_metadata"] = native
    metadata["asset_identity"] = native.get("assetIdentity")
    metadata["frame_count"] = len(frames)
    metadata["frame_size"] = {"width": WIDTH, "height": HEIGHT}
    metadata["preserved_landmark_pngs"] = [str(path) for path in preserved]
    metadata["official_still_comparison"] = comparison
    if comparison["status"] == "mismatch":
        metadata["status"] = "official_still_mismatch"
        _write_json(metadata_path, metadata)
        mismatched = [str(c["frame"]) for c in comparison["comparisons"] if not c["pixel_identical"]]
        raise RuntimeError("路径序列帧与官方静帧像素不一致，帧：" + ", ".join(mismatched))
    shots_sha_final = _sha256_file(shots_path)
    program_sha_final = _sha256_file(program)
    asset_sha_final = sha256_tree(assets_path)[0] if assets_path is not None else None
    compiled_shader_hashes_final = shader_hashes(program.parent)
    metadata["compiled_shader_hashes_after_validation"] = compiled_shader_hashes_final
    metadata["shots"]["sha256_after"] = shots_sha_final
    metadata["executable"]["sha256_after"] = program_sha_final
    if assets_path is not None:
        metadata["asset_version"]["sha256_after"] = asset_sha_final
    if (shots_sha_final != shots_sha_before or program_sha_final != program_sha_before
            or asset_sha_final != asset_sha_before
            or compiled_shader_hashes_final != compiled_shader_hashes_before):
        metadata["status"] = "input_changed_during_validation"
        _write_json(metadata_path, metadata)
        raise RuntimeError("shots、可执行文件、编译着色器或 C 资产在运动校验期间发生变化")
    metadata["status"] = "success"
    _write_json(metadata_path, metadata)
    return metadata_path


def _recover_sequence(stage: str, program: Path, sequence_dir: Path, shots_path: Path,
                      assets_path: Path | None, every: int, roi: tuple[float, float, float, float] | None,
                      frame_times_path: Path | None, video: str, ffmpeg: str) -> tuple[dict[str, Any], Path]:
    if stage == "C" and assets_path is None:
        raise ValueError("C 阶段必须提供 --assets DIR")
    if stage != "C" and assets_path is not None:
        raise ValueError(f"{stage} 阶段不接受 --assets")
    asset_sha_before = None
    if assets_path is not None:
        assets_path = assets_path.resolve()
        if not assets_path.is_dir() or not assets_path.is_relative_to((ROOT / "build").resolve()):
            raise ValueError("C 阶段资产必须是 build/ 下的现存目录")
        _validate_assets_directory(assets_path)
        asset_sha_before, _ = sha256_tree(assets_path)
    if not program.is_file() or not os.access(program, os.X_OK):
        raise FileNotFoundError(f"可执行程序不存在或不可执行：{program}")
    old_path, native_path = _metadata_path(sequence_dir), sequence_dir.parent / "native-sequence.json"
    if not old_path.is_file() or not native_path.is_file() or not (sequence_dir.parent / "capture.log").is_file():
        raise FileNotFoundError("恢复需要原始 capture.json、native-sequence.json 和 capture.log；不会重跑/覆盖捕获")
    old = json.loads(old_path.read_text(encoding="utf-8"))
    shots = json.loads(shots_path.read_text(encoding="utf-8"))
    if not isinstance(old, dict) or not isinstance(shots, dict) or old.get("stage") != stage:
        raise ValueError("原捕获阶段或 shots 清单不匹配")
    path_spec = shots.get("path", {})
    if not isinstance(path_spec, dict) or path_spec.get("frameCount") != FRAME_COUNT or path_spec.get("fps") != FPS:
        raise ValueError(f"shots 清单路径必须是 {FRAME_COUNT} 帧、{FPS} Hz")
    expected_command = _native_sequence_command(program, sequence_dir, native_path, shots_path, assets_path)
    if old.get("command") != expected_command:
        raise ValueError("原捕获命令与当前 stage/shots/assets 参数不一致")
    old_shots_hash = old.get("shots", {}).get("sha256")
    shots_sha_before = _sha256_file(shots_path)
    if not isinstance(old_shots_hash, str) or shots_sha_before != old_shots_hash:
        raise ValueError("当前 shots 文件字节与原捕获前记录的 SHA 不一致")
    if assets_path is not None:
        asset_record = old.get("asset_version")
        if (not isinstance(asset_record, dict)
                or asset_record.get("path") != assets_path.relative_to(ROOT).as_posix()
                or asset_record.get("sha256_before") != asset_sha_before):
            raise ValueError("当前 C 资产与原捕获记录不一致")
    program_sha_before = _sha256_file(program)
    if program_sha_before != old.get("executable", {}).get("sha256"):
        raise ValueError("当前可执行文件不是原捕获时的同一二进制")
    compiled_shader_hashes_before = shader_hashes(program.parent)
    if not compiled_shader_hashes_before:
        raise ValueError(f"no compiled shader artifacts found in {program.parent}")
    source_commit = old.get("git", {}).get("commit")
    if not isinstance(source_commit, str):
        raise ValueError("原捕获元数据未记录源提交")
    native = _validate_native_metadata(native_path, stage=stage, shots=shots,
                                       program_sha256=program_sha_before, source_commit=source_commit,
                                       assets_path=assets_path)
    frames = _frame_paths(sequence_dir)
    for frame in frames:
        with Image.open(frame) as image:
            if image.size != (WIDTH, HEIGHT):
                raise ValueError(f"恢复序列帧尺寸错误：{frame} is {image.size}")

    evidence_dir = ROOT / "build" / "evidence" / stage / "motion"
    preserve_dir = evidence_dir / "frames"
    review_dir = evidence_dir / "review"
    receipt_path = evidence_dir / "capture.json"
    output_video = evidence_dir / ("path-lossless.mkv" if video == "lossless" else "path-high-quality.mp4")
    _assert_new_outputs([receipt_path, *[preserve_dir / f"frame_{n:03d}.png" for n in LANDMARKS],
                         review_dir / "index.html", review_dir / "motion-review.json", review_dir / "contact-sheet.png",
                         review_dir / "fine-line-closeups.png", output_video,
                         output_video.with_suffix(output_video.suffix + ".ffprobe.json"),
                         output_video.with_suffix(output_video.suffix + ".ffmpeg.log")])
    preserve_dir.mkdir(parents=True, exist_ok=True)
    preserved = [preserve_dir / f"frame_{index:03d}.png" for index in LANDMARKS]
    for index, destination in zip(LANDMARKS, preserved, strict=True):
        shutil.copy2(frames[index], destination)
    metadata: dict[str, Any] = {
        "schema": "wyrm.motion-capture.v1",
        "status": "recovered",
        "stage": stage,
        "recovered_from": str(sequence_dir),
        "original_wrapper_status": old.get("status"),
        "command": expected_command,
        "executable": {"path": str(program), "sha256": program_sha_before},
        "compiled_shader_hashes": compiled_shader_hashes_before,
        "git": old.get("git"),
        "shots": {"path": str(shots_path), "sha256": shots_sha_before,
                  "sha256_before": shots_sha_before, "sha256_after": None,
                  "scene": shots.get("scene"), "resolution": shots.get("resolution")},
        "assets_directory": str(assets_path) if assets_path is not None else None,
        "asset_version": {"path": assets_path.relative_to(ROOT).as_posix(),
                          "sha256_before": asset_sha_before, "sha256_after": None}
            if assets_path is not None else None,
        "camera": old.get("camera"),
        "device": old.get("device"),
        "native_metadata_file": str(native_path),
        "native_metadata_sha256": _sha256_file(native_path),
        "native_source_commit": source_commit,
        "native_scene_inputs_verified": True,
        "native_metadata": native,
        "asset_identity": native.get("assetIdentity"),
        "frame_count": FRAME_COUNT,
        "frame_size": {"width": WIDTH, "height": HEIGHT},
        "preserved_landmark_pngs": [str(path) for path in preserved],
        "capture_log": str(sequence_dir.parent / "capture.log"),
        "started_utc": datetime.now(timezone.utc).isoformat(),
    }
    _write_json(receipt_path, metadata)
    try:
        comparison = _compare_official_stills(
            preserved, ROOT / "build" / "evidence" / stage, stage=stage, shots_sha256=shots_sha_before,
            program_sha256=program_sha_before, native=native, shots=shots,
            compiled_shader_hashes=compiled_shader_hashes_before, require_all=True, assets_path=assets_path,
        )
        metadata["official_still_comparison"] = comparison
        if comparison["status"] != "match" or len(comparison["comparisons"]) != len(LANDMARKS):
            raise ValueError("恢复序列与官方路径静帧不匹配")
        report = review_sequence(sequence_dir, review_dir, stage=stage, every=every,
                                 frame_times_path=frame_times_path, capture_metadata_path=receipt_path, roi=roi)
        video_path = _encode(sequence_dir, output_video, video, ffmpeg)
        shots_sha_after = _sha256_file(shots_path)
        program_sha_after = _sha256_file(program)
        asset_sha_after = sha256_tree(assets_path)[0] if assets_path is not None else None
        compiled_shader_hashes_after = shader_hashes(program.parent)
        metadata["compiled_shader_hashes_after"] = compiled_shader_hashes_after
        metadata["shots"]["sha256_after"] = shots_sha_after
        metadata["executable"]["sha256_after"] = program_sha_after
        if assets_path is not None:
            metadata["asset_version"]["sha256_after"] = asset_sha_after
        if (shots_sha_after != shots_sha_before or program_sha_after != program_sha_before
                or asset_sha_after != asset_sha_before
                or compiled_shader_hashes_after != compiled_shader_hashes_before):
            raise RuntimeError("shots、可执行文件、编译着色器或 C 资产在恢复复核期间发生变化")
        metadata["status"] = "success"
        metadata["artifacts"] = {"contact_sheet": str(review_dir / "contact-sheet.png"),
                                 "fine_line_closeups": str(review_dir / "fine-line-closeups.png"),
                                 "review": str(review_dir / "index.html"), "video": str(video_path)}
        _write_json(receipt_path, metadata)
        return report, video_path
    except Exception as error:
        metadata["status"] = "failed"
        metadata["validation_error"] = str(error)
        metadata["shots"]["sha256_after"] = _sha256_file(shots_path)
        _write_json(receipt_path, metadata)
        raise


def _parse_roi(value: str | None) -> tuple[float, float, float, float] | None:
    if value is None:
        return None
    try:
        parts = tuple(float(part) for part in value.split(","))
    except ValueError as error:
        raise argparse.ArgumentTypeError("ROI 格式为归一化坐标 x,y,w,h") from error
    if len(parts) != 4:
        raise argparse.ArgumentTypeError("ROI 格式为归一化坐标 x,y,w,h")
    x, y, w, h = parts
    if not (0 <= x < 1 and 0 <= y < 1 and 0 < w <= 1 and 0 < h <= 1 and x + w <= 1 and y + h <= 1):
        raise argparse.ArgumentTypeError("ROI 的归一化矩形必须完全位于图像内")
    return parts


def _encode(sequence_dir: Path, output: Path, quality: str, ffmpeg: str) -> Path:
    frames = _frame_paths(sequence_dir)
    output.parent.mkdir(parents=True, exist_ok=True)
    probe_path = output.with_suffix(output.suffix + ".ffprobe.json")
    log_path = output.with_suffix(output.suffix + ".ffmpeg.log")
    _assert_new_outputs([output, probe_path, log_path])
    if quality == "lossless" and output.suffix.lower() != ".mkv":
        raise ValueError("无损 FFV1 输出必须使用 .mkv 扩展名")
    if quality == "high-quality" and output.suffix.lower() != ".mp4":
        raise ValueError("高质量 H.264 输出必须使用 .mp4 扩展名")
    with Image.open(frames[0]) as first:
        alpha = first.mode in ("RGBA", "LA") or "transparency" in first.info
    executable = shutil.which(ffmpeg)
    if executable is None:
        raise FileNotFoundError(f"找不到 ffmpeg：{ffmpeg}")
    input_pattern = str(sequence_dir / "frame_%03d.png")
    if quality == "lossless":
        command = [executable, "-hide_banner", "-loglevel", "error", "-nostdin", "-threads", "1",
                   "-framerate", str(FPS), "-start_number", "0", "-i", input_pattern,
                   "-frames:v", str(FRAME_COUNT), "-fps_mode", "cfr", "-r", str(FPS), "-an", "-sn", "-dn",
                   "-c:v", "ffv1", "-level", "3", "-coder", "1", "-context", "1", "-g", "1", "-slicecrc", "1",
                   "-pix_fmt", "bgra" if alpha else "bgr0", "-map_metadata", "-1", "-map_chapters", "-1", str(output)]
    else:
        command = [executable, "-hide_banner", "-loglevel", "error", "-nostdin", "-threads", "1",
                   "-framerate", str(FPS), "-start_number", "0", "-i", input_pattern,
                   "-frames:v", str(FRAME_COUNT), "-fps_mode", "cfr", "-r", str(FPS), "-an", "-sn", "-dn",
                   "-c:v", "libx264", "-preset", "slow", "-crf", "12", "-pix_fmt", "yuv444p",
                   "-color_range", "pc", "-map_metadata", "-1", "-map_chapters", "-1", "-movflags", "+faststart", str(output)]
    env = _clean_headless_env()
    with log_path.open("x", encoding="utf-8") as log:
        log.write("$ " + " ".join(command) + "\n")
        log.flush()
        result = subprocess.run(command, cwd=ROOT, env=env, stdout=log, stderr=subprocess.STDOUT, check=False)
    if result.returncode != 0:
        raise RuntimeError(f"ffmpeg 编码失败，退出码 {result.returncode}；日志：{log_path}")
    ffprobe = shutil.which("ffprobe")
    if ffprobe is None:
        raise FileNotFoundError("编码完成但找不到 ffprobe，无法记录实际输出属性")
    probe_command = [ffprobe, "-v", "error", "-count_frames", "-select_streams", "v:0", "-show_entries",
                     "stream=codec_name,pix_fmt,width,height,r_frame_rate,avg_frame_rate,nb_read_frames,duration",
                     "-show_entries", "format=duration", "-of", "json", str(output)]
    result = subprocess.run(probe_command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                            errors="replace", env=env, check=False)
    if result.returncode != 0:
        raise RuntimeError(f"ffprobe 无法读取编码结果：{result.stderr.strip()}")
    probe_path.write_text(json.dumps(json.loads(result.stdout), indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    stream = json.loads(result.stdout).get("streams", [{}])[0]
    if stream.get("nb_read_frames") != str(FRAME_COUNT) or stream.get("r_frame_rate") != f"{FPS}/1":
        raise RuntimeError(f"编码结果与 480 帧/60 Hz 合约不符，详见 {probe_path}")
    return output


def _default_program(stage: str) -> Path:
    build_dir = "archive-A" if stage == "A" else "archive-current"
    return ROOT / "build" / build_dir / "wyrm_showcase_3d"


def _capture_args(parser: argparse.ArgumentParser, *, include_preserve: bool = True) -> None:
    parser.add_argument("--stage", required=True, choices=("A", "B", "C"), help="对照阶段")
    parser.add_argument("--program", help="可选覆盖默认的 A/B/C 可执行文件")
    parser.add_argument("--assets", help="C 阶段必需；A/B 阶段禁止")
    parser.add_argument("--shots", default=DEFAULT_SHOTS, help="相机清单；默认 examples/archive/shots.json")
    parser.add_argument("--sequence-dir", help="临时 PNG 序列目录；默认 build/motion/<stage>/sequence")
    if include_preserve:
        parser.add_argument("--preserve-dir", help="五张指定帧的长期副本目录，默认 build/evidence/<stage>/motion/frames")



def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="捕获并人工复核确定性 480 帧、60 Hz 相机路径。")
    sub = parser.add_subparsers(dest="action", required=True)
    stage = sub.add_parser("stage", help="运行一个 A/B/C 阶段：捕获、复核和视频封装")
    _capture_args(stage)
    stage.add_argument("--evidence-dir", help="阶段运动证据目录，默认 build/evidence/<stage>/motion")
    stage.add_argument("--frame-times", help="可选 JSON：480 个实测帧耗时（毫秒），或含 frame_times_ms 数组的对象")
    stage.add_argument("--every", type=int, default=30, help="联系表取样间隔帧数，默认 30（0.5 秒）")
    stage.add_argument("--roi", type=_parse_roi, help="细线近景固定 ROI，归一化 x,y,w,h；省略时启用边缘密度启发式")
    stage.add_argument("--video", choices=("lossless", "high-quality"), default="lossless", help="FFV1 无损 MKV（默认）或高质量 H.264 4:4:4 MP4")
    stage.add_argument("--ffmpeg", default="ffmpeg", help="ffmpeg 可执行程序")

    capture = sub.add_parser("capture", help="只捕获完整序列并复制指定帧")
    _capture_args(capture)

    recover = sub.add_parser("recover", help="复用现有的完整序列，不重跑/覆盖捕获")
    _capture_args(recover, include_preserve=False)
    recover.add_argument("--frame-times", help="可选 JSON：480 个实测帧耗时（毫秒）")
    recover.add_argument("--every", type=int, default=30)
    recover.add_argument("--roi", type=_parse_roi, help="固定近景 ROI，归一化 x,y,w,h")
    recover.add_argument("--video", choices=("lossless", "high-quality"), default="lossless")
    recover.add_argument("--ffmpeg", default="ffmpeg")

    review = sub.add_parser("review", help="为现有帧序列生成差异分析、联系表和近景")
    review.add_argument("--stage", required=True, choices=("A", "B", "C"))
    review.add_argument("--sequence-dir", required=True)
    review.add_argument("--output-dir", required=True)
    review.add_argument("--capture-metadata")
    review.add_argument("--frame-times", help="可选 JSON：480 个实测帧耗时（毫秒）")
    review.add_argument("--every", type=int, default=30)
    review.add_argument("--roi", type=_parse_roi, help="固定近景 ROI，归一化 x,y,w,h")

    encode = sub.add_parser("encode", help="将 PNG 序列封装为 60 Hz 视频")
    encode.add_argument("--sequence-dir", required=True)
    encode.add_argument("--output", required=True)
    encode.add_argument("--video", choices=("lossless", "high-quality"), default="lossless")
    encode.add_argument("--ffmpeg", default="ffmpeg")
    return parser


def _capture_parameters(args: argparse.Namespace) -> tuple[Path, Path, Path | None]:
    program = _repo_path(args.program) if args.program else _default_program(args.stage)
    shots_path = _repo_path(args.shots)
    assets_path = _repo_path(args.assets) if args.assets else None
    return program, shots_path, assets_path


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    if args.action == "capture":

        sequence_dir = _repo_path(args.sequence_dir) if args.sequence_dir else ROOT / "build" / "motion" / args.stage / "sequence"
        preserve_dir = _repo_path(args.preserve_dir) if args.preserve_dir else ROOT / "build" / "evidence" / args.stage / "motion" / "frames"
        program, shots_path, assets_path = _capture_parameters(args)
        metadata = _capture(args.stage, program, sequence_dir, preserve_dir, shots_path, assets_path)
        print(f"已捕获 {FRAME_COUNT} 帧；元数据：{metadata}")
        return 0
    if args.action == "recover":
        if args.every < 1:
            raise ValueError("--every 必须至少为 1")
        sequence_dir = _repo_path(args.sequence_dir) if args.sequence_dir else ROOT / "build" / "motion" / args.stage / "sequence"
        program, shots_path, assets_path = _capture_parameters(args)
        report, video_path = _recover_sequence(
            args.stage, program, sequence_dir, shots_path, assets_path, args.every, args.roi,
            _repo_path(args.frame_times) if args.frame_times else None, args.video, args.ffmpeg,
        )
        print(f"已复用并验证原序列；候选帧：{report['inspection_candidates']['frames']}；视频：{video_path}")
        return 0
    if args.action == "review":
        sequence_dir, output_dir = _repo_path(args.sequence_dir), _repo_path(args.output_dir)
        metadata_path = _repo_path(args.capture_metadata) if args.capture_metadata else _metadata_path(sequence_dir)
        report = review_sequence(sequence_dir, output_dir, stage=args.stage, every=args.every,
                                 frame_times_path=_repo_path(args.frame_times) if args.frame_times else None,
                                 capture_metadata_path=metadata_path,
                                 roi=args.roi)
        print(f"运动复核已生成：{output_dir / 'index.html'}；候选帧：{report['inspection_candidates']['frames']}")
        return 0
    if args.action == "encode":
        output = _encode(_repo_path(args.sequence_dir), _repo_path(args.output), args.video, args.ffmpeg)
        print(f"视频已生成：{output}")
        return 0

    sequence_dir = _repo_path(args.sequence_dir) if args.sequence_dir else ROOT / "build" / "motion" / args.stage / "sequence"
    evidence_dir = _repo_path(args.evidence_dir) if args.evidence_dir else ROOT / "build" / "evidence" / args.stage / "motion"
    preserve_dir = _repo_path(args.preserve_dir) if args.preserve_dir else evidence_dir / "frames"
    review_dir = evidence_dir / "review"
    metadata_path = _metadata_path(sequence_dir)
    output_video = evidence_dir / ("path-lossless.mkv" if args.video == "lossless" else "path-high-quality.mp4")
    if args.every < 1:
        raise ValueError("--every 必须至少为 1")
    _assert_new_outputs([metadata_path, sequence_dir.parent / "capture.log", sequence_dir.parent / "native-sequence.json",
                         *[preserve_dir / f"frame_{n:03d}.png" for n in LANDMARKS],
                         review_dir / "index.html", review_dir / "motion-review.json", review_dir / "contact-sheet.png",
                         review_dir / "fine-line-closeups.png", output_video, output_video.with_suffix(output_video.suffix + ".ffprobe.json"),
                         output_video.with_suffix(output_video.suffix + ".ffmpeg.log")])
    program, shots_path, assets_path = _capture_parameters(args)
    metadata_path = _capture(args.stage, program, sequence_dir, preserve_dir, shots_path, assets_path)
    report = review_sequence(sequence_dir, review_dir, stage=args.stage, every=args.every,
                             frame_times_path=_repo_path(args.frame_times) if args.frame_times else None,
                             capture_metadata_path=metadata_path, roi=args.roi)
    _encode(sequence_dir, output_video, args.video, args.ffmpeg)
    print(f"阶段 {args.stage} 运动证据完成：PNG 候选 {report['inspection_candidates']['frames']}；视频 {output_video}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (FileExistsError, FileNotFoundError, RuntimeError, ValueError, OSError) as error:
        print(f"motion.py: {error}", file=sys.stderr)
        raise SystemExit(2)
