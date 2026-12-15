"""Sun Archive standards and sanctuary lamps (observatory.cpp:235–249, 301–323).

In plaza metres, +Y up. The fixtures pivot at the bar centre / foot respectively.
The lamps have no light nodes: the two amber vessels enclose the original point
lights. Embers also remain in the C++ scene. Built by export.py in Blender 4.5.
"""
from math import ceil, cos, exp, hypot, pi, sin, tau
from random import Random

from mathutils import Vector
from mathutils.geometry import delaunay_2d_cdt

from atelier import lathe, mesh, move, node, turn
from finishes import SEED


class _Workshop:
    """Closed faceted castings and drawn wire, batched by fixture, not by pin."""

    def __init__(self):
        self.points, self.faces, self.keys = [], [], []

    def _section(self, frame, points):
        start = len(self.points)
        self.points.extend(frame @ Vector(p) for p in points)
        return range(start, len(self.points))

    def _join(self, a, b, key):
        for i in range(max(len(a), len(b))):
            if len(a) == 1:
                face = a[0], b[i], b[i - 1]
            elif len(b) == 1:
                face = a[i - 1], a[i], b[0]
            else:
                face = a[i - 1], a[i], b[i], b[i - 1]
            self.faces.append(face)
            self.keys.append(key)

    def cast(self, frame, sides, section, *, chamfer=0, stretch=1):
        """Section: bottom ordinate, then (radius, ordinate, finish) up to the axis."""
        corners = [Vector((stretch * sin(i * tau / sides), cos(i * tau / sides))) for i in range(sides)]
        if chamfer:
            corners = [v.lerp(corners[(i + d) % sides], chamfer)
                       for i, v in enumerate(corners) for d in (-1, 1)]
        base, *profile = section
        lower = self._section(frame, [(0, base, 0)])
        for r, y, key in profile:
            upper = self._section(frame, [(x * r, y, z * r) for x, z in corners] if r else [(0, y, 0)])
            self._join(lower, upper, key)
            lower = upper

    def wire(self, frame, path, radius, key):
        """Sweep a hexagonal fillet. In the local XY elevation +Z is outwards."""
        path = [Vector(p) for p in path]
        cap = self._section(frame, [path[0]])
        for i, p in enumerate(path):
            along = (path[min(i + 1, len(path) - 1)] - path[max(i - 1, 0)]).normalized()
            edge = along.cross(Vector((0, 0, 1))).normalized()
            face = edge.cross(along)
            ring = self._section(frame, [p + radius * (edge * sin(j * pi / 3) + face * cos(j * pi / 3))
                                         for j in range(6)])
            self._join(cap, ring, key)
            cap = ring
        self._join(cap, self._section(frame, [path[-1]]), key)

    def finish(self, name, parent):
        mesh(name, parent, self.points, self.faces, self.keys)


# The flat pattern is specified in warp length (d, down) and weft offset (u).
# Constrain the actual weave triangles to the contours of the gold thread.
# There is no decal or extra sheet to float off the folds on the reverse.
_HALF = .544
_HEADER = .135
_TIP = 3.56
_PITCH = .234


def _drape(u, d, side):
    depth = d - _HEADER
    t = depth / (_TIP - _HEADER)
    grip = exp(-depth * 3.8)
    weight = sin(pi * t)
    # Short scallops between the five fixed tabs relax into longer flutes.
    # The longitudinal seams pull in towards the weight on the lower point.
    phase = tau * (u / _PITCH + .12 * side * weight + .09 * t)
    y = -d - .019 * (1 - cos(phase)) * grip
    y += .022 * weight * sin(8 * u + 1.9 * d + side)
    x = u * (1 - .072 * weight - .09 * t ** 3)
    x += (.043 * sin(4.6 * t + .6 * side) + .017 * sin(9 * t)) * (1 - grip)
    # The stiffer woven borders and weighted point resist rolling under.
    # Compress the last flute smoothly instead of creasing the gilt seam.
    weft = u / (1 + (u / .455) ** 6) ** (1 / 6)
    flute = weft * (1.0 + .28 * t ** 2) - .045 * sin(2.85 * d + side) * weight
    z = (.026 * sin(phase) - .010 * sin(2 * phase)) * grip
    z += (1 - grip) * (.054 * sin(15 * flute + .48 * side + t) + .014 * sin(25 * flute + 2.2 * t))
    z += (.063 * sin(4.8 * t + side) + .064 * u * sin(5 * t)) * (1 - grip)
    z += .062 * t ** 3 * sin(7 * weft + 1.4 * side)
    return x, y, z


