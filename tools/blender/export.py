"""Private Blender entry point. Invoke through tools/build_assets.py."""
import hashlib
import importlib
import json
from pathlib import Path
import struct
import sys

import bpy
import numpy as np

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

from finishes import FABRIC, RADIANCE, SEED


def _bounds():
    """Tight world bounds, not a union of transformed local bounding boxes."""
    lows, highs = [], []
    for obj in bpy.context.scene.objects:
        if obj.type == "MESH":
            points = np.empty((len(obj.data.vertices), 3), dtype=np.float32)
            obj.data.vertices.foreach_get("co", points.ravel())
            world = np.array(obj.matrix_world)
            points = points @ world[:3, :3].T + world[:3, 3]
            points = points[:, [0, 2, 1]] * (1, 1, -1)
            lows.append(points.min(axis=0))
            highs.append(points.max(axis=0))
    if not lows:
        raise ValueError("Component generated no meshes")
    return {"min": np.min(lows, axis=0).tolist(), "max": np.max(highs, axis=0).tolist()}


def _inspect(blob):
    """Report what Blender actually emitted, including packed channel bindings."""
    magic, version, length, json_size, kind = struct.unpack_from("<4sIII4s", blob)
    if (magic, version, length, kind) != (b"glTF", 2, len(blob), b"JSON"):
        raise ValueError("Expected a glTF 2.0 binary")
    doc = json.loads(blob[20:20 + json_size])
    if set(doc.get("extensionsUsed", [])) - {"KHR_materials_emissive_strength"}:
        raise ValueError(f"Unexpected extensions: {doc['extensionsUsed']}")
    images = []
    for image in doc["images"]:
        view = doc["bufferViews"][image["bufferView"]]
        start = 28 + json_size + view.get("byteOffset", 0)
        if image["mimeType"] != "image/png" or blob[start:start + 8] != b"\x89PNG\r\n\x1a\n":
            raise ValueError(f"Expected embedded PNG for {image['name']}")
        width, height = struct.unpack_from(">II", blob, start + 16)
        images.append({"name": image["name"], "width": width, "height": height,
                       "bytes": view["byteLength"], "source": "tools/blender/finishes.py"})
    for mat in doc["materials"]:
        pbr = mat["pbrMetallicRoughness"]
        if not ("baseColorTexture" in pbr and "normalTexture" in mat and
                pbr["metallicRoughnessTexture"]["index"] == mat["occlusionTexture"]["index"]):
            raise ValueError(f"{mat['name']}: expected base colour, normal and packed ORM")
        if mat["name"] in FABRIC and not mat.get("doubleSided"):
            raise ValueError(f"{mat['name']}: missing reverse fabric face")
        if mat["name"] in RADIANCE:
            extension = mat.get("extensions", {}).get("KHR_materials_emissive_strength", {})
            radiance = np.array(mat.get("emissiveFactor", [0, 0, 0])) * extension.get("emissiveStrength", 1)
            if not np.allclose(radiance, RADIANCE[mat["name"]], atol=1e-6):
                raise ValueError(f"{mat['name']}: incorrect exported radiance {radiance}")
    triangles = primitives = 0
    for node in doc["nodes"]:
        if "mesh" not in node:
            continue
        for part in doc["meshes"][node["mesh"]]["primitives"]:
            count = doc["accessors"][part["indices"]]["count"]
            if part.get("mode", 4) != 4 or not count or count % 3:
                raise ValueError(f"{node['name']}: expected indexed triangles")
            if not {"NORMAL", "TEXCOORD_0", "TANGENT", "POSITION"} <= part["attributes"].keys():
                raise ValueError(f"{node['name']}: incomplete vertex data")
            triangles += count // 3
            primitives += 1
    return {"bytes": len(blob), "sha256": hashlib.sha256(blob).hexdigest(),
            "nodes": len(doc["nodes"]), "meshes": len(doc["meshes"]), "primitives": primitives,
            "triangles": triangles, "materials": len(doc["materials"]), "textures": images,
            "generator": doc["asset"]["generator"]}


def build(output, name, tick_width):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.name = f"Sun Archive · {name}"
    scene.unit_settings.system = "METRIC"
    scene.unit_settings.scale_length = 1
    options = {"tick_width": tick_width} if name == "meridian" else {}
    importlib.import_module(name).build(**options)
    bpy.context.view_layer.update()
    bounds = _bounds()
    path = output / f"{name}.glb"
    result = bpy.ops.export_scene.gltf(
        filepath=str(path), export_format="GLB", export_yup=True,
        export_normals=True, export_tangents=True, export_texcoords=True,
        export_materials="EXPORT", export_image_format="AUTO", export_animations=False,
        export_cameras=False, export_lights=False, export_skins=False, export_morph=False)
    if result != {"FINISHED"}:
        raise RuntimeError(f"Export failed: {path}: {result}")
    stats = _inspect(path.read_bytes())
    source = [HERE.parent / "build_assets.py", HERE / "export.py", HERE / "atelier.py",
              HERE / "finishes.py", HERE / f"{name}.py"]
    stats.update(version=1, component=name, file=path.name, seed=SEED, parameters=options,
                 bounds=bounds, coordinates="metres; right-handed, +Y up; world origin at plaza centre",
                 blender=bpy.app.version_string, numpy=np.__version__,
                 provenance="Original procedural artwork for Wyrm Sun Archive; no third-party assets.",
                 sources={p.relative_to(HERE.parents[1]).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
                          for p in source})
    path.with_suffix(".json").write_text(json.dumps(stats, indent=2, ensure_ascii=False, allow_nan=False) + "\n",
                                         encoding="utf-8")
    sizes = sorted({(t["width"], t["height"]) for t in stats["textures"]})
    print(f"{name}: {stats['nodes']} nodes, {stats['triangles']} triangles, {stats['materials']} materials, "
          f"{len(stats['textures'])} embedded PNGs {sizes} from tools/blender/finishes.py; world bounds {bounds}",
          flush=True)


if __name__ == "__main__":
    if bpy.app.version[:2] != (4, 5):
        raise RuntimeError(f"Requires Blender 4.5, got {bpy.app.version_string}")
    directory, width, *components = sys.argv[sys.argv.index("--") + 1:]
    for component in components:
        build(Path(directory), component, float(width))
