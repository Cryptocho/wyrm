#!/usr/bin/env python3
"""Run the fixed desktop benchmark and assemble schema-v1 evidence."""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import re
from pathlib import Path
import statistics
import subprocess
import sys
from typing import Any

WARMUP_FRAMES = 120
SAMPLE_FRAMES = 600
ROUNDS = 3
SIZES = ((1280, 720), (2560, 1440))
ASSET_COMPONENTS = ("meridian", "orbits", "shrine", "arcade", "dressing")
PRESENT_MODES = {"IMMEDIATE", "MAILBOX", "FIFO", "FIFO_RELAXED"}
B_EFFECTS_OFF = (
    "--disable", "ibl",
    "--disable", "ao",
    "--disable", "volume",
    "--disable", "bloom",
    "--disable", "aa",
)


class BenchmarkError(RuntimeError):
    pass


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for block in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()

def validate_assets_directory(assets_path: Path) -> None:
    if not assets_path.is_dir():
        raise BenchmarkError(f"C assets directory does not exist: {assets_path}")
    missing = [str(assets_path / f"{name}.glb") for name in ASSET_COMPONENTS
               if not (assets_path / f"{name}.glb").is_file()]
    if missing:
        raise BenchmarkError("full C assets are missing required GLBs: " + ", ".join(missing))


def validate_asset_identity(raw: dict[str, Any], path: Path, stage: str,
                            assets_path: Path | None) -> None:
    identities = raw.get("assetIdentity")
    if stage != "C":
        if "assetIdentity" in raw:
            raise BenchmarkError(f"stage {stage} unexpectedly loaded C assets: {path}")
        return
    if assets_path is None:
        raise BenchmarkError("stage C requires the full --assets directory")
    validate_assets_directory(assets_path)
    if not isinstance(identities, list) or len(identities) != len(ASSET_COMPONENTS):
        raise BenchmarkError(f"stage C must report all five loaded component assets: {path}")
    for identity, component in zip(identities, ASSET_COMPONENTS, strict=True):
        if not isinstance(identity, dict) or identity.get("component") != component:
            raise BenchmarkError(f"stage C assetIdentity must list {component!r} in canonical order: {path}")
        asset_file = (assets_path / f"{component}.glb").resolve()
        runtime_path = identity.get("path")
        if not isinstance(runtime_path, str) or not Path(runtime_path).is_absolute():
            raise BenchmarkError(f"stage C {component} identity path must be absolute: {path}")
        try:
            resolved_runtime_path = Path(runtime_path).resolve(strict=True)
        except OSError as error:
            raise BenchmarkError(f"stage C {component} identity path is unavailable: {path}") from error
        if runtime_path != str(resolved_runtime_path) or resolved_runtime_path != asset_file:
            raise BenchmarkError(f"stage C {component} identity path differs from the requested GLB: {path}")
        if identity.get("sha256") != sha256_file(asset_file):
            raise BenchmarkError(f"stage C {component} loaded SHA differs from the requested GLB: {path}")
        stats = identity.get("stats")
        if not isinstance(stats, dict):
            raise BenchmarkError(f"stage C {component} identity is missing importer statistics: {path}")
        for key in ("nodes", "primitives", "triangles", "materials", "images"):
            value = stats.get(key)
            if not isinstance(value, int) or isinstance(value, bool) or value < 0:
                raise BenchmarkError(f"stage C {component} identity has invalid stats.{key}: {path}")
        if any(stats[key] == 0 for key in ("nodes", "primitives", "triangles", "materials")):
            raise BenchmarkError(f"stage C {component} identity reports an empty asset: {path}")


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