def _pattern(side):
    points, motifs, yarns = [], [], []

    def sew(path, yarn='brocade'):
        # Subdivide constraint edges too: a metre-long unsplit gold edge would
        # flatten the pleats even on a fine cloth mesh.
        loop = []
        for (u, d), (x, y) in zip(path, path[1:] + path[:1]):
            count = max(1, ceil(hypot((x - u) / .015, (y - d) / .043)))
            for j in range(count):
                loop.append(len(points))
                points.append(Vector((u + (x - u) * j / count, d + (y - d) * j / count)))
        motifs.append(loop)
        yarns.append(yarn)

    # Partial losses at the bias-cut hem. Protect the load path to the pendant.
    rng = Random(SEED + side)
    hem = []
    for i in range(1, 80):
        u = _HALF * (1 - i / 40)
        loss = rng.uniform(.0, .025) if abs(u) > .042 else 0
        if i in (11 + side, 24, 33 - side, 52, 68 + 2 * side):
            loss += rng.uniform(.052, .12)
        hem.append((u, _TIP - 1.40 * abs(u) - loss))
    end = _TIP - 1.40 * _HALF
    sew([(-_HALF, _HEADER), (_HALF, _HEADER), (_HALF, end), *hem, (-_HALF, end)], 'silk')
    for inset, yarn in ((.023, 'brocade'), (.054, 'silk'), (.073, 'brocade'), (.091, 'silk')):
        w = _HALF - inset
        high, low = _HEADER + inset, end - .39 * inset
        sew([(-w, high), (w, high), (w, low), (0, _TIP - 1.79 * inset), (-w, low)], yarn)

    # The old long compass needle crosses a solar aureole. Leave a narrow
    # ground of red between the small rays, the central coin and the halo.
    for radius, yarn in ((.315, 'brocade'), (.285, 'silk'), (.096, 'brocade')):
        sew([(radius * cos(i * tau / 64), 1.61 + radius * sin(i * tau / 64)) for i in range(64)], yarn)
    for i in range(12):
        a = tau * i / 12
        width, length = .028, .239
        if i % 6 == 0:
            width, length = .052, 1.15
        elif i % 3 == 0:
            width, length = .042, .438
        ray = [(0, .118), (width, .174), (0, length), (-width, .174)]
        sew([(x * cos(a) + y * sin(a), 1.61 + y * cos(a) - x * sin(a)) for x, y in ray])
    for y in (.335, 2.902, 3.065):
        sew([(-.038, y), (0, y - .065), (.038, y), (0, y + .065)])

    # Stagger successive rows so there isn't a continuous diagonal crease.
    for j in range(81):
        d = .151 + .042 * j
        for i in range(-29, 30):
            u = .018 * (i + (j % 2) * .5)
            if d < _TIP - 1.4 * abs(u) - .028:
                points.append(Vector((u, d)))
    coords, _, triangles, _, _, regions = delaunay_2d_cdt(points, [], motifs, 1, .00045)
    # Input contours overlap like layers of weaving instructions, not geometry.
    # d points down, so reverse the planar CCW triangles to face +Z.
    faces, keys = [], []
    for tri, owners in zip(triangles, regions, strict=True):
        if 0 in owners:
            faces.append(tuple(reversed(tri)))
            keys.append(yarns[max(owners)])
    return coords, faces, keys


def _cloth(parent, side, metal):
    pattern, faces, keys = _pattern(side)
    points = [_drape(u, d, side) for u, d in pattern]
    uv = [(u + .5, -d) for u, d in pattern]
    # Folded straps run over the pole and taper onto both sides of the silk.
    # Each strap has two narrow gold selvedges and a through-rivet.
    for k in range(-2, 3):
        center = k * _PITCH
        prev = None
        for j in range(-6, 19):
            a = min(12, max(0, j)) * pi / 12
            d = (0, .052, .107, _HEADER, .172, .210, .24)[max(-j, j - 12, 0)]
            front = 1 if j < 0 else -1
            length = .24 + .044 * a - front * d
            row = []
            for x in (-.044, -.036, -.026, 0, .026, .036, .044):
                u = center + x
                if d:
                    # Pick up the exact curve of each edge below the header.
                    px, y, z = _drape(u, max(_HEADER, d), side)
                    # Leave the pole tangentially before tightening the strap.
                    t = min(1, max(0, (d - .052) / (_HEADER - .052)))
                    point = px, y * min(d / _HEADER, 1), z * t + front * (.044 - .037 * t)
                else:
                    point = u, .044 * sin(a), .044 * cos(a)
                row.append(len(points))
                points.append(point)
                uv.append((u + .5, length))
            if prev:
                for i in range(6):
                    faces.append((prev[i], prev[i + 1], row[i + 1], row[i]))
                    keys.append('brocade' if i in (1, 4) else 'silk')
            prev = row
        pin = move(*_drape(center, .21, side))
        metal.cast(pin @ turn(90, 'X'), 10, [
            -.034, (.016, -.031, 'gold'), (.021, -.025, 'brass'), (.014, -.018, 'bronze'),
            (.014, .018, 'bronze'), (.021, .025, 'brass'), (.016, .031, 'gold'), (0, .034, 'gold')])
    mesh('Standard.SolarBrocade', parent, points, faces, keys,
         uvs=[[uv[i] for i in face] for face in faces], smooth=True)


