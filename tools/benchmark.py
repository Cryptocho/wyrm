#!/usr/bin/env python3
"""Run the fixed desktop benchmark and assemble schema-v1 evidence."""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import statistics
import subprocess
import sys
from typing import Any

WARMUP_FRAMES = 120
SAMPLE_FRAMES = 600
ROUNDS = 3
SIZES = ((1280, 720), (2560, 1440))
B_EFFECTS_OFF = (
    "--disable", "ibl",
    "--disable", "ao",
    "--disable", "volume",
    "--disable", "bloom",
    "--disable", "aa",
    "--disable", "point-glow",
    "--disable", "fog",
)


class BenchmarkError(RuntimeError):
    pass


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for block in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def shader_digest(shader_root: Path) -> str | None:
    if not shader_root.is_dir():
        return None
    shaders = sorted(shader_root.rglob("*.spv"))
    if not shaders:
        return None
    digest = hashlib.sha256()
    for shader in shaders:
        digest.update(shader.relative_to(shader_root).as_posix().encode("utf-8"))
        digest.update(b"\0")
        with shader.open("rb") as source:
            for block in iter(lambda: source.read(1024 * 1024), b""):
                digest.update(block)
    return digest.hexdigest()


def percentile(values: list[float], quantile: float) -> float:
    if not values:
        raise BenchmarkError("cannot calculate a percentile from an empty sample set")
    ordered = sorted(values)
    position = (len(ordered) - 1) * quantile
    lower = math.floor(position)
    upper = math.ceil(position)
    if lower == upper:
        return ordered[lower]
    weight = position - lower
    return ordered[lower] * (1.0 - weight) + ordered[upper] * weight


def distribution(values: list[float]) -> dict[str, float] | None:
    if not values:
        return None
    return {
        "p50": percentile(values, 0.50),
        "p95": percentile(values, 0.95),
        "p99": percentile(values, 0.99),
    }


def numeric_values(samples: list[dict[str, Any]], key: str) -> list[float]:
    return [float(sample[key]) for sample in samples if isinstance(sample.get(key), (int, float))]


def stage_values(samples: list[dict[str, Any]], stage: str) -> list[float]:
    values: list[float] = []
    for sample in samples:
        stages = sample.get("gpu_stages_ms")
        if isinstance(stages, dict) and isinstance(stages.get(stage), (int, float)):
            values.append(float(stages[stage]))
    return values