def pass_values(samples: list[dict[str, Any]], stage: str) -> list[float]:
    values: list[float] = []
    for sample in samples:
        passes = sample.get("gpu_passes_ms")
        if isinstance(passes, dict) and isinstance(passes.get(stage), (int, float)):
            values.append(float(passes[stage]))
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
    for name in ("DISPLAY", "WAYLAND_DISPLAY", "WAYLAND_SOCKET", "XDG_RUNTIME_DIR", "XDG_SESSION_TYPE"):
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
    validate_raw(raw, raw_path, width, height, args.stage, effects_off, args.assets)
    raw["device"]["icd"] = args.driver
    raw["round"] = round_index
    raw["run_log"] = log_path.relative_to(output_dir).as_posix()
    raw_path.write_text(json.dumps(raw, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    return raw_path


def setting_flag(settings: dict[str, Any], name: str, *aliases: str) -> bool:
    for key in (name, *aliases):
        if key in settings:
            value = settings[key]
            if not isinstance(value, bool):
                raise BenchmarkError(f"render_settings.{key} must be a boolean")
            return value
    raise BenchmarkError(f"render_settings is missing {name}")

def assert_legacy_effects_unchanged(full_settings: dict[str, Any],
                                    off_settings: dict[str, Any], context: str) -> None:
    for name, aliases in (("point_glow", ("pointGlow",)), ("fog", ())):
        if setting_flag(full_settings, name, *aliases) != setting_flag(off_settings, name, *aliases):
            raise BenchmarkError(
                f"{context} changed legacy {name}; only IBL, AO, volume, Bloom and AA may be disabled"
            )


def validate_raw(raw: Any, path: Path, width: int, height: int,
                 stage: str, effects_off: bool, assets_path: Path | None = None) -> None:
    if not isinstance(raw, dict) or raw.get("schema_version") != 1:
        raise BenchmarkError(f"unsupported native benchmark schema in {path}")
    expected_version = "A" if stage == "A" else "current"
    if raw.get("version") != expected_version:
        raise BenchmarkError(
            f"stage {stage} requires native version {expected_version!r}, got {raw.get('version')!r}: {path}"
        )
    validate_asset_identity(raw, path, stage, assets_path)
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
    vsync = raw.get("vsync")
    if not isinstance(vsync, dict) or vsync.get("present_mode") not in PRESENT_MODES:
        raise BenchmarkError(f"native benchmark is missing a recognized present mode: {path}")
    expected_vsync = vsync["present_mode"] != "IMMEDIATE"
    if vsync.get("enabled") is not expected_vsync or vsync.get("wait_included") is not True:
        raise BenchmarkError(f"native present mode/VSync identity is inconsistent: {path}")
    for sample in samples:
        for key in ("cpu_frame_ms", "cpu_submit_ms", "acquire_ms", "present_call_ms",
                    "render_wait_ms", "present_wait_ms", "other_wait_ms"):
            value = sample.get(key) if isinstance(sample, dict) else None
            if (not isinstance(value, (int, float)) or isinstance(value, bool) or
                    not math.isfinite(float(value)) or value < 0):
                raise BenchmarkError(f"native timing {key} must be finite and non-negative: {path}")
    device = raw.get("device")
    if not isinstance(device, dict) or not device.get("gpu") or not device.get("driver"):
        raise BenchmarkError(f"native benchmark is missing GPU/driver identity: {path}")
    if not isinstance(device.get("timestamp_queries"), bool):
        raise BenchmarkError(f"native benchmark must declare timestamp query capability: {path}")
    if stage in ("B", "C"):
        drain_calls = raw.get("shutdown_drain_calls")
        drain_ms = raw.get("shutdown_drain_ms")
        if (not isinstance(drain_calls, int) or isinstance(drain_calls, bool) or drain_calls != 1 or
                not isinstance(drain_ms, (int, float)) or isinstance(drain_ms, bool) or
                not math.isfinite(float(drain_ms)) or drain_ms < 0):
            raise BenchmarkError(f"B/C native benchmark must report one successful final drain: {path}")
        shutdown_wait_calls = raw.get("shutdown_wait_calls")
        shutdown_wait_ms = raw.get("shutdown_wait_ms")
        wait_call_parts = [raw.get(f"shutdown_{kind}_wait_calls") for kind in ("render", "present", "other")]
        wait_ms_parts = [raw.get(f"shutdown_{kind}_wait_ms") for kind in ("render", "present", "other")]
        if (not isinstance(shutdown_wait_calls, int) or isinstance(shutdown_wait_calls, bool) or
                shutdown_wait_calls < 0 or any(not isinstance(value, int) or isinstance(value, bool) or value < 0
                                               for value in wait_call_parts) or
                sum(wait_call_parts) != shutdown_wait_calls):
            raise BenchmarkError(f"invalid typed shutdown-wait counters: {path}")
        if (not isinstance(shutdown_wait_ms, (int, float)) or isinstance(shutdown_wait_ms, bool) or
                not math.isfinite(float(shutdown_wait_ms)) or shutdown_wait_ms < 0 or
                any(not isinstance(value, (int, float)) or isinstance(value, bool) or
                    not math.isfinite(float(value)) or value < 0 for value in wait_ms_parts) or
                not math.isclose(float(shutdown_wait_ms), sum(float(value) for value in wait_ms_parts),
                                 rel_tol=1e-6, abs_tol=1e-6)):
            raise BenchmarkError(f"invalid typed shutdown-wait durations: {path}")

    render_graph: list[str] | None = None
    if stage in ("B", "C"):
        settings = raw.get("render_settings")
        if not isinstance(settings, dict):
            raise BenchmarkError(f"native B/C benchmark is missing effective render_settings: {path}")
        flags = {
            "ibl": setting_flag(settings, "ibl"),
            "ao": setting_flag(settings, "ao"),
            "volume": setting_flag(settings, "volume", "volumetric"),
            "bloom": setting_flag(settings, "bloom"),
            "aa": setting_flag(settings, "aa"),
            "point_glow": setting_flag(settings, "point_glow", "pointGlow"),
            "fog": setting_flag(settings, "fog"),
        }
        debug = settings.get("debug", settings.get("debugView"))
        if debug not in ("final", "Final", 0):
            raise BenchmarkError(f"performance benchmark must use the final debug view: {path}")
        exposure = settings.get("exposure_ev", settings.get("exposureEV"))
        if not isinstance(exposure, (int, float)) or isinstance(exposure, bool) or not math.isfinite(float(exposure)):
            raise BenchmarkError(f"render_settings must include a finite exposure value: {path}")
        if effects_off:
            still_enabled = [name for name in ("ibl", "ao", "volume", "bloom", "aa") if flags[name]]
            if still_enabled:
                raise BenchmarkError(f"new-effects-off request did not disable {still_enabled}: {path}")
        else:
            disabled = [name for name in ("ibl", "ao", "volume", "bloom", "aa") if not flags[name]]
            if disabled:
                raise BenchmarkError(f"default benchmark unexpectedly disabled effects {disabled}: {path}")

        graph = raw.get("render_graph")
        if not isinstance(graph, list) or not graph or any(not isinstance(name, str) or not name for name in graph):
            raise BenchmarkError(f"native B/C benchmark is missing actual render_graph labels: {path}")
        if len(set(graph)) != len(graph):
            raise BenchmarkError(f"native render_graph contains duplicate labels: {path}")
        allowed_graph = {
            "shadow", "prepass", "ao", "ao-denoise", "sky-opaque",
            "scatter", "scatter-composite", "tone-map", "fxaa",
        }
        if any(name not in allowed_graph and
               re.fullmatch(r"bloom-(?:down|up)\.\d+", name) is None for name in graph):
            raise BenchmarkError(f"native render_graph contains an unknown stage label: {path}")
        if not {"shadow", "sky-opaque", "tone-map"}.issubset(graph):
            raise BenchmarkError(f"native render_graph is missing mandatory stages: {path}")
        ao_passes = {"prepass", "ao", "ao-denoise"}
        if flags["ao"] and not ao_passes.issubset(graph):
            raise BenchmarkError(f"effective AO setting is missing selected graph passes: {path}")
        if not flags["ao"] and ao_passes.intersection(graph):
            raise BenchmarkError(f"disabled AO still selected graph passes: {path}")
        scatter_passes = {"scatter", "scatter-composite"}
        if flags["volume"] and not scatter_passes.issubset(graph):
            raise BenchmarkError(f"effective volume setting is missing selected graph passes: {path}")
        if not flags["volume"] and scatter_passes.intersection(graph):
            raise BenchmarkError(f"disabled volume still selected graph passes: {path}")
        bloom_passes = [name for name in graph if name.startswith("bloom-down.") or name.startswith("bloom-up.")]
        if flags["bloom"] != bool(bloom_passes):
            raise BenchmarkError(f"effective Bloom setting disagrees with selected graph passes: {path}")
        if flags["aa"] != ("fxaa" in graph):
            raise BenchmarkError(f"effective AA setting disagrees with selected graph passes: {path}")
        render_graph = graph
        for sample in samples:
            submit_parts = []
            for key in ("render_submissions", "present_submissions", "other_submissions"):
                value = sample.get(key)
                if not isinstance(value, int) or isinstance(value, bool) or value < 0:
                    raise BenchmarkError(f"native B/C sample is missing valid {key}: {path}")
                submit_parts.append(value)
            if sum(submit_parts) != sample.get("submissions"):
                raise BenchmarkError(f"typed submissions do not sum to submissions: {path}")
            other_wait_calls = sample.get("other_wait_calls")
            if not isinstance(other_wait_calls, int) or isinstance(other_wait_calls, bool) or other_wait_calls < 0:
                raise BenchmarkError(f"native B/C sample is missing valid other_wait_calls: {path}")
            if sample.get("waits") != sample.get("render_wait_calls", 0) + sample.get("present_wait_calls", 0) + other_wait_calls:
                raise BenchmarkError(f"wait total does not equal all typed wait calls: {path}")

    if device.get("timestamp_queries"):
        misses = device.get("timestamp_query_read_misses")
        if not isinstance(misses, int) or isinstance(misses, bool) or misses != 0:
            raise BenchmarkError(f"nonblocking timestamp query reads were unavailable; complete existing GPU work before writing: {path}")
        for sample in samples:
            gpu_frame = sample.get("gpu_frame_ms")
            span = sample.get("gpu_render_span_ms")
            if (not isinstance(gpu_frame, (int, float)) or isinstance(gpu_frame, bool) or
                    not math.isfinite(float(gpu_frame)) or gpu_frame < 0 or
                    not isinstance(span, (int, float)) or isinstance(span, bool) or
                    not math.isfinite(float(span)) or span < 0):
                raise BenchmarkError(f"timestamp queries are reported available but GPU samples are incomplete: {path}")
            stages = sample.get("gpu_stages_ms")
            if not isinstance(stages, dict) or any(
                    not isinstance(stages.get(name), (int, float)) or isinstance(stages.get(name), bool) or
                    not math.isfinite(float(stages[name])) or stages[name] < 0
                    for name in ("clear", "sky", "shadow", "scene")):
                raise BenchmarkError(f"timestamp stage samples are incomplete: {path}")
            if not math.isclose(float(gpu_frame), sum(float(stages[name]) for name in
                                                     ("clear", "sky", "shadow", "scene")),
                                rel_tol=1e-6, abs_tol=1e-6):
                raise BenchmarkError(f"GPU frame total disagrees with legacy stage buckets: {path}")
            if stage in ("B", "C"):
                passes = sample.get("gpu_passes_ms")
                if not isinstance(passes, dict) or set(passes) != set(render_graph or []):
                    raise BenchmarkError(f"measured graph-pass labels disagree with render_graph: {path}")
                if any(value is None for value in passes.values()):
                    raise BenchmarkError(f"selected graph stage is missing a timestamp: {path}")
                if any(not isinstance(value, (int, float)) or isinstance(value, bool) or
                       not math.isfinite(float(value)) or value < 0 for value in passes.values()):
                    raise BenchmarkError(f"invalid graph-pass timing in {path}")
    elif stage in ("B", "C"):
        for sample in samples:
            if sample.get("gpu_frame_ms") is not None or sample.get("gpu_render_span_ms") is not None:
                raise BenchmarkError(f"GPU frame timing reported without timestamp capability: {path}")
            stages = sample.get("gpu_stages_ms")
            if not isinstance(stages, dict) or any(value is not None for value in stages.values()):
                raise BenchmarkError(f"legacy GPU stages reported without timestamp capability: {path}")
            passes = sample.get("gpu_passes_ms")
            if not isinstance(passes, dict) or set(passes) != set(render_graph or []):
                raise BenchmarkError(f"unavailable graph-pass labels disagree with render_graph: {path}")
            if any(value is not None for value in passes.values()):
                raise BenchmarkError(f"GPU graph-pass timing reported without timestamp capability: {path}")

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
        other_wait_calls = sample.get("other_wait_calls", 0)
        if not isinstance(other_wait_calls, int) or other_wait_calls < 0:
            raise BenchmarkError(f"invalid other_wait_calls counter for {width}x{height}")
        if sample["waits"] != sample["render_wait_calls"] + sample["present_wait_calls"] + other_wait_calls:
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

    render_settings: dict[str, Any] | None = None
    render_graph: list[str] | None = None
    if stage == "A":
        effects = {name: False for name in ("ibl", "ao", "volumetric", "bloom", "aa")}
        effects_supported = False
        other_effects = {"point_glow": True, "fog": True}
    else:
        render_settings = assert_consistent(raw_runs, ("render_settings",), "effective render settings")
        render_graph = assert_consistent(raw_runs, ("render_graph",), "actual render graph")
        effects = {
            "ibl": setting_flag(render_settings, "ibl"),
            "ao": setting_flag(render_settings, "ao"),
            "volumetric": setting_flag(render_settings, "volume", "volumetric"),
            "bloom": setting_flag(render_settings, "bloom"),
            "aa": setting_flag(render_settings, "aa"),
        }
        effects_supported = True
        other_effects = {
            "point_glow": setting_flag(render_settings, "point_glow", "pointGlow"),
            "fog": setting_flag(render_settings, "fog"),
        }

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

    def optional_median_count(key: str) -> int | float | None:
        values = [sample.get(key) for sample in samples]
        if any(not isinstance(value, int) or isinstance(value, bool) or value < 0 for value in values):
            return None
        return statistics.median(values)

    pass_names = sorted({
        name
        for sample in samples
        for name in (sample.get("gpu_passes_ms") or {})
        if isinstance(sample.get("gpu_passes_ms"), dict)
    })
    def shutdown_count(key: str) -> int | float | None:
        values = [raw.get(key) for raw in raw_runs]
        if any(not isinstance(value, int) or isinstance(value, bool) or value < 0 for value in values):
            return None
        return statistics.median(values)

    def shutdown_count_total(key: str) -> int | None:
        values = [raw.get(key) for raw in raw_runs]
        if any(not isinstance(value, int) or isinstance(value, bool) or value < 0 for value in values):
            return None
        return sum(values)

    def shutdown_ms_distribution(key: str) -> dict[str, float] | None:
        values = [raw.get(key) for raw in raw_runs]
        if any(not isinstance(value, (int, float)) or isinstance(value, bool) or
               not math.isfinite(float(value)) or value < 0 for value in values):
            return None
        return distribution([float(value) for value in values])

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
        "render_submissions": optional_median_count("render_submissions"),
        "present_submissions": optional_median_count("present_submissions"),
        "other_submissions": optional_median_count("other_submissions"),
        "draw_calls": median_count("draw_calls"),
        "triangles": median_count("triangles"),
        "submissions": median_count("submissions"),
        "waits": median_count("waits"),
        "acquire_calls": median_count("acquire_calls"),
        "present_call_calls": median_count("present_call_calls"),
        "render_wait_calls": median_count("render_wait_calls"),
        "present_wait_calls": median_count("present_wait_calls"),
        "other_wait_calls": optional_median_count("other_wait_calls"),
        "draw_calls_total": sum(int(sample["draw_calls"]) for sample in samples),
        "triangles_total": sum(int(sample["triangles"]) for sample in samples),
        "submissions_total": sum(int(sample["submissions"]) for sample in samples),
        "waits_total": sum(int(sample["waits"]) for sample in samples),
        "acquire_calls_total": sum(int(sample["acquire_calls"]) for sample in samples),
        "present_call_calls_total": sum(int(sample["present_call_calls"]) for sample in samples),
        "render_wait_calls_total": sum(int(sample["render_wait_calls"]) for sample in samples),
        "present_wait_calls_total": sum(int(sample["present_wait_calls"]) for sample in samples),
        "other_wait_calls_total": sum(int(sample.get("other_wait_calls", 0)) for sample in samples),
        "render_submissions_total": (sum(int(sample["render_submissions"]) for sample in samples)
                                     if all(isinstance(sample.get("render_submissions"), int) for sample in samples) else None),
        "present_submissions_total": (sum(int(sample["present_submissions"]) for sample in samples)
                                      if all(isinstance(sample.get("present_submissions"), int) for sample in samples) else None),
        "other_submissions_total": (sum(int(sample["other_submissions"]) for sample in samples)
                                    if all(isinstance(sample.get("other_submissions"), int) for sample in samples) else None),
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
    if stage in ("B", "C"):
        for key in ("shutdown_drain_calls", "shutdown_wait_calls",
                    "shutdown_render_wait_calls", "shutdown_present_wait_calls",
                    "shutdown_other_wait_calls"):
            run[key] = shutdown_count(key)
            run[f"{key}_total"] = shutdown_count_total(key)
        for key in ("shutdown_drain_ms", "shutdown_wait_ms",
                    "shutdown_render_wait_ms", "shutdown_present_wait_ms",
                    "shutdown_other_wait_ms"):
            run[key] = shutdown_ms_distribution(key)
    run["device"].update({"gpu": gpu_name, "driver": driver, "api": api})
    if stage in ("B", "C"):
        run["render_settings"] = render_settings
        run["render_graph"] = render_graph
        run["gpu_passes_ms"] = (
            {name: distribution(pass_values(samples, name)) for name in pass_names}
            if timestamp_queries else None
        )
    return run


def git_commit(root: Path) -> str | None:
    result = subprocess.run(["git", "rev-parse", "HEAD"], cwd=root,
                            capture_output=True, text=True, check=False)
    return result.stdout.strip() if result.returncode == 0 else None


def validate_output_target(output_dir: Path, stage: str) -> None:
    output_dir = Path(os.path.abspath(output_dir))
    for candidate in (output_dir, *output_dir.parents):
        if candidate.is_symlink():
            raise BenchmarkError(f"benchmark output path must not traverse symlinks: {candidate}")
    if output_dir.exists() and not output_dir.is_dir():
        raise BenchmarkError(f"benchmark output is not a directory: {output_dir}")
    if not output_dir.exists():
        return

    manifest_path = output_dir / "manifest.json"
    if manifest_path.is_symlink():
        raise BenchmarkError(f"stage manifest must not be a symlink: {manifest_path}")
    if manifest_path.exists():
        if not manifest_path.is_file():
            raise BenchmarkError(f"stage manifest is not a file: {manifest_path}")
        try:
            manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError) as error:
            raise BenchmarkError(f"cannot validate existing stage manifest {manifest_path}: {error}") from error
        if not isinstance(manifest, dict) or manifest.get("stage") != stage:
            manifest_stage = manifest.get("stage") if isinstance(manifest, dict) else None
            raise BenchmarkError(
                f"benchmark stage {stage} does not match existing manifest stage {manifest_stage!r}: {manifest_path}"
            )

    benchmark_path = output_dir / "benchmark.json"
    if benchmark_path.is_symlink():
        raise BenchmarkError(f"benchmark output must not be a symlink: {benchmark_path}")
    if benchmark_path.exists():
        raise BenchmarkError(f"benchmark output already exists; refusing to overwrite: {benchmark_path}")

    raw_dir = output_dir / "benchmark_raw"
    if raw_dir.is_symlink():
        raise BenchmarkError(f"benchmark raw output directory must not be a symlink: {raw_dir}")
    if raw_dir.exists():
        if not raw_dir.is_dir():
            raise BenchmarkError(f"benchmark raw output is not a directory: {raw_dir}")
        try:
            stale_outputs = list(raw_dir.iterdir())
        except OSError as error:
            raise BenchmarkError(f"cannot inspect benchmark raw output directory {raw_dir}: {error}") from error
        if stale_outputs:
            raise BenchmarkError(
                f"benchmark raw output already contains files; refusing stale output collisions: {raw_dir}"
            )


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
    args.output = Path(os.path.abspath(args.output))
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
        if args.assets is None:
            raise BenchmarkError("stage C requires an existing --assets directory")
        validate_assets_directory(args.assets)
    elif args.assets is not None:
        raise BenchmarkError("--assets is valid only for stage C; A/B must use their frozen procedural inputs")
    validate_output_target(args.output, args.stage)
    args.output = args.output.resolve()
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

    if args.stage == "B":
        for width, height in SIZES:
            full_runs = [json.loads(path.read_text(encoding="utf-8"))
                         for path in run_paths[(width, height, False)]]
            off_runs = [json.loads(path.read_text(encoding="utf-8"))
                        for path in run_paths[(width, height, True)]]
            for round_index, (full, off) in enumerate(zip(full_runs, off_runs), start=1):
                assert_legacy_effects_unchanged(
                    full["render_settings"], off["render_settings"],
                    f"B effects-off round {round_index} at {width}x{height}",
                )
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
            "gpu_frame_ms sums the disjoint clear/sky/shadow/scene buckets; gpu_render_span_ms also includes inter-submit GPU queue gaps.",
            "B/C retain effective render_settings and the actual render_graph labels; GPU pass distributions are checked against those labels.",
            "B effects-off disables only IBL, AO, volume, Bloom and AA; point glow and fog remain at their full-run defaults and are cross-checked.",
            "One final device drain and any presenter-slot fence waits are reported separately as shutdown_* and excluded from frame samples.",
            "Benchmark captures no screenshot and performs no per-frame image readback.",
            "A and B/C use native stage identities A and current respectively; C additionally verifies all five actual loaded GLB hashes.",
            "The full C benchmark uses --assets without --component; B rejects asset identities to prevent procedural fallback.",
            "Raw per-frame CPU, GPU, acquire, present, render-wait and present-wait timings remain separate in benchmark_raw.",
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
