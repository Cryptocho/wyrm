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

from capture_support import clean_child_environment
from motion_review import FRAME_COUNT, FPS, LANDMARKS, review_sequence, _frame_paths

ROOT = Path(__file__).resolve().parents[1]
WIDTH, HEIGHT, STILL_FRAME = 1280, 720, 0
DEFAULT_SHOTS = "examples/archive/shots.json"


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


def _validate_native_metadata(path: Path, *, stage: str, shots_sha256: str) -> dict[str, Any]:
    native = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(native, dict):
        raise ValueError(f"native metadata must be a JSON object: {path}")
    expected_stage = "A" if stage == "A" else "current"
    expected = {
        "schemaVersion": 1,
        "stage": expected_stage,
        "frame": STILL_FRAME,
        "camera.id": "path",
        "dimensions": {"width": WIDTH, "height": HEIGHT},
        "buildIdentity.stage": expected_stage,
    }
    mismatches = []
    for key, value in expected.items():
        actual: Any = native
        for part in key.split("."):
            actual = actual.get(part) if isinstance(actual, dict) else None
        if actual != value:
            mismatches.append(f"{key}: expected {value!r}, got {actual!r}")
    native_shots_hash = native.get("shotsSha256", native.get("camera_manifest_sha256"))
    if native_shots_hash != shots_sha256:
        mismatches.append(f"shotsSha256: expected {shots_sha256}, got {native_shots_hash}")
    if native.get("width") != WIDTH or native.get("height") != HEIGHT:
        mismatches.append(f"top-level dimensions: expected {WIDTH}x{HEIGHT}, got {native.get('width')}x{native.get('height')}")
    if mismatches:
        raise ValueError("native metadata disagrees with capture contract: " + "; ".join(mismatches))
    return native


def _compare_official_stills(preserved: list[Path], official_dir: Path) -> dict[str, Any]:
    files: dict[str, Path] = {}
    manifest_path = official_dir / "manifest.json"
    if manifest_path.is_file():
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        if not isinstance(manifest, dict) or not isinstance(manifest.get("captures", []), list):
            raise ValueError(f"invalid official capture manifest: {manifest_path}")
        for capture in manifest.get("captures", []):
            if not isinstance(capture, dict):
                continue
            capture_id, file_name = capture.get("id"), capture.get("file")
            if capture_id in {f"path-{index:03d}" for index in LANDMARKS} and isinstance(file_name, str):
                official = (official_dir / file_name).resolve()
                try:
                    official.relative_to(official_dir.resolve())
                except ValueError as error:
                    raise ValueError(f"official manifest path escapes its evidence directory: {file_name}") from error
                files[capture_id] = official
    comparisons = []
    for index, path in zip(LANDMARKS, preserved, strict=True):
        capture_id = f"path-{index:03d}"
        official = files.get(capture_id)
        if official is None or not official.is_file():
            official = official_dir / f"{capture_id}.png"
        if not official.is_file():
            continue
        actual_pixels, official_pixels = _pixel_signature(path), _pixel_signature(official)
        comparisons.append({
            "frame": index,
            "preserved_png": str(path),
            "official_png": str(official),
            "pixel_identical": actual_pixels == official_pixels,
            "preserved_pixels": actual_pixels,
            "official_pixels": official_pixels,
        })
    return {
        "status": "not_present" if not comparisons else ("match" if all(c["pixel_identical"] for c in comparisons) else "mismatch"),
        "official_directory": str(official_dir),
        "comparisons": comparisons,
    }


