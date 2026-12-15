#!/usr/bin/env python3
"""Measure clean Release desktop builds and a real Slang-only incremental rebuild.

All exported sources, build trees, logs, and the JSON report live under build/.
The tool reads immutable Git revisions with `git archive`; it never checks out or
edits the active worktree.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import platform
import re
import shlex
import shutil
import subprocess
import sys
import time
import uuid
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path
from typing import Any


JOBS = 5
SHADER_RELATIVE_PATH = Path("shaders/render3d/scene.slang")
SHADER_PROBE = b"// Wyrm build metrics incremental probe\n"
PIN_CALL = re.compile(
    r"wyrm_unpack_pinned\(\s*([A-Za-z0-9_]+)\s+\"([^\"]+)\"\s+"
    r"\"[^\"]+\"\s+\"([0-9a-fA-F]{64})\"\s+\"([^\"]+)\"",
    re.DOTALL,
)
CACHE_ENTRY = re.compile(r"^([^/#][^=]*):[^=]*=(.*)$")


@dataclass(frozen=True)
class PinnedSource:
    name: str
    archive: str
    sha256: str
    source_root: str


def utc_now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="seconds").replace("+00:00", "Z")


def sha256_file(path: Path) -> str | None:
    try:
        digest = hashlib.sha256()
        with path.open("rb") as stream:
            for block in iter(lambda: stream.read(1024 * 1024), b""):
                digest.update(block)
        return digest.hexdigest()
    except (OSError, IsADirectoryError):
        return None


def run_text(command: list[str], *, timeout: int = 20) -> str | None:
    try:
        completed = subprocess.run(
            command,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            check=False,
            timeout=timeout,
        )
    except (OSError, subprocess.TimeoutExpired):
        return None
    if completed.returncode != 0:
        return None
    return completed.stdout.strip()


def parse_pinned_sources(*cmake_files: Path) -> list[PinnedSource]:
    text = "\n".join(path.read_text(encoding="utf-8") for path in cmake_files)
    pins = [
        PinnedSource(name=name, archive=archive, sha256=checksum.lower(), source_root=root)
        for name, archive, checksum, root in PIN_CALL.findall(text)
    ]
    if not pins:
        joined = ", ".join(str(path) for path in cmake_files)
        raise RuntimeError(f"no pinned source declarations found in {joined}")
    names = [pin.name for pin in pins]
    if len(set(names)) != len(names):
        raise RuntimeError("duplicate pinned source names in CMake declarations")
    return pins

def source_cache_record(pin: PinnedSource) -> dict[str, Any]:
    return {
        "name": pin.name,
        "version": pin.source_root.removeprefix("fastgltf-") if pin.name == "fastgltf" else pin.source_root,
        "source": "source-cache",
        "origin": f"local pinned archive {pin.archive}",
        "sha256": pin.sha256,
    }



def resolve_revision(repo: Path, revision: str) -> str:
    result = subprocess.run(
        ["git", "-C", str(repo), "rev-parse", "--verify", f"{revision}^{{commit}}"],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        check=False,
    )
    if result.returncode:
        raise RuntimeError(f"cannot resolve Git revision {revision!r}")
    return result.stdout.strip()


def export_snapshot(repo: Path, commit: str, stage_root: Path) -> Path:
    """Export a commit into stage_root/source without touching the active tree."""
    stage_root.mkdir(parents=True, exist_ok=True)
    archive_path = stage_root / "snapshot.tar"
    source_dir = stage_root / "source"
    if source_dir.exists():
        raise RuntimeError(f"refusing to reuse non-empty source snapshot: {source_dir}")
    with archive_path.open("wb") as archive:
        completed = subprocess.run(
            ["git", "-C", str(repo), "archive", "--format=tar", "--prefix=source/", commit],
            stdout=archive,
            stderr=subprocess.PIPE,
            check=False,
        )
    if completed.returncode:
        archive_path.unlink(missing_ok=True)
        raise RuntimeError(f"git archive failed for revision {commit[:12]}")
    source_dir.mkdir(parents=True)
    extracted = subprocess.run(
        ["tar", "--no-same-owner", "--no-same-permissions", "-xf", str(archive_path), "-C", str(stage_root)],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        check=False,
    )
    archive_path.unlink(missing_ok=True)
    if extracted.returncode:
        shutil.rmtree(source_dir, ignore_errors=True)
        raise RuntimeError("could not extract Git source snapshot")
    return source_dir


def find_cached_archive(search_root: Path, pin: PinnedSource, *, optional: bool = False) -> Path | None:
    if not search_root.is_dir():
        raise RuntimeError("local pinned source cache is not a directory")
    candidates = [search_root / pin.archive]
    try:
        candidates.extend(path for path in search_root.rglob(pin.archive) if path not in candidates)
    except OSError:
        pass
    mismatches: list[str] = []
    for candidate in candidates:
        if not candidate.is_file():
            continue
        digest = sha256_file(candidate)
        if digest == pin.sha256:
            return candidate.resolve()
        if digest:
            mismatches.append(digest)
    if mismatches:
        raise RuntimeError(f"pinned cache archive {pin.archive} failed SHA-256 verification")
    if optional:
        return None
    raise RuntimeError(f"pinned cache is missing required archive {pin.archive}")


def prepare_flat_cache(
    search_root: Path,
    destination: Path,
    pins: list[PinnedSource],
    optional_pins: tuple[PinnedSource, ...] = (),
) -> tuple[list[dict[str, Any]], dict[str, dict[str, Any]]]:
    destination.mkdir(parents=True, exist_ok=True)
    resolved: list[dict[str, Any]] = []
    optional_resolved: dict[str, dict[str, Any]] = {}
    for pin in pins:
        source_archive = find_cached_archive(search_root, pin)
        assert source_archive is not None
        (destination / pin.archive).symlink_to(source_archive)
        resolved.append(source_cache_record(pin))
    for pin in optional_pins:
        source_archive = find_cached_archive(search_root, pin, optional=True)
        if source_archive is None:
            continue
        (destination / pin.archive).symlink_to(source_archive)
        optional_resolved[pin.name] = source_cache_record(pin)
    return resolved, optional_resolved


def create_slang_wrapper(path: Path) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(
        "#!/bin/sh\n"
        "set -eu\n"
        "printf '%s\\n' \"$1\" >> \"$WYRM_METRICS_SLANG_LOG\"\n"
        "exec \"$WYRM_METRICS_SLANG_REAL\" \"$@\"\n",
        encoding="utf-8",
    )
    path.chmod(0o755)
    return path


def patch_shader_once(shader: Path) -> tuple[str, str]:
    before = sha256_file(shader)
    if before is None:
        raise RuntimeError(f"Slang source not found: {shader}")
    original = shader.read_bytes()
    if SHADER_PROBE.strip() in original:
        raise RuntimeError("metrics probe already exists in exported shader snapshot")
    separator = b"" if not original or original.endswith(b"\n") else b"\n"
    shader.write_bytes(original + separator + SHADER_PROBE)
    after = sha256_file(shader)
    if after is None or after == before:
        raise RuntimeError("Slang source edit did not change the exported source")
    return before, after


def read_slang_log(path: Path) -> list[str]:
    try:
        return [line.strip() for line in path.read_text(encoding="utf-8").splitlines() if line.strip()]
    except OSError:
        return []


def proc_tree_rss_bytes(root_pid: int) -> int | None:
    """Return summed resident bytes of a process and its descendants on Linux."""
    proc = Path("/proc")
    if not (proc / "self" / "stat").exists():
        return None
    parents: dict[int, int] = {}
    rss_pages: dict[int, int] = {}
    try:
        for entry in proc.iterdir():
            if not entry.name.isdigit():
                continue
            try:
                fields = (entry / "stat").read_text(encoding="ascii").rsplit(")", 1)[1].split()
                pid = int(entry.name)
                parents[pid] = int(fields[1])  # fields[0] is state; fields[1] is PPID.
                rss_pages[pid] = max(0, int(fields[21]))
            except (OSError, IndexError, ValueError):
                continue
    except OSError:
        return None
    children: dict[int, list[int]] = {}
    for pid, parent in parents.items():
        children.setdefault(parent, []).append(pid)
    descendants = [root_pid]
    seen: set[int] = set()
    total_pages = 0
    while descendants:
        pid = descendants.pop()
        if pid in seen:
            continue
        seen.add(pid)
        total_pages += rss_pages.get(pid, 0)
        descendants.extend(children.get(pid, ()))
    return total_pages * os.sysconf("SC_PAGE_SIZE")


@dataclass
class CommandMeasurement:
    command: list[str]
    returncode: int
    wall_seconds: float
    peak_memory_bytes: int | None
    log_path: Path


def run_measured(command: list[str], env: dict[str, str], log_path: Path) -> CommandMeasurement:
    log_path.parent.mkdir(parents=True, exist_ok=True)
    peak: int | None = None
    start = time.perf_counter()
    with log_path.open("wb") as output:
        try:
            process = subprocess.Popen(command, stdout=output, stderr=subprocess.STDOUT, env=env)
        except OSError as error:
            output.write((f"could not start command: {error}\n").encode())
            return CommandMeasurement(command, 127, time.perf_counter() - start, None, log_path)
        while process.poll() is None:
            sample = proc_tree_rss_bytes(process.pid)
            if sample is not None:
                peak = sample if peak is None else max(peak, sample)
            time.sleep(0.02)
        returncode = process.wait()
        sample = proc_tree_rss_bytes(process.pid)
        if sample is not None:
            peak = sample if peak is None else max(peak, sample)
    return CommandMeasurement(command, returncode, time.perf_counter() - start, peak, log_path)


def tail_text(path: Path, limit: int = 35) -> str:
    try:
        return "\n".join(path.read_text(encoding="utf-8", errors="replace").splitlines()[-limit:])
    except OSError:
        return ""


def parse_cmake_cache(path: Path) -> dict[str, str]:
    values: dict[str, str] = {}
    try:
        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    except OSError:
        return values
    for line in lines:
        match = CACHE_ENTRY.match(line)
        if match:
            values[match.group(1)] = match.group(2)
    return values


def package_version(config_dir: str | None) -> tuple[str | None, Path | None]:
    if not config_dir:
        return None, None
    directory = Path(config_dir)
    try:
        candidates = sorted(directory.glob("*ConfigVersion.cmake"))
    except OSError:
        return None, None
    for candidate in candidates:
        try:
            text = candidate.read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        match = re.search(r"set\(\s*PACKAGE_VERSION\s+\"([^\"]+)\"", text, re.IGNORECASE)
        if match:
            return match.group(1), candidate
    return None, candidates[0] if candidates else None


def safe_origin(path: str | Path | None, repo: Path) -> str:
    if not path:
        return "not exposed by CMake"
    raw = str(path)
    if not Path(raw).expanduser().is_absolute():
        return raw
    try:
        resolved = Path(raw).expanduser().resolve()
    except OSError:
        resolved = Path(raw)
    repo_string = str(repo.resolve())
    home_string = str(Path.home().resolve())
    result = str(resolved)
    if result == repo_string or result.startswith(repo_string + os.sep):
        result = "$WORKSPACE" + result[len(repo_string) :]
    if result == home_string or result.startswith(home_string + os.sep):
        result = "$HOME" + result[len(home_string) :]
    return result


def tool_record(name: str, command: str, repo: Path, version_args: list[str]) -> dict[str, Any]:
    resolved = shutil.which(command)
    version = run_text([resolved, *version_args]) if resolved else None
    if version:
        version = version.splitlines()[0].strip()
    return {
        "name": name,
        "version": version,
        "source": "system",
        "origin": safe_origin(resolved, repo),
        "sha256": sha256_file(Path(resolved)) if resolved else None,
    }


def collect_system_dependencies(
    cache: dict[str, str],
    configure_log: Path,
    repo: Path,
    *,
    assets_enabled: bool = False,
    build_dir: Path | None = None,
    optional_asset_records: dict[str, dict[str, Any]] | None = None,
) -> list[dict[str, Any]]:
    output = tail_text(configure_log, 500)
    dependencies: list[dict[str, Any]] = []
    optional_asset_records = optional_asset_records or {}

    def add(name: str, version: str | None, origin: str | Path | None, artifact: Path | None = None) -> None:
        dependencies.append(
            {
                "name": name,
                "version": version,
                "source": "system",
                "origin": safe_origin(origin, repo),
                "sha256": sha256_file(artifact) if artifact else None,
            }
        )

    def add_package(name: str, directory_key: str) -> None:
        package_dir = cache.get(directory_key)
        version, version_file = package_version(package_dir)
        version = version or cache.get(f"{name}_VERSION") or cache.get(f"{name.upper()}_VERSION")
        config_file: Path | None = None
        if package_dir:
            config_candidates = sorted(Path(package_dir).glob("*Config.cmake"))
            config_file = config_candidates[0] if config_candidates else None
        artifact = version_file or config_file
        add(name, version, artifact or package_dir, artifact)

    vulkan_match = re.search(r"Found Vulkan:.*?found suitable version \"([^\"]+)\"", output, re.IGNORECASE | re.DOTALL)
    vulkan_lib = cache.get("Vulkan_LIBRARY")
    add("Vulkan", vulkan_match.group(1) if vulkan_match else None, vulkan_lib, Path(vulkan_lib) if vulkan_lib else None)
    add_package("glslang", "glslang_DIR")
    add_package("glm", "glm_DIR")

    glfw_dir = cache.get("glfw3_DIR") or cache.get("glfw_DIR")
    glfw_version, glfw_version_file = package_version(glfw_dir)
    if glfw_version is None:
        pkg_config = shutil.which("pkg-config")
        pkg_version = run_text([pkg_config, "--modversion", "glfw3"]) if pkg_config else None
        glfw_version = pkg_version.splitlines()[0] if pkg_version else cache.get("GLFW3_VERSION")
    glfw_origin = glfw_version_file or glfw_dir or cache.get("GLFW3_LIBRARY_DIRS") or "pkg-config glfw3"
    add("GLFW", glfw_version, glfw_origin, glfw_version_file)

    slang_real = shutil.which("slangc")
    slang_version = run_text([slang_real, "--version"]) if slang_real else None
    add(
        "Slang compiler",
        slang_version.splitlines()[0].strip() if slang_version else None,
        slang_real,
        Path(slang_real) if slang_real else None,
    )
    spirv_val = shutil.which("spirv-val")
    spirv_version = run_text([spirv_val, "--version"]) if spirv_val else None
    add(
        "SPIRV-Tools spirv-val",
        spirv_version.splitlines()[0].strip() if spirv_version else None,
        spirv_val,
        Path(spirv_val) if spirv_val else None,
    )

    if assets_enabled:
        fastgltf_dir = cache.get("fastgltf_DIR")
        if fastgltf_dir and Path(fastgltf_dir).is_dir():
            fastgltf_version, fastgltf_version_file = package_version(fastgltf_dir)
            if fastgltf_version is None:
                logged_version = re.search(r"Using exact fastgltf ([^\s]+) package", output)
                fastgltf_version = logged_version.group(1) if logged_version else cache.get("fastgltf_VERSION") or "1.0.2"
            config_candidates = sorted(Path(fastgltf_dir).glob("*Config.cmake"))
            artifact = fastgltf_version_file or (config_candidates[0] if config_candidates else None)
            add("fastgltf", fastgltf_version, artifact or fastgltf_dir, artifact)
        else:
            fastgltf_record = optional_asset_records.get("fastgltf")
            if fastgltf_record and build_dir:
                extracted_source = build_dir / "_deps" / f"fastgltf-{fastgltf_record['sha256']}" / f"fastgltf-{fastgltf_record['version']}"
                if extracted_source.is_dir():
                    dependencies.append(fastgltf_record)
                else:
                    logged_version = re.search(r"Using exact fastgltf ([^\s]+) package", output)
                    if logged_version:
                        add("fastgltf", logged_version.group(1), "CMake exact fastgltf package")
        add_package("simdjson", "simdjson_DIR")
        add_package("simdutf", "simdutf_DIR")
    return dependencies


def directory_bytes(directory: Path) -> int | None:
    if not directory.is_dir():
        return None
    total = 0
    try:
        for root, dirs, files in os.walk(directory, followlinks=False):
            dirs[:] = [name for name in dirs if not (Path(root) / name).is_symlink()]
            for name in files:
                path = Path(root) / name
                try:
                    total += path.lstat().st_size
                except OSError:
                    continue
    except OSError:
        return None
    return total

def add_unavailable_notes(record: dict[str, Any]) -> None:
    unavailable_metrics = {
        "cold_build_seconds": "clean configure and first Ninja build did not both complete successfully.",
        "shader_incremental_seconds": "the incremental Ninja build did not complete with the edited-source compiler invocation verified.",
        "peak_memory_bytes": "process-tree RSS could not be sampled (for example, /proc was unavailable or no command started).",
        "build_directory_bytes": "the isolated CMake binary directory was not created or could not be read.",
    }
    for field, reason in unavailable_metrics.items():
        if record.get(field) is None:
            record["notes"].append(f"{field}=null: {reason}")
    for dependency in record["dependencies"]:
        if dependency.get("version") is None:
            record["notes"].append(
                f"dependency {dependency.get('name')}: exact version was unavailable from resolved package metadata or tool output."
            )
        if dependency.get("sha256") is None:
            record["notes"].append(
                f"dependency {dependency.get('name')}: sha256/checksum unavailable; artifact SHA-256 could not be computed because no readable resolved artifact was exposed."
            )


def check_build_path(path: Path, build_root: Path, label: str) -> Path:
    resolved = path.resolve()
    base = build_root.resolve()
    if resolved != base and base not in resolved.parents:
        raise RuntimeError(f"{label} must be inside the repository build/ directory")
    return resolved


def make_run_environment(slang_log: Path, real_slangc: str) -> dict[str, str]:
    env = os.environ.copy()
    for key in ("DISPLAY", "WAYLAND_DISPLAY", "WAYLAND_SOCKET"):
        env.pop(key, None)
    env["WYRM_METRICS_SLANG_LOG"] = str(slang_log)
    env["WYRM_METRICS_SLANG_REAL"] = real_slangc
    return env


def clean_failure(log_path: Path, run_root: Path) -> str:
    try:
        log_label = str(log_path.resolve().relative_to(run_root.resolve()))
    except ValueError:
        log_label = "command log"
    return f"command failed; inspect {log_label}"


def run_one_stage(
    *,
    repo: Path,
    stage_id: str,
    revision_arg: str,
    cache_search_root: Path,
    runs_root: Path,
    plan_only: bool,
    assets_enabled: bool = False,
) -> tuple[dict[str, Any], bool]:
    started_utc = utc_now()
    record: dict[str, Any] = {
        "id": stage_id,
        "stage": stage_id,
        "status": "not_run",
        "preset": "desktop-release",
        "configure_command": "",
        "build_command": "",
        "started_utc": started_utc,
        "finished_utc": started_utc,
        "cold_build_seconds": None,
        "shader_incremental_seconds": None,
        "peak_memory_bytes": None,
        "build_directory_bytes": None,
        "build_directory": "",
        "dependencies": [],
        "notes": [],
    }
    ok = False
    peak_samples: list[int] = []
    try:
        commit = resolve_revision(repo, revision_arg)
        run_root = runs_root / stage_id
        run_root.mkdir(parents=True, exist_ok=False)
        source = export_snapshot(repo, commit, run_root)
        build_dir = run_root / "build"
        record["build_directory"] = str(build_dir)
        pins = parse_pinned_sources(source / "cmake" / "WyrmPinnedSources.cmake")
        optional_asset_pins: tuple[PinnedSource, ...] = ()
        if assets_enabled:
            root_cmake = (source / "CMakeLists.txt").read_text(encoding="utf-8")
            if not re.search(r"option\s*\(\s*WYRM_BUILD_ASSETS\b", root_cmake):
                raise RuntimeError("this Git revision does not declare WYRM_BUILD_ASSETS")
            optional_asset_pins = tuple(parse_pinned_sources(source / "cmake" / "WyrmFastgltf.cmake"))
            if not any(pin.name == "fastgltf" for pin in optional_asset_pins):
                raise RuntimeError("assets-enabled source has no pinned fastgltf fallback")
        cache_dir = run_root / "source-cache"
        cache_dependencies, optional_asset_records = prepare_flat_cache(
            cache_search_root, cache_dir, pins, optional_asset_pins
        )
        record["dependencies"] = cache_dependencies
        if assets_enabled and "fastgltf" not in optional_asset_records:
            record["notes"].append(
                "fastgltf pinned source archive is absent from the supplied cache; C may configure only if exact fastgltf 1.0.2 is installed."
            )
        real_slangc = shutil.which("slangc")
        if not real_slangc:
            raise RuntimeError("slangc was not found on PATH")
        tooling_dir = run_root / "tooling"
        wrapper = create_slang_wrapper(tooling_dir / "slangc-wrapper")
        log_dir = run_root / "logs"
        slang_log = log_dir / "slangc-invocations.txt"
        env = make_run_environment(slang_log, real_slangc)
        build_dir.mkdir()
        cmake = shutil.which("cmake")
        ninja = shutil.which("ninja")
        if not cmake or not ninja:
            raise RuntimeError("both cmake and ninja must be available on PATH")
        configure = [
            cmake,
            "-S",
            str(source),
            "-B",
            str(build_dir),
            "-G",
            "Ninja",
            f"-DCMAKE_MAKE_PROGRAM={ninja}",
            "-DCMAKE_BUILD_TYPE=Release",
            "-DBUILD_TESTING=OFF",
            "-DWYRM_BUILD_HEADLESS=OFF",
            "-DWYRM_BUILD_2D=OFF",
            "-DWYRM_BUILD_3D=OFF",
            "-DWYRM_BUILD_MIXED=OFF",
            "-DWYRM_BUILD_DESKTOP=ON",
            "-DWYRM_ENABLE_VALIDATION=OFF",
            f"-DWYRM_SOURCE_CACHE_DIR={cache_dir}",
            f"-DWYRM_SLANGC_EXECUTABLE={wrapper}",
        ]
        root_cmake = (source / "CMakeLists.txt").read_text(encoding="utf-8")
        asset_option_declared = bool(re.search(r"option\s*\(\s*WYRM_BUILD_ASSETS\b", root_cmake))
        if asset_option_declared:
            configure.append(f"-DWYRM_BUILD_ASSETS={'ON' if assets_enabled else 'OFF'}")
        asset_switch = f"WYRM_BUILD_ASSETS={'ON' if assets_enabled else 'OFF'}" if asset_option_declared else "WYRM_BUILD_ASSETS=unsupported"
        cold_build = [ninja, "-C", str(build_dir), f"-j{JOBS}"]
        incremental_build = [ninja, "-C", str(build_dir), f"-j{JOBS}", "-v"]
        record["configure_command"] = shlex.join(configure)
        record["build_command"] = shlex.join(cold_build)
        record["notes"].extend(
            [
                f"git_revision={commit}",
                f"Release desktop profile: BUILD_TESTING=OFF, validation=OFF, generator=Ninja, parallelism=5, {asset_switch}.",
                "cold_build_seconds is wall time for the fresh CMake configure plus the first complete Ninja build; source export is excluded.",
                "shader_incremental_seconds is wall time for the Ninja rebuild after appending one Slang comment in this exported snapshot only.",
                "peak_memory_bytes is the largest sampled summed RSS of each command process tree across configure, cold build, and incremental build; null means /proc RSS was unavailable.",
                "build_directory_bytes is the sum of file and symlink-entry sizes inside the isolated CMake binary directory after the incremental build.",
                f"incremental_build_command={shlex.join(incremental_build)}",
            ]
        )
        if assets_enabled:
            record["notes"].append("asset-enabled CMake build does not invoke Blender; no Blender executable or conversion step is configured.")
            record["notes"].append(
                "fastgltf is resolved by an exact 1.0.2 package constraint or exact pinned source; simdjson/simdutf versions come from resolved package metadata."
            )

        if plan_only:
            shader = source / SHADER_RELATIVE_PATH
            before, after = patch_shader_once(shader)
            record["notes"].append(f"plan-only shader probe hashes: {before} -> {after}")
            print(f"[{stage_id}] revision {commit}")
            print(f"  configure: {record['configure_command']}")
            print(f"  cold build: {record['build_command']}")
            print(f"  incremental build: {shlex.join(incremental_build)}")
            print(f"  isolated source edit: {shader.relative_to(run_root)}")
            ok = True
            return record, ok

        configure_log = log_dir / "configure.log"
        cold_start = time.perf_counter()
        configured = run_measured(configure, env, configure_log)
        if configured.peak_memory_bytes is not None:
            peak_samples.append(configured.peak_memory_bytes)
        if configured.returncode:
            record["notes"].append(f"configure failed with exit status {configured.returncode}; {clean_failure(configure_log, run_root)}")
            print(f"[{stage_id}] CMake configure failed. Last output:\n{tail_text(configure_log)}", file=sys.stderr)
            return record, False
        record["dependencies"].extend(
            collect_system_dependencies(
                parse_cmake_cache(build_dir / "CMakeCache.txt"),
                configure_log,
                repo,
                assets_enabled=assets_enabled,
                build_dir=build_dir,
                optional_asset_records=optional_asset_records,
            )
        )

        cold_log = log_dir / "cold-build.log"
        cold = run_measured(cold_build, env, cold_log)
        if cold.peak_memory_bytes is not None:
            peak_samples.append(cold.peak_memory_bytes)
        if cold.returncode:
            record["notes"].append(f"cold Ninja build failed with exit status {cold.returncode}; {clean_failure(cold_log, run_root)}")
            print(f"[{stage_id}] cold Ninja build failed. Last output:\n{tail_text(cold_log)}", file=sys.stderr)
            return record, False
        record["cold_build_seconds"] = time.perf_counter() - cold_start
        cold_invocations = read_slang_log(slang_log)
        record["notes"].append(f"cold_slangc_invocations={len(cold_invocations)}")
        if not cold_invocations:
            record["notes"].append("cold build completed without an observed Slang compiler invocation")
            return record, False

        shader = source / SHADER_RELATIVE_PATH
        before, after = patch_shader_once(shader)
        slang_log.write_text("", encoding="utf-8")
        inc_log = log_dir / "shader-incremental-build.log"
        incremental = run_measured(incremental_build, env, inc_log)
        if incremental.peak_memory_bytes is not None:
            peak_samples.append(incremental.peak_memory_bytes)
        inc_invocations = read_slang_log(slang_log)
        record["notes"].append(
            f"incremental_shader_edit={SHADER_RELATIVE_PATH.as_posix()} appended one Slang line comment; sha256 {before} -> {after}"
        )
        record["notes"].append(f"incremental_slangc_invocations={len(inc_invocations)}")
        if incremental.returncode:
            record["notes"].append(
                f"incremental Ninja build failed with exit status {incremental.returncode}; {clean_failure(inc_log, run_root)}"
            )
            print(f"[{stage_id}] incremental Ninja build failed. Last output:\n{tail_text(inc_log)}", file=sys.stderr)
            return record, False
        if not inc_invocations or not any(str(shader) == invocation for invocation in inc_invocations):
            record["notes"].append("incremental build did not invoke the wrapped Slang compiler for the edited scene.slang source")
            print(f"[{stage_id}] incremental shader compiler invocation was not observed", file=sys.stderr)
            return record, False
        record["shader_incremental_seconds"] = incremental.wall_seconds
        record["notes"].append("verified: wrapped slangc actually executed for the edited scene.slang source during Ninja rebuild")
        ok = True
        return record, ok
    except Exception as error:  # preserve a usable evidence record and continue to the other revision
        message = str(error).replace("\n", " ")
        record["notes"].append(f"stage setup or measurement failed: {message}")
        print(f"[{stage_id}] {message}", file=sys.stderr)
        return record, False
    finally:
        if peak_samples:
            record["peak_memory_bytes"] = max(peak_samples)
        try:
            run_root  # noqa: F821 - assigned after resolving the requested revision
            record["build_directory_bytes"] = directory_bytes(run_root / "build")
        except (NameError, OSError):
            pass
        record["status"] = "not_run" if plan_only and ok else ("passed" if not plan_only and ok else "failed")
        add_unavailable_notes(record)
        record["finished_utc"] = utc_now()


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Measure clean Release/Ninja desktop builds and a Slang incremental edit in isolated Git-exported snapshots."
    )
    parser.add_argument("--baseline", required=True, help="Git commit/ref for stage A")
    parser.add_argument("--current", required=True, help="Git commit/ref for stage B")
    parser.add_argument(
        "--with-assets",
        action="store_true",
        help="add stage C at the current revision with WYRM_BUILD_ASSETS=ON (stage B remains explicitly OFF)",
    )
    parser.add_argument(
        "--source-cache",
        type=Path,
        help="local pinned archive cache (flat or recursive); defaults to WYRM_SOURCE_CACHE_DIR or build/",
    )
    parser.add_argument(
        "--output",
        type=Path,
        help="JSON evidence output (default: build/evidence/build_metrics.json)",
    )
    parser.add_argument(
        "--runs-dir",
        type=Path,
        help="isolated source/build snapshots root (default: build/evidence/metrics-runs)",
    )
    parser.add_argument(
        "--plan-only",
        action="store_true",
        help="export and edit small source snapshots, print commands, but do not configure or build",
    )
    args = parser.parse_args()

    repo = Path(__file__).resolve().parents[1]
    git_root = subprocess.run(
        ["git", "-C", str(repo), "rev-parse", "--show-toplevel"],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        check=False,
    )
    if git_root.returncode or Path(git_root.stdout.strip()).resolve() != repo:
        print("build_metrics.py must be run from within the Wyrm Git working tree", file=sys.stderr)
        return 2
    build_root = (repo / "build").resolve()
    build_root.mkdir(parents=True, exist_ok=True)

    runs_arg = args.runs_dir or Path("build/evidence/metrics-runs")
    runs_root = check_build_path(runs_arg if runs_arg.is_absolute() else repo / runs_arg, build_root, "--runs-dir")
    runs_root.mkdir(parents=True, exist_ok=True)
    output_arg = args.output or Path("build/evidence/build_metrics.json")
    output_path = check_build_path(output_arg if output_arg.is_absolute() else repo / output_arg, build_root, "--output")

    if args.source_cache:
        cache_search_root = args.source_cache if args.source_cache.is_absolute() else repo / args.source_cache
    elif os.environ.get("WYRM_SOURCE_CACHE_DIR"):
        cache_search_root = Path(os.environ["WYRM_SOURCE_CACHE_DIR"])
    else:
        cache_search_root = build_root
    cache_search_root = cache_search_root.expanduser().resolve()

    tools_missing = [name for name in ("git", "tar", "cmake", "ninja", "slangc") if not shutil.which(name)]
    if tools_missing:
        print(f"required tools not found on PATH: {', '.join(tools_missing)}", file=sys.stderr)
        return 2

    try:
        baseline_commit = resolve_revision(repo, args.baseline)
        current_commit = resolve_revision(repo, args.current)
    except RuntimeError as error:
        print(str(error), file=sys.stderr)
        return 2

    invocation_root = runs_root / (datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%SZ") + "-" + uuid.uuid4().hex[:8])
    invocation_root.mkdir(parents=True, exist_ok=False)
    results: list[dict[str, Any]] = []
    all_ok = True
    stages = [("A", baseline_commit, False), ("B", current_commit, False)]
    if args.with_assets:
        stages.append(("C", current_commit, True))
    for stage, revision, assets_enabled in stages:
        record, stage_ok = run_one_stage(
            repo=repo,
            stage_id=stage,
            revision_arg=revision,
            cache_search_root=cache_search_root,
            runs_root=invocation_root,
            plan_only=args.plan_only,
            assets_enabled=assets_enabled,
        )
        results.append(record)
        all_ok = all_ok and stage_ok

    status_summary = ", ".join(f"{item['id']}={item['status']}" for item in results)
    if args.plan_only:
        if all_ok:
            print(f"Plan prepared; stage statuses: {status_summary}. Builds were not run; no metrics JSON was written.")
        else:
            print(f"Plan preparation failed; stage statuses: {status_summary}. See stage notes.", file=sys.stderr)
        return 0 if all_ok else 1

    environment = {
        "platform": platform.platform(),
        "architecture": platform.machine(),
        "cpu_count": os.cpu_count(),
        "cmake_version": run_text([shutil.which("cmake") or "cmake", "--version"]),
        "ninja_version": run_text([shutil.which("ninja") or "ninja", "--version"]),
        "python_version": platform.python_version(),
        "configuration": "Release desktop; Ninja -j5; source cache SHA-256 verified",
        "display_environment": "DISPLAY, WAYLAND_DISPLAY, and WAYLAND_SOCKET unset for build commands",
    }
    output_path.parent.mkdir(parents=True, exist_ok=True)
    temporary_output = output_path.with_suffix(output_path.suffix + ".tmp")
    temporary_output.write_text(
        json.dumps({"schema_version": 1, "builds": results, "environment": environment}, indent=2) + "\n",
        encoding="utf-8",
    )
    temporary_output.replace(output_path)
    print(f"Wrote build evidence: {output_path}")
    print(f"Stage statuses: {status_summary}")
    if not all_ok:
        print("One or more build stages failed; see row status and notes.", file=sys.stderr)
    return 0 if all_ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
