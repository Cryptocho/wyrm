"""Original Sun Archive finishes. No input images, downloads or external art.

Each one-metre tile is sampled from the same periodic fields for reflectance,
microsurface roughness, cavity occlusion and relief. Blender stores byte image
pixels in their encoded space: only colour and emission get the sRGB transfer.
"""
import bpy
import numpy as np

SEED = 1764
SIZE = 256

# Linear reflectance, perceptual roughness, wear susceptibility, retained warmth.
_ALLOYS = {
    "gold":   ((.976, .596, .164), .245, .37, (.113, .042, .005)),
    "brass":  ((.640, .288, .075), .355, .78, (.036, .011, .002)),
    "bronze": ((.227, .082, .032), .438, 1.0, (.009, .002, .000)),
}


def _mix(a, b, mask):
    f = mask[..., None]
    return (1 - f) * a + f * b


def _smooth(x):
    t = x.clip(0, 1)
    return t * t * (3 - 2 * t)


class Tile:
    """Continuous value noise on a torus, sampled at texel centres."""
    def __init__(self, name):
        self.rng = np.random.default_rng([SEED, *name.encode()])
        self.v, self.u = (np.indices((SIZE, SIZE)) + .5) / SIZE

    def noise(self, nx, ny=None, warp=0):
        ny = ny or nx
        samples = self.rng.uniform(-1, 1, (ny, nx))
        x, y = self.u * nx, (self.v + warp) * ny
        i, j = np.floor(x).astype(int), np.floor(y).astype(int)
        a, b = _smooth(x - i), _smooth(y - j)
        left, right, low, high = i % nx, (i + 1) % nx, j % ny, (j + 1) % ny
        row0 = samples[low, left] * (1 - a) + samples[low, right] * a
        row1 = samples[high, left] * (1 - a) + samples[high, right] * a
        return row0 * (1 - b) + row1 * b


def _alloy(tile, finish):
    color, satin, wear, glow = _ALLOYS[finish]
    n = tile.noise
    # Long tool marks follow the U direction of the turned profile. Scratches
    # catch on high spots; recessed, tarnished metal scatters broader highlights.
    hammer = n(7, 11) + .44 * n(21) + .22 * n(49)
    brush = n(6, 87, warp=.004 * n(3)) + .45 * n(16, 121)
    score = _smooth((n(9, 110, warp=.013 * n(4)) - .58) * 4)
    oxide = _smooth((.58 * hammer + .40 * n(19, 33) + .20 * n(87) - .14) * 1.85) * wear
    pit = _smooth((n(120) + .52 * oxide - .72) * 4)
    base = np.array(color) * (1 + .084 * hammer + .047 * brush + .08 * score)[..., None]
    base = _mix(base, (.076, .155, .126), oxide * .76)
    ao = 1 - .072 * oxide - .18 * pit - .061 * score
    rough = satin + .045 * hammer + .043 * brush + .185 * oxide + .11 * pit - .08 * score
    metal = .825 - .365 * oxide - .08 * pit
    relief = .52 * hammer + .082 * brush - .22 * score - .36 * pit
    return base, (ao, rough, metal), relief, glow


def _vitreous(tile, finish):
    n = tile.noise
    # Flow under the enamel clear coat; pale mineral veins interrupt turquoise.
    flow = .051 * n(3) + .017 * n(9) + .004 * n(42)
    pool = n(7, 13, warp=flow) + .35 * n(19, 31, warp=flow) + .14 * n(63)
    fleck = _smooth((n(91) + .27 * pool - .75) * 5)
    if finish == "turquoise":
        vein = _smooth((.14 - abs(n(10, 14, warp=flow))) * 8)
        base = _mix((.009, .304, .327), (.136, .865, .697), .5 + .33 * pool)
        base = _mix(base, (.81, .91, .63), vein * .36)
        glow = _mix((.004, .21, .33), (.052, .78, .78), .52 + .34 * pool + .13 * vein)
        orm = (1 - .09 * fleck, .17 + .035 * pool + .073 * vein, .21 - .083 * vein)
    else:
        base = _mix((.005, .049, .071), (.021, .177, .164), .50 + .33 * pool)
        base = _mix(base, (.272, .372, .197), .22 * fleck)
        glow = (0, 0, 0)
        orm = (1 - .067 * fleck, .225 + .054 * pool + .081 * fleck, .395 + .085 * pool)
    return base, orm, .21 * pool - .11 * fleck, glow


def _normal(mm):
    # Physical millimetres -> dimensionless slope using centred differences.
    dx, dy = [(np.roll(mm, 1, axis) - np.roll(mm, -1, axis)) * SIZE / 2000 for axis in (1, 0)]
    direction = np.stack((dx, dy, np.ones_like(dx)), axis=-1)
    return .5 + .5 * direction / np.linalg.norm(direction, axis=-1, keepdims=True)


def _image(name, rgb, color):
    image = bpy.data.images.new(name, width=SIZE, height=SIZE, alpha=False)
    image.colorspace_settings.name = "sRGB" if color else "Non-Color"
    values = rgb.clip(0, 1)
    if color:
        values = np.where(values <= .0031308, 12.92 * values, 1.055 * values ** (1 / 2.4) - .055)
    rgba = np.ones((SIZE, SIZE, 4), dtype=np.float32)
    rgba[:, :, :3] = values
    image.pixels.foreach_set(rgba.ravel())
    image.update()
    return image


def _occlusion_group():
    # Conventional Blender glTF exporter socket. Reuse it for the whole scene.
    name = "glTF Material Output"
    group = bpy.data.node_groups.get(name)
    if group is None:
        group = bpy.data.node_groups.new(name, "ShaderNodeTree")
        group.interface.new_socket(name="Occlusion", in_out="INPUT", socket_type="NodeSocketFloat")
    return group


def material(finish):
    """One material per finish per component; no cache survives a scene reset."""
    if existing := bpy.data.materials.get(finish):
        return existing
    tile = Tile(finish)
    if finish in _ALLOYS:
        base, orm, height, emission = _alloy(tile, finish)
    elif finish in ("enamel", "turquoise"):
        base, orm, height, emission = _vitreous(tile, finish)
    else:
        raise ValueError(f"Unknown finish {finish!r}")

    mat = bpy.data.materials.new(finish)
    mat.use_nodes = True
    mat.use_backface_culling = True
    nodes = mat.node_tree.nodes
    link = mat.node_tree.links.new
    shader = nodes.get("Principled BSDF").inputs

    def texture(label, values, color=False):
        tex = nodes.new("ShaderNodeTexImage")
        tex.image = _image(f"{finish}_{label}", values, color)
        return tex.outputs["Color"]

    link(texture("base", base, color=True), shader["Base Color"])
    channels = nodes.new("ShaderNodeSeparateColor")
    link(texture("orm", np.stack(orm, axis=-1)), channels.inputs["Color"])
    occlusion = nodes.new("ShaderNodeGroup")
    occlusion.node_tree = _occlusion_group()
    link(channels.outputs["Red"], occlusion.inputs["Occlusion"])
    link(channels.outputs["Green"], shader["Roughness"])
    link(channels.outputs["Blue"], shader["Metallic"])
    normal = nodes.new("ShaderNodeNormalMap")
    link(texture("normal", _normal(height)), normal.inputs["Color"])
    link(normal.outputs["Normal"], shader["Normal"])
    shader["Emission Strength"].default_value = 1
    if isinstance(emission, tuple):
        shader["Emission Color"].default_value = (*emission, 1)
    else:
        link(texture("emission", emission, color=True), shader["Emission Color"])
    return mat