def run_program(args: argparse.Namespace, output_dir: Path, run_id: str,
                width: int, height: int, round_index: int, effects_off: bool) -> Path:
    raw_path = output_dir / "benchmark_raw" / f"{run_id}-{width}x{height}-round-{round_index}.json"
    log_path = raw_path.with_suffix(".log")
    raw_path.parent.mkdir(parents=True, exist_ok=True)
    command = [
        str(args.executable),
        "--camera", "path",
        "--width", str(width),
        "--height", str(height),
        "--frames", str(WARMUP_FRAMES + SAMPLE_FRAMES),
        "--benchmark", str(raw_path),
    ]
    command.extend(["--shots", str(args.root / "examples" / "archive" / "shots.json")])
    if args.stage == "C":
        command.extend(["--assets", str(args.assets)])
    if effects_off:
        command.extend(B_EFFECTS_OFF)

    environment = os.environ.copy()
    for name in ("DISPLAY", "WAYLAND_DISPLAY", "WAYLAND_SOCKET"):
        environment.pop(name, None)
    environment["WYRM_WAYLAND_DRIVER"] = args.driver
    environment["WYRM_WAYLAND_OUTPUT_SIZE"] = args.wayland_output_size
    if args.wayland_log_dir:
        wayland_log = args.wayland_log_dir / f"{run_id}-{width}x{height}-round-{round_index}.log"
        wayland_log.parent.mkdir(parents=True, exist_ok=True)
        environment["WYRM_WAYLAND_LOG"] = str(wayland_log)
    invocation = [str(args.wayland_wrapper), "--", *command]

    with log_path.open("wb") as log:
        result = subprocess.run(invocation, cwd=args.root, env=environment,
                                stdout=log, stderr=subprocess.STDOUT, check=False)
    if result.returncode != 0:
        raise BenchmarkError(
            f"benchmark run {run_id} {width}x{height} round {round_index} failed "
            f"(exit {result.returncode}); see {log_path}"
        )
    if not raw_path.is_file():
        raise BenchmarkError(f"benchmark executable did not write its metrics file: {raw_path}")
    try:
        raw = json.loads(raw_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise BenchmarkError(f"invalid native metrics JSON {raw_path}: {error}") from error
    validate_raw(raw, raw_path, width, height)
    if args.stage == "A" and raw.get("version") != "A":
        raise BenchmarkError(f"stage A requires the immutable A executable, got version={raw.get('version')!r}")
    if args.stage != "A" and raw.get("version") == "A":
        raise BenchmarkError(f"stage {args.stage} cannot be measured with the immutable A executable")
    raw["device"]["icd"] = args.driver
    raw["round"] = round_index
    raw["run_log"] = log_path.relative_to(output_dir).as_posix()
    raw_path.write_text(json.dumps(raw, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    return raw_path


def validate_raw(raw: Any, path: Path, width: int, height: int) -> None:
    if not isinstance(raw, dict) or raw.get("schema_version") != 1:
        raise BenchmarkError(f"unsupported native benchmark schema in {path}")
    if raw.get("resolution_stable") is not True:
        raise BenchmarkError(f"benchmark frame extent changed during the run: {path}")
    if raw.get("width") != width or raw.get("height") != height:
        raise BenchmarkError(f"native benchmark extent does not match requested {width}x{height}: {path}")
    if raw.get("warmup_frames_recorded") != WARMUP_FRAMES:
        raise BenchmarkError(f"native benchmark did not record exactly {WARMUP_FRAMES} warmups: {path}")
    if raw.get("sample_frames_recorded") != SAMPLE_FRAMES:
        raise BenchmarkError(f"native benchmark did not record exactly {SAMPLE_FRAMES} samples: {path}")
    samples = raw.get("samples")
    if not isinstance(samples, list) or len(samples) != SAMPLE_FRAMES:
        raise BenchmarkError(f"native benchmark sample array is incomplete: {path}")
    if any(not isinstance(sample, dict) or sample.get("presented") is not True for sample in samples):
        raise BenchmarkError(f"one or more benchmark frames were not presented: {path}")
    if any(sample.get("width") != width or sample.get("height") != height for sample in samples):
        raise BenchmarkError(f"one or more samples used a different render extent: {path}")
    device = raw.get("device")
    if not isinstance(device, dict) or not device.get("gpu") or not device.get("driver"):
        raise BenchmarkError(f"native benchmark is missing GPU/driver identity: {path}")
    if not isinstance(device.get("timestamp_queries"), bool):
        raise BenchmarkError(f"native benchmark must declare timestamp query capability: {path}")
    if device.get("timestamp_queries"):
        misses = device.get("timestamp_query_read_misses")
        if not isinstance(misses, int) or misses != 0:
            raise BenchmarkError(f"nonblocking timestamp query reads were unavailable; complete existing GPU work before writing: {path}")
        for sample in samples:
            if (not isinstance(sample.get("gpu_frame_ms"), (int, float)) or
                    not isinstance(sample.get("gpu_render_span_ms"), (int, float))):
                raise BenchmarkError(f"timestamp queries are reported available but GPU samples are incomplete: {path}")
            stages = sample.get("gpu_stages_ms")
            if not isinstance(stages, dict) or any(not isinstance(stages.get(name), (int, float))
                                                   for name in ("clear", "sky", "shadow", "scene")):
                raise BenchmarkError(f"timestamp stage samples are incomplete: {path}")
    if not isinstance(device.get("present_blit_timestamp_queries"), bool):
        raise BenchmarkError(f"native benchmark must declare present-blit timestamp capability: {path}")
    if device.get("present_blit_timestamp_queries"):
        misses = device.get("present_blit_query_read_misses")
        if not isinstance(misses, int) or misses != 0 or any(
            not isinstance(sample.get("gpu_present_blit_ms"), (int, float)) for sample in samples
        ):
            raise BenchmarkError(f"present-blit timestamp samples are incomplete: {path}")


def load_samples(raw_paths: list[Path]) -> tuple[list[dict[str, Any]], list[dict[str, Any]]]:
    runs: list[dict[str, Any]] = []
    samples: list[dict[str, Any]] = []
    for path in raw_paths:
        raw = json.loads(path.read_text(encoding="utf-8"))
        runs.append(raw)
        samples.extend(raw["samples"])
    return runs, samples


def assert_consistent(runs: list[dict[str, Any]], field_path: tuple[str, ...], label: str) -> Any:
    values: list[Any] = []
    for run in runs:
        value: Any = run
        for name in field_path:
            value = value[name]
        values.append(value)
    if any(value != values[0] for value in values[1:]):
        raise BenchmarkError(f"benchmark runs disagree on {label}: {values}")
    return values[0]


def summarize_run(stage: str, width: int, height: int, effects_off: bool,
                  raw_paths: list[Path], output_dir: Path) -> dict[str, Any]:
    raw_runs, samples = load_samples(raw_paths)
    if len(raw_runs) != ROUNDS or len(samples) != ROUNDS * SAMPLE_FRAMES:
        raise BenchmarkError(f"expected {ROUNDS} complete rounds for {width}x{height}")
    for sample in samples:
        if not isinstance(sample, dict):
            raise BenchmarkError(f"malformed sample in {width}x{height} benchmark")
        for key in ("cpu_frame_ms", "cpu_submit_ms", "acquire_ms", "present_call_ms",
                    "render_wait_ms", "present_wait_ms", "other_wait_ms"):
            if not isinstance(sample.get(key), (int, float)):
                raise BenchmarkError(f"missing {key} sample for {width}x{height}")
        for key in ("draw_calls", "triangles", "submissions", "waits",
                    "acquire_calls", "present_call_calls", "render_wait_calls", "present_wait_calls"):
            if not isinstance(sample.get(key), int) or sample[key] < 0:
                raise BenchmarkError(f"invalid {key} counter for {width}x{height}")
        if sample["waits"] != sample["render_wait_calls"] + sample["present_wait_calls"]:
            raise BenchmarkError(f"wait counter does not match explicit wait calls for {width}x{height}")
    device = dict(raw_runs[0]["device"])
    gpu_name = assert_consistent(raw_runs, ("device", "gpu"), "GPU")
    driver = assert_consistent(raw_runs, ("device", "driver"), "driver")
    api = assert_consistent(raw_runs, ("device", "api"), "Vulkan API")
    timestamp_queries = assert_consistent(raw_runs, ("device", "timestamp_queries"), "timestamp query capability")
    present_blit_queries = assert_consistent(
        raw_runs, ("device", "present_blit_timestamp_queries"), "present-blit timestamp capability")
    present_mode = assert_consistent(raw_runs, ("vsync", "present_mode"), "present mode")
    vsync_enabled = assert_consistent(raw_runs, ("vsync", "enabled"), "VSync state")

    if stage == "A":
        effects = {name: False for name in ("ibl", "ao", "volumetric", "bloom", "aa")}
        effects_supported = False
        other_effects = {"point_glow": True, "fog": True}
    else:
        enabled = not effects_off
        effects = {name: enabled for name in ("ibl", "ao", "volumetric", "bloom", "aa")}
        effects_supported = True
        other_effects = {"point_glow": enabled, "fog": enabled}

    safe_id = "effects-off" if effects_off else "full"
    combined_samples = output_dir / "benchmark_raw" / f"samples-{safe_id}-{width}x{height}.json"
    combined_samples.write_text(json.dumps(samples, ensure_ascii=False, separators=(",", ":")) + "\n",
                                encoding="utf-8")
    relative_samples = combined_samples.relative_to(output_dir).as_posix()

    gpu_values = numeric_values(samples, "gpu_frame_ms") if timestamp_queries else []
    gpu_span_values = numeric_values(samples, "gpu_render_span_ms") if timestamp_queries else []
    if timestamp_queries and (len(gpu_values) != len(samples) or len(gpu_span_values) != len(samples)):
        raise BenchmarkError(f"GPU timestamp samples are incomplete for {width}x{height}")
    present_blit_values = numeric_values(samples, "gpu_present_blit_ms") if present_blit_queries else []
    if present_blit_queries and len(present_blit_values) != len(samples):
        raise BenchmarkError(f"present-blit GPU timestamp samples are incomplete for {width}x{height}")
    present_blit_reason = None if present_blit_queries else "present-blit timestamp pool unavailable"
    gpu_reason = None
    if not timestamp_queries:
        gpu_reason = assert_consistent(raw_runs, ("device", "timestamp_query_reason"), "timestamp failure reason")

    allocation_values = [run.get("peak_memory_bytes") for run in raw_runs]
    if any(not isinstance(value, int) or value <= 0 for value in allocation_values):
        memory_peak: int | None = None
        memory_metric = "unavailable"
        memory_reason = "tracked Wyrm allocation accounting produced no positive total"
    else:
        memory_peak = max(allocation_values)
        memory_metric = assert_consistent(raw_runs, ("memory_metric",), "allocation metric")
        memory_reason = None

    def median_count(key: str) -> int | float:
        return statistics.median(int(sample[key]) for sample in samples)

    run: dict[str, Any] = {
        "width": width,
        "height": height,
        "effects": effects,
        "effects_supported": effects_supported,
        "other_effects": other_effects,
        "warmup_frames": WARMUP_FRAMES,
        "sample_frames": SAMPLE_FRAMES,
        "rounds": ROUNDS,
        "rounds_recorded": ROUNDS,
        "sample_count_total": len(samples),
        "cpu_frame_ms": distribution(numeric_values(samples, "cpu_frame_ms")),
        "gpu_frame_ms": distribution(gpu_values),
        "gpu_render_span_ms": distribution(gpu_span_values),
        "gpu_present_blit_ms": distribution(present_blit_values),
        "gpu_present_blit_reason": present_blit_reason,
        "gpu_frame_reason": gpu_reason,
        "cpu_submit_ms": distribution(numeric_values(samples, "cpu_submit_ms")),
        "acquire_ms": distribution(numeric_values(samples, "acquire_ms")),
        "present_call_ms": distribution(numeric_values(samples, "present_call_ms")),
        "render_wait_ms": distribution(numeric_values(samples, "render_wait_ms")),
        "present_wait_ms": distribution(numeric_values(samples, "present_wait_ms")),
        "other_wait_ms": distribution(numeric_values(samples, "other_wait_ms")),
        "gpu_stages_ms": {
            name: distribution(stage_values(samples, name)) if timestamp_queries else None
            for name in ("clear", "sky", "shadow", "scene")
        },
        "draw_calls": median_count("draw_calls"),
        "triangles": median_count("triangles"),
        "submissions": median_count("submissions"),
        "waits": median_count("waits"),
        "acquire_calls": median_count("acquire_calls"),
        "present_call_calls": median_count("present_call_calls"),
        "render_wait_calls": median_count("render_wait_calls"),
        "present_wait_calls": median_count("present_wait_calls"),
        "draw_calls_total": sum(int(sample["draw_calls"]) for sample in samples),
        "triangles_total": sum(int(sample["triangles"]) for sample in samples),
        "submissions_total": sum(int(sample["submissions"]) for sample in samples),
        "waits_total": sum(int(sample["waits"]) for sample in samples),
        "acquire_calls_total": sum(int(sample["acquire_calls"]) for sample in samples),
        "present_call_calls_total": sum(int(sample["present_call_calls"]) for sample in samples),
        "render_wait_calls_total": sum(int(sample["render_wait_calls"]) for sample in samples),
        "present_wait_calls_total": sum(int(sample["present_wait_calls"]) for sample in samples),
        "peak_memory_bytes": memory_peak,
        "memory_metric": memory_metric,
        "memory_reason": memory_reason,
        "samples_file": relative_samples,
        "presented_frames": sum(sample.get("presented") is True for sample in samples),
        "rounds_recorded_ids": [run["round"] for run in raw_runs],
        "raw_runs": [path.relative_to(output_dir).as_posix() for path in raw_paths],
        "device": device,
        "vsync": {
            "enabled": vsync_enabled,
            "present_mode": present_mode,
            "wait_included": True,
            "notes": "CPU frame time includes acquire/present API calls and explicit wait calls; waits is an explicit synchronization call count, with API call durations reported separately.",
        },
    }
    run["device"].update({"gpu": gpu_name, "driver": driver, "api": api})
    return run


def git_commit(root: Path) -> str | None:
    result = subprocess.run(["git", "rev-parse", "HEAD"], cwd=root,
                            capture_output=True, text=True, check=False)
    return result.stdout.strip() if result.returncode == 0 else None


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--executable", required=True, type=Path, help="release wyrm_desktop executable")
    parser.add_argument("--stage", required=True, choices=("A", "B", "C"))
    parser.add_argument("--output", required=True, type=Path, help="stage evidence directory")
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--driver", choices=("radv", "lvp"), default="radv")
    parser.add_argument("--wayland-wrapper", type=Path)
    parser.add_argument("--wayland-output-size", default="3200x1800")
    parser.add_argument("--wayland-log-dir", type=Path)
    parser.add_argument("--assets", type=Path, help="generated GLB directory, required only for stage C")
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    args.root = args.root.resolve()
    args.executable = args.executable.resolve()
    args.output = args.output.resolve()
    if args.assets is not None:
        args.assets = args.assets.resolve()
    if args.wayland_wrapper is None:
        args.wayland_wrapper = args.root / "tools" / "isolated_wayland.sh"
    else:
        args.wayland_wrapper = args.wayland_wrapper.resolve()
    if args.wayland_log_dir is not None:
        args.wayland_log_dir = args.wayland_log_dir.resolve()
    if not args.executable.is_file():
        raise BenchmarkError(f"desktop executable is missing: {args.executable}")
    if not args.wayland_wrapper.is_file():
        raise BenchmarkError(f"isolated Wayland launcher is missing: {args.wayland_wrapper}")
    if args.stage == "C":
        if args.assets is None or not args.assets.is_dir():
            raise BenchmarkError("stage C requires an existing --assets directory")
    elif args.assets is not None:
        raise BenchmarkError("--assets is valid only for stage C; A/B must use their frozen procedural inputs")
    args.output.mkdir(parents=True, exist_ok=True)

    all_runs: list[dict[str, Any]] = []
    run_paths: dict[tuple[int, int, bool], list[Path]] = {}
    configs = [(width, height, False) for width, height in SIZES]
    if args.stage == "B":
        configs.extend((width, height, True) for width, height in SIZES)

    for width, height, effects_off in configs:
        run_id = "effects-off" if effects_off else "full"
        raw_paths = [
            run_program(args, args.output, run_id, width, height, round_index, effects_off)
            for round_index in range(1, ROUNDS + 1)
        ]
        run_paths[(width, height, effects_off)] = raw_paths
        all_runs.append(summarize_run(args.stage, width, height, effects_off, raw_paths, args.output))

    first_raw = json.loads(run_paths[(SIZES[0][0], SIZES[0][1], False)][0].read_text(encoding="utf-8"))
    build_root = args.executable.parent
    shader_hash = shader_digest(build_root / "shaders")
    if shader_hash is None:
        shader_hash = "unavailable"
    output = {
        "schema_version": 1,
        "stage": args.stage,
        "build": {
            "executable_sha256": sha256_file(args.executable),
            "shader_sha256": shader_hash,
            "git_commit": git_commit(args.root),
        },
        "device": first_raw["device"],
        "path": {"id": "480", "frames": 480, "fixed_hz": 60},
        "vsync": first_raw["vsync"],
        "runs": all_runs,
        "notes": [
            "CPU/GPU distributions are computed from all measured frames across three independent rounds using linear-interpolated P50/P95/P99.",
            "draw_calls, triangles, submissions, and explicit waits are per-frame medians; *_total fields are sums across all 1800 measured frames.",
            "Acquire/present API durations are separate from explicit wait-call counts and present_wait_ms.",
            "gpu_frame_ms sums isolated clear/sky/shadow/scene intervals; gpu_render_span_ms also includes inter-submit GPU queue gaps.",
            "Benchmark captures no screenshot and performs no per-frame image readback.",
        ],
    }
    final_path = args.output / "benchmark.json"
    final_path.write_text(json.dumps(output, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(final_path)
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (BenchmarkError, OSError, json.JSONDecodeError) as error:
        print(f"benchmark.py: {error}", file=sys.stderr)
        raise SystemExit(1)
