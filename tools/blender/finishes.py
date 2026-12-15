"""Original Sun Archive finishes. No input images, downloads or external art.

Each one-metre tile is sampled from the same periodic fields for reflectance,
microsurface roughness, cavity occlusion and relief. Blender stores byte image
pixels in their encoded space: only colour and emission get the sRGB transfer.
"""
import bpy
import numpy as np

SEED = 1764
STONE = {
    # Linear reflectance of fresh rock; roughness; strength of weathering.
    "slate":  ((.069, .108, .146), .568, .78),
    "basalt": ((.026, .044, .062), .709, 1.0),
    "quarry": ((.149, .183, .207), .674, 1.3),
    "marble": ((.308, .349, .332), .486, .36),
}
# Preserve the original source radiances independently of reflected light.
RADIANCE = {"sun": (6.0, 1.30, .15), "amber": (4.0, 1.05, .10)}
FABRIC = {"silk", "brocade"}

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
        size = 512 if name in STONE or name in FABRIC else 256
        self.v, self.u = (np.indices((size, size)) + .5) / size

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


def _satin(tile):
    # Fine parallel finishing strokes on the wide faces of the moving rings.
    # Keep the alloy exposed; the chased borders carry the heavier patina.
    n = tile.noise
    cut = n(4, 64, .002 * n(3)) + .48 * n(9, 109)
    pass_mark = n(3, 18) + .27 * n(12, 31)
    scuff = _smooth((n(7, 104, .006 * n(4)) - .63) * 4)
    base = np.array((.741, .354, .090)) * (1 + .035 * cut + .019 * pass_mark)[..., None]
    orm = (1 - .056 * scuff, .36 + .039 * cut + .019 * pass_mark - .057 * scuff, .805 - .048 * scuff)
    return base, orm, .097 * cut + .053 * pass_mark - .093 * scuff, (.043, .014, .002)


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


def _stone(tile, finish):
    color, satin, weather = STONE[finish]
    n = tile.noise
    # A fault breaks through the grain at several scales. Bend both the broad
    # bedding and its fine mineral seams along the same line of displacement.
    warp = .13 * n(3, 4) + .031 * n(9) + .008 * n(26) + .002 * n(81)
    strata = n(4, 8, warp) + .44 * n(8, 19, warp) + .21 * n(17, 41, warp)
    seam = abs(n(3, 6, warp) + .16 * n(11, 19, warp) + .04 * n(53))
    vein = _smooth(1 - seam * 11)
    halo = _smooth(1 - seam * 2.4)
    grit = n(57) + .65 * n(131) + .29 * n(235)
    pores = _smooth((n(175) + .36 * n(47) - .64) * 3) * weather
    # Soot collects in the recesses. Iron-stained calcite in the marble reads
    # much more distinctly than the thin silvery inclusions in the dark stone.
    base = np.array(color) * (1 + .168 * strata + .074 * grit - .32 * pores)[..., None]
    if finish == "marble":
        base = _mix(base, (.139, .167, .185), .46 * halo)
        base = _mix(base, (.130, .091, .049), .52 * vein)
    else:
        mineral = .21 if finish == "slate" else .087
        base = _mix(base, (.207, .228, .229), mineral * (.31 * halo + .69 * vein))
    ao = 1 - .22 * pores - .036 * halo
    rough = satin - .067 * strata + .045 * grit + .13 * pores - .066 * vein
    metal = np.zeros_like(rough)
    relief = weather * (.60 * strata + .114 * grit - .142 * vein) - .33 * pores
    return base, (ao, rough, metal), relief, (0, 0, 0)