def _capture(stage: str, program: Path, sequence_dir: Path, preserve_dir: Path,
             shots_path: Path, assets_path: Path | None) -> Path:
    if stage == "C" and assets_path is None:
        raise ValueError("C 阶段必须提供 --assets DIR")
    if stage != "C" and assets_path is not None:
        raise ValueError(f"{stage} 阶段不接受 --assets")
    if assets_path is not None and not assets_path.is_dir():
        raise FileNotFoundError(f"资产目录不存在：{assets_path}")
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
    preserve_dir.mkdir(parents=True, exist_ok=True)
    metadata_path = _metadata_path(sequence_dir)
    native_metadata_path = sequence_dir.parent / "native-sequence.json"
    log_path = sequence_dir.parent / "capture.log"
    preserved = [preserve_dir / f"frame_{index:03d}.png" for index in LANDMARKS]
    _assert_new_outputs([metadata_path, native_metadata_path, log_path, *preserved])

    command = [str(program), "--headless", "--no-validation", "--scene", "3d",
               "--shots", str(shots_path), "--camera", "path", "--frame", str(STILL_FRAME),
               "--width", str(WIDTH), "--height", str(HEIGHT), "--frames", str(FRAME_COUNT),
               "--sequence-dir", str(sequence_dir), "--metadata", str(native_metadata_path)]
    if assets_path is not None:
        command.extend(["--assets", str(assets_path)])
    env = _clean_headless_env()
    started = datetime.now(timezone.utc).isoformat()
    started_clock = time.monotonic()
    metadata: dict[str, Any] = {
        "schema": "wyrm.motion-capture.v1",
        "status": "running",
        "stage": stage,
        "command": command,
        "executable": {"path": str(program), "sha256": _sha256_file(program)},
        "git": _git_metadata(),
        "shots": {"path": str(shots_path), "sha256": _sha256_file(shots_path),
                  "scene": shots.get("scene"), "resolution": shots.get("resolution")},
        "assets_directory": str(assets_path) if assets_path is not None else None,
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
    if result.returncode != 0:
        metadata["status"] = "failed"
        _write_json(metadata_path, metadata)
        raise RuntimeError(f"相机路径捕获失败，退出码 {result.returncode}；日志：{log_path}")
    try:
        native = _validate_native_metadata(native_metadata_path, stage=stage, shots_sha256=metadata["shots"]["sha256"])
        frames = _frame_paths(sequence_dir)
        dimensions = set()
        for path in frames:
            with Image.open(path) as image:
                image.load()
                dimensions.add(image.size)
        if dimensions != {(WIDTH, HEIGHT)}:
            raise ValueError(f"序列帧尺寸必须一致且为 {WIDTH}x{HEIGHT}，实际：{sorted(dimensions)}")
    except (OSError, json.JSONDecodeError, ValueError) as error:
        metadata["status"] = "invalid_sequence_or_metadata"
        metadata["validation_error"] = str(error)
        _write_json(metadata_path, metadata)
        raise
    for index, path in zip(LANDMARKS, preserved, strict=True):
        shutil.copy2(frames[index], path)
    try:
        comparison = _compare_official_stills(preserved, ROOT / "build" / "evidence" / stage)
    except (OSError, ValueError) as error:
        metadata["status"] = "official_still_compare_failed"
        metadata["validation_error"] = str(error)
        _write_json(metadata_path, metadata)
        raise
    metadata["native_metadata_file"] = str(native_metadata_path)
    metadata["native_metadata_sha256"] = _sha256_file(native_metadata_path)
    metadata["native_metadata"] = native
    metadata["frame_count"] = len(frames)
    metadata["frame_size"] = {"width": WIDTH, "height": HEIGHT}
    metadata["preserved_landmark_pngs"] = [str(path) for path in preserved]
    metadata["official_still_comparison"] = comparison
    if comparison["status"] == "mismatch":
        metadata["status"] = "official_still_mismatch"
        _write_json(metadata_path, metadata)
        mismatched = [str(c["frame"]) for c in comparison["comparisons"] if not c["pixel_identical"]]
        raise RuntimeError("路径序列帧与官方静帧像素不一致，帧：" + ", ".join(mismatched))
    metadata["status"] = "success"
    _write_json(metadata_path, metadata)
    return metadata_path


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


def _capture_args(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--stage", required=True, choices=("A", "B", "C"), help="对照阶段")
    parser.add_argument("--program", help="可选覆盖默认的 A/B/C 可执行文件")
    parser.add_argument("--assets", help="C 阶段必需；A/B 阶段禁止")
    parser.add_argument("--shots", default=DEFAULT_SHOTS, help="相机清单；默认 examples/archive/shots.json")
    parser.add_argument("--sequence-dir", help="临时 PNG 序列目录；默认 build/motion/<stage>/sequence")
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
