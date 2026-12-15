#!/usr/bin/env python3
"""Shared safety and evidence helpers for capture.py (standard library only)."""
from __future__ import annotations

import hashlib
import json
import struct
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
def inspect_glb(path: Path) -> dict[str, Any]:
    """Read actual glTF 2.0 container/content statistics without trusting a sidecar."""
    try:
        data = path.read_bytes()
    except OSError as exc:
        raise ValueError(f"cannot read GLB {path}: {exc}") from exc
    if len(data) < 20 or data[:4] != b"glTF":
        raise ValueError(f"not a GLB 2.0 binary: {path}")
    magic, version, total_length = struct.unpack_from("<4sII", data, 0)
    if magic != b"glTF" or version != 2 or total_length != len(data):
        raise ValueError(f"invalid GLB header/version/length: {path}")
    chunks: list[tuple[int, int, int]] = []
    offset = 12
    while offset < total_length:
        if offset + 8 > total_length:
            raise ValueError(f"truncated GLB chunk header: {path}")
        length, kind = struct.unpack_from("<II", data, offset)
        start, end = offset + 8, offset + 8 + length
        if length % 4 or end > total_length:
            raise ValueError(f"invalid GLB chunk bounds: {path}")
        chunks.append((kind, start, end))
        offset = end
    if offset != total_length or not chunks or chunks[0][0] != 0x4E4F534A:
        raise ValueError(f"GLB must begin with one JSON chunk: {path}")
    if sum(kind == 0x4E4F534A for kind, _, _ in chunks) != 1:
        raise ValueError(f"GLB must contain exactly one JSON chunk: {path}")
    json_chunk = data[chunks[0][1]:chunks[0][2]].rstrip(b" \t\r\n\0")
    try:
        document = json.loads(json_chunk)
    except (UnicodeDecodeError, json.JSONDecodeError) as exc:
        raise ValueError(f"invalid glTF JSON in {path}: {exc}") from exc
    if not isinstance(document, dict):
        raise ValueError(f"GLB JSON root must be an object: {path}")
    asset = document.get("asset")
    if not isinstance(asset, dict) or asset.get("version") != "2.0":
        raise ValueError(f"GLB asset.version must be 2.0: {path}")
    used = document.get("extensionsUsed", [])
    required = document.get("extensionsRequired", [])
    if (not isinstance(used, list) or any(not isinstance(item, str) for item in used) or
            not isinstance(required, list) or any(not isinstance(item, str) for item in required) or
            set(used) - {"KHR_materials_emissive_strength"}):
        raise ValueError(f"GLB uses an unsupported required/optional extension: {path}")
    if set(required) - set(used):
        raise ValueError(f"GLB extensionsRequired is not a subset of extensionsUsed: {path}")
    buffers = document.get("buffers")
    if not isinstance(buffers, list) or len(buffers) != 1 or not isinstance(buffers[0], dict) or "uri" in buffers[0]:
        raise ValueError(f"GLB must have one embedded buffer and no external URI: {path}")
    declared_length = buffers[0].get("byteLength")
    if isinstance(declared_length, bool) or not isinstance(declared_length, int) or declared_length <= 0:
        raise ValueError(f"GLB buffer byteLength is invalid: {path}")
    bin_chunks = [(start, end) for kind, start, end in chunks if kind == 0x004E4942]
    if len(bin_chunks) != 1:
        raise ValueError(f"GLB must contain exactly one BIN chunk: {path}")
    binary = data[bin_chunks[0][0]:bin_chunks[0][1]]
    if len(binary) < declared_length or len(binary) - declared_length > 3:
        raise ValueError(f"GLB BIN chunk length does not match its buffer declaration: {path}")

    buffer_views = document.get("bufferViews", [])
    accessors = document.get("accessors", [])
    if not isinstance(buffer_views, list) or not isinstance(accessors, list):
        raise ValueError(f"GLB bufferViews/accessors must be arrays: {path}")
    for index, view in enumerate(buffer_views):
        if not isinstance(view, dict):
            raise ValueError(f"GLB bufferView {index} must be an object: {path}")
        buffer_index = view.get("buffer", 0)
        if isinstance(buffer_index, bool) or not isinstance(buffer_index, int) or buffer_index != 0:
            raise ValueError(f"GLB bufferView {index} must reference embedded buffer zero: {path}")
        start, length = view.get("byteOffset", 0), view.get("byteLength")
        if (isinstance(start, bool) or not isinstance(start, int) or isinstance(length, bool) or
                not isinstance(length, int) or start < 0 or length <= 0 or start + length > declared_length):
            raise ValueError(f"GLB bufferView {index} is outside the embedded buffer: {path}")
    for index, accessor in enumerate(accessors):
        if not isinstance(accessor, dict) or isinstance(accessor.get("count"), bool) or not isinstance(accessor.get("count"), int) or accessor["count"] <= 0:
            raise ValueError(f"GLB accessor {index} has an invalid count: {path}")
        view_index = accessor.get("bufferView")
        if view_index is not None and (isinstance(view_index, bool) or not isinstance(view_index, int) or not 0 <= view_index < len(buffer_views)):
            raise ValueError(f"GLB accessor {index} has an invalid bufferView: {path}")
    meshes = document.get("meshes", [])
    nodes = document.get("nodes", [])
    materials = document.get("materials", [])
    if not all(isinstance(value, list) for value in (meshes, nodes, materials)):
        raise ValueError(f"GLB nodes/meshes/materials must be arrays: {path}")
    for index, node in enumerate(nodes):
        if not isinstance(node, dict):
            raise ValueError(f"GLB node {index} must be an object: {path}")
        mesh_index = node.get("mesh")
        if mesh_index is not None and (isinstance(mesh_index, bool) or not isinstance(mesh_index, int) or not 0 <= mesh_index < len(meshes)):
            raise ValueError(f"GLB node {index} references an invalid mesh: {path}")
        children = node.get("children", [])
        if not isinstance(children, list) or any(isinstance(child, bool) or not isinstance(child, int) or not 0 <= child < len(nodes) for child in children):
            raise ValueError(f"GLB node {index} has an invalid child reference: {path}")
    mesh_counts: list[tuple[int, int]] = []
    for mesh_index, mesh in enumerate(meshes):
        parts = mesh.get("primitives") if isinstance(mesh, dict) else None
        if not isinstance(parts, list) or not parts:
            raise ValueError(f"GLB mesh {mesh_index} has no primitives: {path}")
        mesh_primitives = mesh_triangles = 0
        for part in parts:
            if not isinstance(part, dict) or part.get("mode", 4) != 4:
                raise ValueError(f"GLB mesh {mesh_index} must contain triangle primitives: {path}")
            attributes = part.get("attributes")
            if not isinstance(attributes, dict) or not {"POSITION", "NORMAL", "TEXCOORD_0", "TANGENT"} <= attributes.keys():
                raise ValueError(f"GLB mesh {mesh_index} has incomplete vertex attributes: {path}")
            for attribute, accessor_index in attributes.items():
                if (not isinstance(attribute, str) or isinstance(accessor_index, bool) or
                        not isinstance(accessor_index, int) or not 0 <= accessor_index < len(accessors)):
                    raise ValueError(f"GLB mesh {mesh_index} has an invalid attribute accessor: {path}")
            position_count = accessors[attributes["POSITION"]]["count"]
            if any(accessors[index]["count"] != position_count for index in attributes.values()):
                raise ValueError(f"GLB mesh {mesh_index} vertex attribute counts disagree: {path}")
            material_index = part.get("material")
            if material_index is not None and (isinstance(material_index, bool) or not isinstance(material_index, int) or not 0 <= material_index < len(materials)):
                raise ValueError(f"GLB mesh {mesh_index} references an invalid material: {path}")
            index_accessor = part.get("indices")
            if index_accessor is None:
                count = position_count
            else:
                if isinstance(index_accessor, bool) or not isinstance(index_accessor, int) or not 0 <= index_accessor < len(accessors):
                    raise ValueError(f"GLB mesh {mesh_index} references an invalid index accessor: {path}")
                accessor = accessors[index_accessor]
                if accessor.get("type") != "SCALAR" or accessor.get("componentType") not in (5121, 5123, 5125):
                    raise ValueError(f"GLB mesh {mesh_index} indices must use scalar unsigned integers: {path}")
                count = accessor["count"]
            if count % 3:
                raise ValueError(f"GLB mesh {mesh_index} primitive count is not divisible by three: {path}")
            mesh_primitives += 1
            mesh_triangles += count // 3
        mesh_counts.append((mesh_primitives, mesh_triangles))
    primitives = triangles = 0
    for node in nodes:
        mesh_index = node.get("mesh")
        if mesh_index is not None:
            primitives += mesh_counts[mesh_index][0]
            triangles += mesh_counts[mesh_index][1]

    images = document.get("images", [])
    if not isinstance(images, list):
        raise ValueError(f"GLB images must be an array: {path}")
    texture_records: list[dict[str, Any]] = []
    for index, image in enumerate(images):
        if not isinstance(image, dict) or image.get("mimeType") != "image/png" or "uri" in image:
            raise ValueError(f"GLB image {index} must be an embedded PNG: {path}")
        view_index = image.get("bufferView")
        if isinstance(view_index, bool) or not isinstance(view_index, int) or not 0 <= view_index < len(buffer_views):
            raise ValueError(f"GLB image {index} references an invalid bufferView: {path}")
        view = buffer_views[view_index]
        start = view.get("byteOffset", 0)
        blob = binary[start:start + view["byteLength"]]
        if len(blob) < 24 or blob[:8] != b"\x89PNG\r\n\x1a\n" or blob[12:16] != b"IHDR":
            raise ValueError(f"GLB image {index} is not a valid embedded PNG: {path}")
        width, height = struct.unpack_from(">II", blob, 16)
        if not width or not height:
            raise ValueError(f"GLB image {index} has invalid PNG dimensions: {path}")
        texture_records.append({"name": image.get("name", ""), "width": width, "height": height,
                                "bytes": view["byteLength"]})
    textures = document.get("textures", [])
    if not isinstance(textures, list):
        raise ValueError(f"GLB textures must be an array: {path}")
    for index, texture in enumerate(textures):
        source = texture.get("source") if isinstance(texture, dict) else None
        if isinstance(source, bool) or not isinstance(source, int) or not 0 <= source < len(images):
            raise ValueError(f"GLB texture {index} references an invalid image: {path}")
    for index, material in enumerate(materials):
        if not isinstance(material, dict):
            raise ValueError(f"GLB material {index} must be an object: {path}")
        pbr = material.get("pbrMetallicRoughness")
        normal = material.get("normalTexture")
        occlusion = material.get("occlusionTexture")
        if (not isinstance(pbr, dict) or not isinstance(normal, dict) or not isinstance(occlusion, dict) or
                not isinstance(pbr.get("baseColorTexture"), dict) or
                not isinstance(pbr.get("metallicRoughnessTexture"), dict) or
                pbr["metallicRoughnessTexture"].get("index") != occlusion.get("index")):
            raise ValueError(f"GLB material {index} lacks the required embedded PBR texture channels: {path}")
        infos = [pbr["baseColorTexture"], pbr["metallicRoughnessTexture"], normal, occlusion]
        if isinstance(material.get("emissiveTexture"), dict):
            infos.append(material["emissiveTexture"])
        for info in infos:
            texture_index = info.get("index")
            if isinstance(texture_index, bool) or not isinstance(texture_index, int) or not 0 <= texture_index < len(textures):
                raise ValueError(f"GLB material {index} references an invalid texture: {path}")
    return {"bytes": len(data), "sha256": hashlib.sha256(data).hexdigest(),
            "nodes": len(nodes), "meshes": len(meshes), "primitives": primitives,
            "triangles": triangles, "materials": len(materials), "textures": texture_records,
            "generator": document.get("asset", {}).get("generator")}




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
    for key in ("DISPLAY", "WAYLAND_DISPLAY", "WAYLAND_SOCKET", "XDG_RUNTIME_DIR", "XDG_SESSION_TYPE"):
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