def _silk(tile, finish):
    # A quiet tone-on-tone diamond damask under the gilded border. Warp runs
    # along V. Each crossing alternates which filament catches the high light.
    n = tile.noise
    u, v = tile.u, tile.v
    warp = np.cos(2 * np.pi * (88 * u + .044 * n(6, 4)))
    weft = np.cos(2 * np.pi * (96 * v + .038 * n(4, 9)))
    over = .5 + .5 * np.cos(2 * np.pi * (44 * u + 48 * v))
    thread = over * warp + (1 - over) * weft
    damask = np.cos(2 * np.pi * 6 * u) + np.cos(2 * np.pi * 4 * v)
    rib = _smooth(1 - 5 * abs(damask))
    dye = .69 * n(8, 3) + .31 * n(34, 12) + .15 * n(137, 26)
    base = np.array((.240, .016, .028)) * (1 + .14 * dye + .077 * thread)[..., None]
    base = _mix(base, (.349, .038, .047), .29 * rib)
    if finish == "brocade":
        base = np.array((.944, .552, .141)) * (1 + .071 * dye + .089 * thread)[..., None]
        rough = .521 - .085 * thread + .036 * dye
        orm = (.972 + .025 * thread, rough, .398 + .092 * thread)
        return base, orm, .165 * thread, (.066, .022, .003)
    rough = .785 + .056 * dye - .05 * thread - .072 * rib
    ao = .974 + .025 * thread
    return base, (ao, rough, np.zeros_like(ao)), .139 * thread + .066 * rib, (0, 0, 0)


def _photosphere(tile):
    # Match orbits._sphere's longitude and latitude. Sample the convection in
    # 3D, not on the UV grid: the flow crosses the meridian without a seam.
    v, u = (np.indices((512, 1024)) + .5) / 512
    latitude, longitude = np.pi * (v - .5), np.pi * u
    radius = np.cos(latitude)
    sphere = (radius * np.sin(longitude), np.sin(latitude), radius * np.cos(longitude))

    def field(point, frequency):
        # A different continuous lattice at each scale. Advect the finer
        # granulation through the rolling, slower upwellings beneath it.
        grid = tile.rng.uniform(-1, 1, (32, 32, 32))
        coords = [a * frequency for a in point]
        i, j, k = [np.floor(c).astype(int) for c in coords]
        x, y, z = [_smooth(c - np.floor(c)) for c in coords]

        def row(b, c):
            return (1 - x) * grid[i % 32, b % 32, c % 32] + x * grid[(i + 1) % 32, b % 32, c % 32]

        def layer(c):
            return (1 - y) * row(j, c) + y * row(j + 1, c)

        return (1 - z) * layer(k) + z * layer(k + 1)

    rolls = tuple(p + .21 * field(sphere, 4) for p in sphere)
    curls = tuple(p + .059 * field(rolls, 12) for p in rolls)
    bubbles = field(curls, 10) + .47 * field(curls, 21) + .19 * field(curls, 43)
    wisps = _smooth((.21 - abs(bubbles)) * 5)
    cooling = _smooth(.38 + .63 * field(rolls, 6) + .57 * wisps + .24 * field(curls, 26))
    # Fade towards the shared pole vertices, including the wrapping V border.
    contrast = .49
    d = contrast * cooling * _smooth(radius * 10)
    base = _mix((1, .81, .47), (.91, .48, .038), d)
    mask = _mix((1, 1, 1), (.85, .39, .12), d)
    orm = (np.ones_like(d), .84 - .05 * d, np.zeros_like(d))
    return base, orm, .016 * d, mask


def _luminous(tile, finish):
    if finish == "sun":
        return _photosphere(tile)
    n = tile.noise
    grain = n(18, 4, .036 * n(3)) + .41 * n(54, 8)
    color, satin = (1, .37, .06), .30
    base = np.array(color) * (1 + .057 * grain)[..., None]
    orm = (1 - .012 * abs(grain), satin + .035 * grain, np.zeros_like(grain))
    return base, orm, .16 * grain, RADIANCE[finish]


def _lantern(tile):
    # V is distance up the blown vessel from the heel, before glTF's V flip.
    # The thinner amber glass at the belly transmits more of the lamp's warmth.
    n = tile.noise
    cord = n(21, 4, .038 * n(4)) + .39 * n(65, 8)
    draw = np.sin(2 * np.pi * (12 * tile.u + .11 * n(4, 3)))
    belly = .5 + .5 * np.cos(2 * np.pi * (tile.v - .423 + .014 * cord))
    transmission = (.059 * cord + .027 * draw + belly).clip(0, 1)
    base = _mix((.54, .113, .025), (.943, .304, .046), transmission)
    glow = _mix((2.26, .372, .023), (3.65, .822, .067), transmission)
    orm = (1 - .016 * abs(cord), .262 + .047 * cord, np.zeros_like(cord))
    return base, orm, .28 * cord + .13 * draw, glow


