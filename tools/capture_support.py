#!/usr/bin/env python3
"""Shared safety and evidence helpers for capture.py (standard library only)."""
from __future__ import annotations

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
from typing import Any, Iterable

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
BASELINE_COMMIT = "c19a934cc6a206b9f3f67ab9df1a6753e5634756"


def utc_now() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="seconds").replace("+00:00", "Z")


def canonical_json(value: Any) -> bytes:
    return json.dumps(value, sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode("utf-8")


def sha256_bytes(value: bytes) -> str:
    return hashlib.sha256(value).hexdigest()


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def sha256_tree(root: Path) -> tuple[str, list[dict[str, Any]]]:
    if not root.is_dir():
        raise ValueError(f"asset directory does not exist: {root}")
    entries: list[dict[str, Any]] = []
    for path in sorted(root.rglob("*")):
        if path.is_symlink():
            raise ValueError(f"asset directory contains a symlink (not reproducible): {path}")
        if path.is_file():
            entries.append({"path": path.relative_to(root).as_posix(), "size": path.stat().st_size, "sha256": sha256_file(path)})
    if not entries:
        raise ValueError(f"asset directory contains no files: {root}")
    return sha256_bytes(canonical_json(entries)), entries


def atomic_json(path: Path, value: Any) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_name(path.name + f".tmp-{os.getpid()}")
    tmp.write_bytes(json.dumps(value, indent=2, sort_keys=True, ensure_ascii=False).encode("utf-8") + b"\n")
    os.replace(tmp, path)


def ensure_within(path: Path, parent: Path, what: str) -> Path:
    resolved = path.resolve()
    base = parent.resolve()
    try:
        resolved.relative_to(base)
    except ValueError as exc:
        raise ValueError(f"{what} must be inside {base}: {resolved}") from exc
    return resolved


def clean_child_environment() -> dict[str, str]:
    env = os.environ.copy()
    # Captures are always headless/offscreen; do not borrow the user's desktop session.
    for key in ("DISPLAY", "WAYLAND_DISPLAY", "WAYLAND_SOCKET", "XDG_RUNTIME_DIR"):
        env.pop(key, None)
    env["WYRM_SOURCE_CACHE_DIR"] = "/var/cache/distfiles"
    env["VK_DRIVER_FILES"] = "/usr/share/vulkan/icd.d/radeon_icd.x86_64.json"
    return env


def run_logged(argv: list[str], log_path: Path, *, cwd: Path = ROOT, env: dict[str, str] | None = None,
               timeout: int = 180) -> dict[str, Any]:
    log_path.parent.mkdir(parents=True, exist_ok=True)
    started = utc_now()
    begin = time.monotonic()
    try:
        proc = subprocess.run(argv, cwd=cwd, env=env if env is not None else clean_child_environment(),
                              capture_output=True, text=True, errors="replace", timeout=timeout, check=False)
        rc, stdout, stderr = proc.returncode, proc.stdout, proc.stderr
        failure = None
    except subprocess.TimeoutExpired as exc:
        rc = 124
        stdout = _decode_output(exc.stdout)
        stderr = _decode_output(exc.stderr) + f"\nTimed out after {timeout}s.\n"
        failure = f"command timed out after {timeout}s"
    except OSError as exc:
        rc, stdout, stderr = 127, "", f"{type(exc).__name__}: {exc}\n"
        failure = str(exc)
    ended = utc_now()
    elapsed = round(time.monotonic() - begin, 6)
    header = {
        "argv": argv,
        "cwd": str(cwd),
        "started_utc": started,
        "finished_utc": ended,
        "duration_seconds": elapsed,
        "exit_code": rc,
    }
    if failure:
        header["failure"] = failure
    log_path.write_text(json.dumps(header, ensure_ascii=False, indent=2) + "\n\n--- stdout ---\n" + stdout + "\n--- stderr ---\n" + stderr,
                        encoding="utf-8")
    return {**header, "log": str(log_path), "failure": failure}


def _decode_output(value: str | bytes | None) -> str:
    if value is None:
        return ""
    if isinstance(value, bytes):
        return value.decode("utf-8", errors="replace")
    return value


def git_info() -> dict[str, Any]:
    def git(*args: str) -> str:
        proc = subprocess.run(["git", "-C", str(ROOT), *args], capture_output=True, text=True, check=False)
        if proc.returncode:
            raise RuntimeError(f"git {' '.join(args)} failed: {proc.stderr.strip()}")
        return proc.stdout

    commit = git("rev-parse", "HEAD").strip()
    status = git("status", "--porcelain=v1", "--untracked-files=all").splitlines()
    diff = git("diff", "--binary", "HEAD")
    untracked: list[dict[str, str]] = []
    for row in status:
        if row.startswith("?? "):
            relative = row[3:]
            candidate = ROOT / relative
            if candidate.is_file() and not candidate.is_symlink():
                untracked.append({"path": relative, "sha256": sha256_file(candidate)})
            else:
                untracked.append({"path": relative, "sha256": "unreadable-or-nonfile"})
    diff_id = sha256_bytes(canonical_json({"diff_head_sha256": sha256_bytes(diff.encode("utf-8")),
                                           "status": status, "untracked": untracked}))
    return {"commit": commit, "worktree_status": status, "worktree_diff_sha256": diff_id}


def git_commit_exists(commit: str) -> str:
    proc = subprocess.run(["git", "-C", str(ROOT), "rev-parse", "--verify", f"{commit}^{{commit}}"],
                          capture_output=True, text=True, check=False)
    if proc.returncode:
        raise ValueError(f"baseline commit is not present in this repository: {commit}")
    return proc.stdout.strip()


def command_version(command: str, args: Iterable[str] = ("--version",), timeout: int = 8) -> dict[str, Any]:
    executable = shutil.which(command)
    if executable is None:
        return {"path": None, "version": None}
    try:
        proc = subprocess.run([executable, *args], capture_output=True, text=True, errors="replace",
                              env=clean_child_environment(), timeout=timeout, check=False)
        text = (proc.stdout + proc.stderr).strip()
        return {"path": executable, "version": text.splitlines()[:8], "exit_code": proc.returncode}
    except (OSError, subprocess.TimeoutExpired) as exc:
        return {"path": executable, "version": None, "error": str(exc)}


def equipment_info() -> dict[str, Any]:
    drm: list[dict[str, str]] = []
    drm_root = Path("/sys/class/drm")
    if drm_root.exists():
        for card in sorted(drm_root.glob("card[0-9]*")):
            if card.name.find("-") >= 0:
                continue
            device = card / "device"
            item: dict[str, str] = {"card": card.name}
            for key in ("vendor", "device", "revision"):
                try:
                    item[key] = (device / key).read_text(encoding="utf-8").strip()
                except OSError:
                    pass
            try:
                item["driver"] = os.path.basename(os.path.realpath(device / "driver"))
            except OSError:
                pass
            drm.append(item)
    return {"system": platform.platform(), "uname": platform.uname()._asdict(), "machine": platform.machine(),
            "python": {"executable": sys.executable, "version": sys.version.splitlines()[0]}, "drm_devices": drm,
            "toolchain": {name: command_version(name) for name in ("uv", "cmake", "ninja", "c++", "glslangValidator", "slangc", "spirv-val", "vulkaninfo", "blender")}}


def png_dimensions(path: Path) -> tuple[int, int]:
    with path.open("rb") as stream:
        header = stream.read(24)
    if len(header) < 24 or header[:8] != b"\x89PNG\r\n\x1a\n" or header[12:16] != b"IHDR":
        raise ValueError(f"not a valid PNG with IHDR header: {path}")
    width = int.from_bytes(header[16:20], "big")
    height = int.from_bytes(header[20:24], "big")
    if width <= 0 or height <= 0:
        raise ValueError(f"PNG has invalid dimensions: {path}")
    return width, height


def shader_hashes(build_dir: Path, *, require_manifest: bool = False) -> dict[str, str]:
    shader_dir = build_dir / "shaders"
    if shader_dir.is_symlink():
        raise ValueError(f"shader output directory must not be a symlink: {shader_dir}")
    manifest = shader_dir / "compiled-shaders.json"
    if manifest.is_symlink():
        raise ValueError(f"compiled shader artifact list must not be a symlink: {manifest}")
    if manifest.is_file():
        try:
            listed = json.loads(manifest.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError) as exc:
            raise ValueError(f"invalid compiled shader artifact list {manifest}: {exc}") from exc
        if not isinstance(listed, list) or not listed or any(not isinstance(item, str) or not item for item in listed):
            raise ValueError(f"compiled shader artifact list must be a non-empty string array: {manifest}")
        if len(set(listed)) != len(listed):
            raise ValueError(f"compiled shader artifact list contains duplicates: {manifest}")
        result: dict[str, str] = {}
        root = build_dir.resolve()
        for item in listed:
            relative = Path(item)
            if relative.as_posix() != item:
                raise ValueError(f"compiled shader artifact path is not canonical: {item!r}")
            if relative.is_absolute() or ".." in relative.parts or relative.suffix != ".spv":
                raise ValueError(f"invalid compiled shader artifact path: {item!r}")
            path = build_dir / relative
            component = build_dir
            for part in relative.parts:
                component /= part
                if component.is_symlink():
                    raise ValueError(f"compiled shader artifact path contains a symlink: {item!r}")
            if not path.is_file():
                raise ValueError(f"compiled shader artifact listed by CMake is missing: {path}")
            try:
                resolved = path.resolve(strict=True)
                resolved.relative_to(root)
            except (OSError, ValueError) as exc:
                raise ValueError(f"compiled shader artifact escapes the build directory: {path}") from exc
            result[relative.as_posix()] = sha256_file(path)
        return dict(sorted(result.items()))
    if require_manifest:
        raise ValueError(f"compiled shader artifact list is missing: {manifest}")
    if not shader_dir.is_dir():
        return {}
    return {path.relative_to(build_dir).as_posix(): sha256_file(path)
            for path in sorted(shader_dir.rglob("*.spv")) if path.is_file()}


def parse_cmake_cache(build_dir: Path) -> dict[str, str]:
    cache = build_dir / "CMakeCache.txt"
    if not cache.is_file():
        return {}
    result: dict[str, str] = {}
    for line in cache.read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith("//") or line.startswith("#") or ":" not in line or "=" not in line:
            continue
        key, value = line.split("=", 1)
        name, _, kind = key.partition(":")
        if name in {"CMAKE_BUILD_TYPE", "CMAKE_CXX_COMPILER", "CMAKE_CXX_COMPILER_ID", "CMAKE_CXX_COMPILER_VERSION",
                    "CMAKE_MAKE_PROGRAM", "WYRM_BUILD_3D", "WYRM_BUILD_MIXED", "WYRM_BUILD_DESKTOP",
                    "WYRM_BUILD_ASSETS", "WYRM_ENABLE_VALIDATION", "BUILD_TESTING", "WYRM_SOURCE_CACHE_DIR"}:
            result[name] = value
    return result
