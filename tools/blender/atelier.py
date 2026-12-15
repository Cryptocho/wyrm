"""Static Sun Archive modelling helpers, in Wyrm coordinates throughout.

Metres, right-handed +Y up, +Z towards the observer. Positive Y turns carry
+Z towards +X. The plaza origin is (0,0,0); instrument pivot (0,3.4,0).
Construct local transforms in Wyrm space; *only* this boundary stores them in
Blender's Z-up basis. The standard glTF +Y-up exporter undoes that basis change.
"""
import math

import bpy
from mathutils import Matrix

from finishes import STONE, material


_TO_BLENDER = Matrix(((1, 0, 0, 0), (0, 0, -1, 0), (0, 1, 0, 0), (0, 0, 0, 1)))


def _blender(point):
    x, y, z = point
    return x, -z, y


def move(x, y, z):
    return Matrix.Translation((x, y, z))


def turn(degrees, axis="Y"):
    return Matrix.Rotation(math.radians(degrees), 4, axis)


def _object(name, data, parent, transform):
    obj = bpy.data.objects.new(name, data)
    bpy.context.scene.collection.objects.link(obj)
    obj.parent = parent
    if transform is not None:
        obj.rotation_mode = 'QUATERNION'
        obj.matrix_basis = _TO_BLENDER @ transform @ _TO_BLENDER.transposed()
    return obj


def node(name, parent=None, transform=None):
    """Pivot or assembly. Child transforms are relative to this object's origin."""
    return _object(name, None, parent, transform)


def _project(normal, positions, face):
    # Metric box projection for flat, hard-surface parts. For swept, turned or
    # woven parts use explicit loop UVs so the grain follows the piece.
    drop = max(range(3), key=lambda axis: abs(normal[axis]))
    u, v = (drop + 1) % 3, (drop + 2) % 3
    return [(positions[i][u], positions[i][v]) for i in face]


def mesh(name, parent, vertices, faces, finish, *, uvs=None, smooth=False, normals=None, transform=None):
    """Batch static parts into one indexed, optionally multi-material, mesh.

    Vertices are local, faces wind CCW outside. finish/smooth can be a single
    value or per-face sequences. uvs and normals are per face, then per corner;
    UVs use Blender's lower-left convention with one repeat per metre by default.
    """
    if not faces or not vertices or any(len(f) < 3 or min(f) < 0 or max(f) >= len(vertices) for f in faces):
        raise ValueError(f"{name}: empty mesh or invalid face indices")
    data = bpy.data.meshes.new(name)
    data.from_pydata([_blender(v) for v in vertices], [], faces)
    if data.validate():
        raise ValueError(f"{name}: invalid mesh topology")
    if isinstance(finish, str):
        finish = [finish] * len(faces)
    if isinstance(smooth, bool):
        smooth = [smooth] * len(faces)
    slots = {}
    for key in finish:
        if key not in slots:
            slots[key] = len(slots)
            data.materials.append(material(key))
    uv = data.uv_layers.new(name="UV0", do_init=False)
    coords = []
    split = []
    for i, (poly, face, key, shade) in enumerate(zip(data.polygons, faces, finish, smooth, strict=True)):
        poly.material_index = slots[key]
        poly.use_smooth = shade
        if uvs is None:
            x, z, y = poly.normal
            corners = _project((x, y, -z), vertices, face)
        else:
            corners = uvs[i]
        if len(corners) != len(face) or (normals is not None and len(normals[i]) != len(face)):
            raise ValueError(f"{name}: face {i} needs one UV and normal per corner")
        coords.extend(value for pair in corners for value in pair)
        if normals is not None:
            split.extend(_blender(n) for n in normals[i])
    uv.data.foreach_set("uv", coords)
    if split:
        data.normals_split_custom_set(split)
    data.update()
    return _object(name, data, parent, transform)


def lathe(name, parent, profile, finish, *, sides=144, transform=None):
    """Revolve (radius, height) CCW around +Y. Repeat the first point to close.

    finish can be one key per profile edge. Split normals keep profile creases
    crisp but remove radial facets. Angle zero lies on +Z as in observatory.cpp.
    Horizontal stone faces use planar metric UVs so veins cross the axis.
    """
    if sides < 3 or len(profile) < 2 or any(r < 0 for r, h in profile):
        raise ValueError(f"{name}: invalid lathe profile or side count")
    if isinstance(finish, str):
        finish = [finish] * (len(profile) - 1)
    radial = [(math.sin(i * math.tau / sides), math.cos(i * math.tau / sides)) for i in range(sides)]
    vertices, rings = [], []
    for j, (r, h) in enumerate(profile):
        if j and j == len(profile) - 1 and profile[j] == profile[0]:
            rings.append(rings[0])
        elif r == 0:
            rings.append([len(vertices)] * sides)
            vertices.append((0, h, 0))
        else:
            rings.append(list(range(len(vertices), len(vertices) + sides)))
            vertices.extend((r * x, h, r * z) for x, z in radial)

    faces, normals, uvs, keys = [], [], [], []
    repeats = max(1, round(math.tau * max(r for r, h in profile)))
    v = 0
    for j, ((r, h), (s, k), key) in enumerate(zip(profile[:-1], profile[1:], finish, strict=True)):
        length = math.hypot(k - h, s - r)
        if r == 0 and s == 0 and length:
            continue
        if not length:
            raise ValueError(f"{name}: collapsed profile edge {j}")
        dr, dy = (s - r) / length, (k - h) / length
        n = [(x * dy, -dr, z * dy) for x, z in radial]
        for i in range(sides):
            t = (i + 1) % sides
            u, w = repeats * i / sides, repeats * (i + 1) / sides
            # At the axis collapse one edge to a triangle, not a zero-area quad.
            a, b = rings[j], rings[j + 1]
            if not r:
                faces.append((a[i], b[t], b[i]))
                normals.append(((0, -1, 0), n[t], n[i]))
                uvs.append((((u + w) / 2, v), (w, v + length), (u, v + length)))
            elif not s:
                faces.append((a[i], a[t], b[t]))
                normals.append((n[i], n[t], (0, 1, 0)))
                uvs.append(((u, v), (w, v), ((u + w) / 2, v + length)))
            else:
                faces.append((a[i], a[t], b[t], b[i]))
                normals.append((n[i], n[t], n[t], n[i]))
                uvs.append(((u, v), (w, v), (w, v + length), (u, v + length)))
            if key in STONE and k == h:
                uvs[-1] = [(vertices[p][0], vertices[p][2]) for p in faces[-1]]
            keys.append(key)
        v += length
    return mesh(name, parent, vertices, faces, keys, uvs=uvs, normals=normals, smooth=True, transform=transform)