def _standard(parent, side):
    metal = _Workshop()
    _cloth(parent, side, metal)
    # Positive shaft height runs inwards. The chased socket reaches into the
    # arcade collar: .36 m from its axis in X, offset .19 m in Z.
    shaft = turn(side * 90, 'Z')
    metal.cast(shaft, 20, [
        -.77, (.085, -.77, 'bronze'), (.085, -.638, 'bronze'), (.073, -.624, 'brass'),
        (.075, -.616, 'gold'), (.075, -.604, 'brass'), (.058, -.591, 'gold'),
        (.043, -.577, 'bronze'), (.043, .562, 'brass'), (.059, .57, 'gold'),
        (.059, .593, 'brass'), (.042, .602, 'gold'), (.042, .87, 'bronze'),
        (.058, .89, 'gold'), (.058, .914, 'brass'), (.043, .926, 'bronze'),
        (.043, .945, 'bronze'), (.061, .954, 'gold'), (.068, .979, 'brass'),
        (.088, 1.013, 'brass'), (.087, 1.039, 'gold'), (.035, 1.111, 'brass'), (0, 1.163, 'gold')])
    tip = move(*_drape(0, _TIP, side))
    metal.cast(tip, 12, [
        -.129, (.036, -.088, 'gold'), (.049, -.062, 'brass'), (.049, -.05, 'gold'),
        (.024, -.025, 'brass'), (.017, -.021, 'bronze'), (.017, .012, 'gold'),
        (.034, .024, 'brass'), (.04, .045, 'bronze'), (.039, .052, 'gold'), (0, .052, 'brass')])
    metal.finish('Standard.SocketsAndWeights', parent)


def _pedestal(metal):
    # Pair with the octagonal altar paving inserts: R=.54 clear inside the
    # rim, top Y=.003. A short bronze shoe rolls up into the sloped stone.
    metal.cast(turn(0), 8, [
        -.005, (.47, -.005, 'slate'), (.486, .01, 'bronze'), (.514, .024, 'bronze'),
        (.52, .033, 'bronze'), (.52, .045, 'bronze'), (.515, .056, 'brass'),
        (.508, .064, 'slate'), (.495, .105, 'slate'), (.473, .129, 'slate'),
        (.436, .149, 'slate'), (.405, .151, 'basalt'), (.392, .164, 'bronze'),
        (.393, .189, 'bronze'), (.389, .2, 'brass'), (.38, .207, 'brass'),
        (.373, .208, 'bronze'), (.366, .228, 'bronze'), (.293, .812, 'slate'),
        (.306, .816, 'brass'), (.306, .829, 'brass'), (.289, .838, 'bronze'),
        (.31, .881, 'enamel'), (.338, .892, 'brass'), (.346, .908, 'gold'),
        (.352, .932, 'bronze'), (.417, .992, 'slate'), (.454, 1.008, 'basalt'),
        (.465, 1.02, 'bronze'), (.497, 1.026, 'brass'), (.504, 1.038, 'gold'),
        (.504, 1.062, 'bronze'), (.485, 1.082, 'brass'), (.446, 1.094, 'bronze'),
        (.404, 1.13, 'basalt'), (.396, 1.135, 'brass'), (.36, 1.135, 'bronze'),
        (.327, 1.116, 'bronze'), (0, 1.116, 'basalt')], chamfer=.063)
    # Bronze straps follow the clipped corners, splaying over the two shoes.
    # Each has a rounded outer ridge and a buried return, not a painted line.
    for i in range(8):
        corner = turn(45 * i)
        cap = metal._section(corner, [(0, .188, .357)])
        for y, width, relief in ((.194, .031, .017), (.216, .032, .022),
                                 (.257, .031, .023), (.309, .017, .013),
                                 (.73, .014, .013), (.77, .026, .021),
                                 (.806, .026, .019), (.823, .023, .012)):
            # Taper 1:8, minus the radial loss at the stone's chamfer.
            r = (.366 - (y - .228) / 8) * (1 - .063 * (1 - cos(pi / 4)))
            row = metal._section(corner, [
                (x * width, y, r + z) for x, z in (
                    (0, relief), (.79, relief * .79), (1, relief * .42),
                    (1, -.018), (-1, -.018), (-1, relief * .42), (-.79, relief * .79))])
            metal._join(cap, row, 'bronze')
            cap = row
        metal._join(cap, metal._section(corner, [(0, .825, .279)]), 'bronze')
        for y, r in ((.25, .377), (.785, .309)):
            metal.cast(corner @ move(0, y, r) @ turn(83, 'X'), 8, [
                -.014, (.016, -.014, 'bronze'), (.016, .004, 'bronze'),
                (.012, .011, 'brass'), (0, .013, 'brass')])


