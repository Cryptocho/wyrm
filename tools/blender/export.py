"""Private Blender entry point. Invoke through tools/build_assets.py."""
import importlib
from pathlib import Path
import sys

import bpy

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

def _require_gltf_exporter():
    if not hasattr(bpy.ops.export_scene, "gltf"):
        raise RuntimeError(
            "Blender's glTF 2.0 exporter is unavailable; install or enable the glTF exporter and try again"
        )


def build(output, name, tick_width):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.name = f"Sun Archive · {name}"
    scene.unit_settings.system = "METRIC"
    scene.unit_settings.scale_length = 1
    options = {"tick_width": tick_width} if name == "meridian" else {}
    importlib.import_module(name).build(**options)
    bpy.context.view_layer.update()
    path = output / f"{name}.glb"
    _require_gltf_exporter()
    result = bpy.ops.export_scene.gltf(
        filepath=str(path), export_format="GLB", export_yup=True,
        export_normals=True, export_tangents=True, export_texcoords=True,
        export_materials="EXPORT", export_image_format="AUTO", export_animations=False,
        export_cameras=False, export_lights=False, export_skins=False, export_morph=False)
    if result != {"FINISHED"}:
        raise RuntimeError(f"Export failed: {path}: {result}")
    meshes = [obj.data for obj in scene.objects if obj.type == "MESH"]
    faces = sum(len(mesh.polygons) for mesh in meshes)
    print(f"{name}: {len(meshes)} meshes, {faces} faces, {path.stat().st_size:,} bytes", flush=True)


if __name__ == "__main__":
    directory, width, *components = sys.argv[sys.argv.index("--") + 1:]
    for component in components:
        build(Path(directory), component, float(width))