def _watchlight():
    # One small atlas for every distant slit. Three equal columns allow the
    # mason to vary their warmth without another material or draw per window.
    v, u = np.indices((32, 24))
    x = (u % 8 + .5) / 8
    y = (v + .5) / 32
    jamb = _smooth(5 * (np.minimum(x, 1 - x) - 1 / 16))
    taper = jamb * _smooth(6 * y) * _smooth(3 * (1 - y))
    light = np.choose(u // 8, (.39, .68, 1.0)) * taper
    glow = _mix((.094, .025, .009), (1.32, .38, .093), light)
    # The opaque pane needs no surface detail at this distance.
    base = np.array([[[.086, .027, .011]]])
    orm = tuple(np.full((1, 1), value) for value in (.92, .61, 0))
    return base, orm, np.zeros((1, 1)), glow


def _normal(mm):
    # Physical millimetres -> dimensionless slope using centred differences.
    dx, dy = [(np.roll(mm, 1, axis) - np.roll(mm, -1, axis)) * mm.shape[axis] / 2000 for axis in (1, 0)]
    direction = np.stack((dx, dy, np.ones_like(dx)), axis=-1)
    return .5 + .5 * direction / np.linalg.norm(direction, axis=-1, keepdims=True)


def _image(name, rgb, color):
    height, width = rgb.shape[:2]
    image = bpy.data.images.new(name, width=width, height=height, alpha=False)
    image.colorspace_settings.name = "sRGB" if color else "Non-Color"
    values = rgb.clip(0, 1)
    if color:
        values = np.where(values <= .0031308, 12.92 * values, 1.055 * values ** (1 / 2.4) - .055)
    rgba = np.ones((height, width, 4), dtype=np.float32)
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
    elif finish == "satin":
        base, orm, height, emission = _satin(tile)
    elif finish in ("enamel", "turquoise"):
        base, orm, height, emission = _vitreous(tile, finish)
    elif finish in STONE:
        base, orm, height, emission = _stone(tile, finish)
    elif finish in FABRIC:
        base, orm, height, emission = _silk(tile, finish)
    elif finish in RADIANCE:
        base, orm, height, emission = _luminous(tile, finish)
    elif finish == "lantern":
        base, orm, height, emission = _lantern(tile)
    elif finish == "watchlight":
        base, orm, height, emission = _watchlight()
    else:
        raise ValueError(f"Unknown finish {finish!r}")

    mat = bpy.data.materials.new(finish)
    mat.use_nodes = True
    mat.use_backface_culling = finish not in FABRIC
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
    if isinstance(emission, tuple):
        strength = max(1, *emission)
        shader["Emission Strength"].default_value = strength
        shader["Emission Color"].default_value = (*(value / strength for value in emission), 1)
    elif finish == "sun":
        # Keep the same peak spectrum and KHR strength as the plain sun.
        strength = max(RADIANCE[finish])
        shader["Emission Strength"].default_value = strength
        mix = nodes.new("ShaderNodeMix")
        mix.data_type = "RGBA"
        mix.blend_type = "MULTIPLY"
        mix.inputs[0].default_value = 1
        mix.inputs[6].default_value = (*(value / strength for value in RADIANCE[finish]), 1)
        link(texture("emission", emission, color=True), mix.inputs[7])
        link(mix.outputs[2], shader["Emission Color"])
    else:
        # Keep the HDR multiplier separate from the sRGB PNG's bounded values.
        strength = max(1, float(emission.max()))
        shader["Emission Strength"].default_value = strength
        link(texture("emission", emission / strength, color=True), shader["Emission Color"])
    return mat