def _cage(metal):
    metal.cast(turn(0), 32, [
        1.101, (.291, 1.105, 'bronze'), (.322, 1.139, 'bronze'), (.326, 1.156, 'brass'),
        (.322, 1.167, 'gold'), (.297, 1.17, 'bronze'), (.274, 1.222, 'bronze'),
        (.254, 1.229, 'brass'), (0, 1.228, 'bronze')])
    metal.cast(turn(0), 16, [
        1.747, (.084, 1.759, 'bronze'), (.113, 1.774, 'brass'), (.108, 1.792, 'gold'),
        (.08, 1.807, 'bronze'), (.052, 1.816, 'brass'), (.038, 1.842, 'bronze'),
        (.048, 1.856, 'gold'), (.042, 1.869, 'brass'), (0, 1.934, 'gold')])
    # Ribs bend inwards above the belly of the glass. Taller and shorter
    # opposing cusps form a run of pointed, genuinely open lights.
    ribs = [(0, y, r) for y, r in (
        (1.142, .296), (1.198, .272), (1.283, .258), (1.405, .268),
        (1.516, .261), (1.602, .237), (1.682, .192), (1.741, .126), (1.785, .072))]
    for i in range(8):
        column = turn(45 * i)
        metal.wire(column, ribs, .021, 'bronze')
        metal.wire(column, [(x, y, z + .017) for x, y, z in ribs[1:-1]], .009, 'brass')
        panel = turn(45 * i + 22.5)
        for sign in (-1, 1):
            metal.wire(panel, [(sign * x, y, r) for x, y, r in (
                (.100, 1.429, .247), (.085, 1.502, .243), (.062, 1.554, .232),
                (.023, 1.596, .216), (0, 1.656, .193))], .012, 'bronze')
            metal.wire(panel, [(sign * x, y, r) for x, y, r in (
                (.100, 1.368, .246), (.08, 1.336, .242), (.037, 1.308, .24),
                (0, 1.252, .241))], .011, 'brass')
        for y, r in ((1.252, .241), (1.656, .193)):
            metal.cast(panel @ move(0, y, r) @ turn(90, 'X'), 4, [
                -.011, (.044, -.011, 'bronze'), (.044, .01, 'bronze'),
                (.037, .016, 'brass'), (0, .026, 'gold')], stretch=.62)


def _lantern(parent):
    metal = _Workshop()
    _pedestal(metal)
    _cage(metal)
    metal.finish('Lamp.PorticoAndStone', parent)
    # Bounds centred on the existing 1.51 m light, neck and heel let into
    # their sockets. A smooth pear, rather than a solid flame-shaped cap.
    lathe('Lamp.AmberVessel', parent, [
        (0, 1.222), (.116, 1.222), (.148, 1.265), (.185, 1.348), (.193, 1.414),
        (.19, 1.491), (.171, 1.58), (.139, 1.645), (.09, 1.708), (.068, 1.798),
        (0, 1.798)], 'lantern', sides=32)


def build():
    plaza = node('Dressing.Plaza', transform=turn(15))
    first = None
    for side, hand in ((-1, 'West'), (1, 'East')):
        bar = node(f'Standard.{hand}', plaza, move(side * 4.67, 5.7, -.01))
        _standard(bar, side)
        foot = node(f'Lamp.{hand}', plaza, move(side * 3.56, 0, 1.44))
        if first is None:
            _lantern(foot)
            first = foot
        else:
            # Separate foot pivot, same castings and glass, no duplicated mesh data.
            for piece in first.children:
                duplicate = piece.copy()
                duplicate.parent = foot
                foot.users_collection[0].objects.link(duplicate)
