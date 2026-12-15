"""Paved court, four courses and azimuth socket (observatory.cpp:194–233).

Blender 4.5, metres, +Y up. Bearings run from +Z towards +X in the plaza
frame. All stone cutting is seeded; the launcher owns the empty scene and GLB.
"""
from math import atan2, ceil, cos, degrees, radians, sin, tau
from random import Random

from mathutils import Vector
from mathutils.geometry import tessellate_polygon

from atelier import lathe, mesh, move, node, turn
from finishes import SEED

_LAMP_X, _LAMP_Z = 3.56, 1.44
_LAMP_BEARING = degrees(atan2(_LAMP_X, _LAMP_Z))
_BREAK = 9  # degrees either side of a lantern, including room for the end fittings


class _Work:
    """One static assembly. Project metric UVs in each piece's cutting frame."""
    def __init__(self):
        self.frame = turn(0)
        self.offset = (0, 0)
        self.vertices, self.local = [], []
        self.faces, self.finishes, self.uvs = [], [], []

    def point(self, x, y, z):
        p = Vector((x, y, z))
        self.local.append(p)
        self.vertices.append(self.frame @ p)
        return len(self.vertices) - 1

    def face(self, finish, *indices):
        points = [self.local[i] for i in indices]
        a, b, c = points[:3]
        normal = (b - a).cross(c - a)
        # Horizontal grain follows the block or the long side of the cut.
        u, v = ((2, 1), (0, 2), (0, 1))[max(range(3), key=lambda i: abs(normal[i]))]
        du, dv = self.offset
        self.uvs.append([(p[u] + du, p[v] + dv) for p in points])
        self.faces.append(indices)
        self.finishes.append(finish)

    def belt(self, low, high, finish):
        for i in range(len(low)):
            self.face(finish, low[i - 1], low[i], high[i], high[i - 1])

    def cap(self, rim, centre, finish):
        for i in range(len(rim)):
            self.face(finish, rim[i - 1], rim[i], centre)

    def chase(self, frame, sides, width, length, bottom, *section):
        """Punch a closed lozenge or roundel, then chase its raised lip and hollow."""
        self.frame = frame
        loop = [(width * .5 * sin(tau * i / sides), length * .5 * cos(tau * i / sides))
                for i in range(sides)]
        rim = [self.point(x, bottom, z) for x, z in loop]
        self.cap(rim[::-1], self.point(0, bottom, 0), 'bronze')
        for scale, height, finish in section:
            if scale:
                edge = [self.point(x * scale, height, z * scale) for x, z in loop]
                self.belt(rim, edge, finish)
                rim = edge
            else:
                self.cap(rim, self.point(0, height, 0), finish)
        return rim

    def ring(self, sides, section, *, relief=None):
        """Closed castings. The last edge wraps to the first point."""
        self.frame = turn(0)
        rows = []
        for radius, y, _ in section:
            row = []
            for i in range(sides):
                angle = tau * i / sides
                x, z = radius * sin(angle), radius * cos(angle)
                row.append(self.point(x, relief(y, z) if relief else y, z))
            rows.append(row)
        for i, (_, _, key) in enumerate(section):
            self.belt(rows[i - 1], rows[i], key)

    def emit(self, name, parent):
        mesh('Shrine.' + name, parent, self.vertices, self.faces, self.finishes, uvs=self.uvs)


def _turned(name, parent, sides, first, *section):
    """Each third entry names the finish of the edge ending there."""
    lathe('Shrine.' + name, parent, [first, *((r, y) for r, y, _ in section)],
          [key for _, _, key in section], sides=sides)


def _foundation(plaza):
    # The lighter setting bed shows through the joints, not the night sky.
    _turned('Stylobate', plaza, 144, (0, -.325),
            (9.32, -.325, 'basalt'), (9.4, -.254, 'basalt'), (9.4, -.138, 'basalt'),
            (9.375, -.118, 'basalt'), (9.375, -.083, 'bronze'), (9.4, -.071, 'brass'),
            (9.4, -.032, 'basalt'), (9.366, 0, 'slate'), (9.29, 0, 'basalt'),
            (9.267, -.018, 'slate'), (0, -.018, 'slate'))


# Trace each boundary counterclockwise from the outer left corner, with
# intermediate points for local chips and the curvature of the bed.
_PERIMETER = [(0, 1), (.27, 1), (.53, 1), (.8, 1), (1, 1),
              (1, .73), (1, .51), (1, .28), (1, 0),
              (.75, 0), (.53, 0), (.19, 0), (0, 0),
              (0, .21), (0, .51), (0, .76)]


def _pavement(plaza):
    rng = Random(SEED)
    stone = _Work()
    for row in range(6):
        inner = 2.42 + 1.16 * row
        outer = inner + (1.16 if row < 5 else 1.05)
        # The two ends of a joint share a datum with both neighbouring blocks.
        # Lean the joint slightly; alternate half a stone between courses.
        joints = [(rng.uniform(-.45, .45), rng.uniform(-.45, .45)) for _ in range(36)]
        for i in range(36):
            stone.frame = turn(i * 10 + (row % 2) * 5 + 5)
            stone.offset = rng.random(), rng.random()
            key = 'basalt' if (i + 2 * row) % 5 == 0 else 'slate'
            y = rng.uniform(-.002, .001)
            low, lip, high = [], [], []
            # A missing flake leaves two sharp surviving arrises and a short
            # bitten edge, rather than widening the entire joint uniformly.
            chip = rng.choice([None, None, None, 0, 1])
            perimeter = list(_PERIMETER)
            if chip is not None:
                k = perimeter.index((.53, chip))
                du = (.065 if chip else -.065) / (inner + outer) * 10
                perimeter[k:k + 1] = [(.53 - du, chip), (.53, chip), (.53 + du * .67, chip)]
            for u, v in perimeter:
                r = inner + (outer - inner) * v
                j, k = joints[i], joints[(i + 1) % 36]
                left = -5 + j[0] * (1 - v) + j[1] * v
                right = 5 + k[0] * (1 - v) + k[1] * v
                angle = radians(left + u * (right - left))
                dx = 1 if u == 0 else -1 if u == 1 else 0
                dz = 1 if v == 0 else -1 if v == 1 else 0
                gap = rng.uniform(.004, .009)
                angle += dx * gap / r
                r += dz * gap
                x, z = r * sin(angle), r * cos(angle)
                low.append(stone.point(x, -.043, z))
                wear = rng.uniform(.006, .018)
                if v == chip and u == .53:
                    wear += rng.uniform(.031, .049)
                elif rng.random() < .075:
                    wear += rng.uniform(.012, .036)
                lip.append(stone.point(x, y - .006 - .45 * wear, z))
                angle += dx * wear / r
                r += dz * wear
                high.append(stone.point(r * sin(angle), y, r * cos(angle)))
            stone.belt(low, lip, key)
            stone.belt(lip, high, key)
            stone.cap(low[::-1], stone.point(0, -.043, (inner + outer) / 2), key)
            stone.cap(high, stone.point(0, y, (inner + outer) / 2), key)
    stone.emit('Flagstones', plaza)


def _lamp_pads(plaza):
    # Match the eight sawn corners and the axes of the lamp feet in dressing.py.
    # Their lower slope enters the stone; a low rounded shoulder takes the load.
    pads = _Work()
    octagon = [Vector((sin(tau * i / 8), cos(tau * i / 8))) for i in range(8)]
    outline = [p.lerp(octagon[(i + side) % 8], .063)
               for i, p in enumerate(octagon) for side in (-1, 1)]
    for side in (-1, 1):
        pads.frame = move(side * _LAMP_X, 0, _LAMP_Z)
        pads.offset = (.34 * side, .18)
        previous = None
        for r, h in [(.646, -.041), (.646, -.005), (.634, .005), (.618, .009),
                     (.557, .009), (.537, .003)]:
            edge = [pads.point(x * r, h, z * r) for x, z in outline]
            if previous is None:
                pads.cap(edge[::-1], pads.point(0, h, 0), 'slate')
            else:
                pads.belt(previous, edge, 'slate')
            previous = edge
        pads.cap(previous, pads.point(0, .003, 0), 'slate')
    pads.emit('LampSeats', plaza)


def _moon(inlay, frame, phase):
    # Fit a brass lunation into a recessed enamel ground. The terminator and
    # the two arcs share vertices at the poles; no overlapping printed discs.
    rim = inlay.chase(frame, 24, .266, .266, -.016,
                      (1, .009, 'bronze'), (.94, .021, 'brass'), (.82, .021, 'brass'),
                      (.76, .016, 'bronze'))
    if phase in (0, 6):
        inlay.cap(rim, inlay.point(0, .016, 0), 'enamel' if phase == 0 else 'brass')
        return
    bend = cos(phase * tau / 12) * (1 if phase < 6 else -1)
    cut = [rim[0]]
    for i in range(1, 12):
        x, y, z = inlay.local[rim[i]]
        cut.append(inlay.point(x * bend, y, z))
    cut.append(rim[12])
    for side in (1, -1):
        finish = 'brass' if (phase < 6) == (side > 0) else 'enamel'
        for i in range(12):
            loop = [rim[side * i], rim[side * (i + 1)]]
            if i < 11:
                loop.append(cut[i + 1])
            if i > 0:
                loop.append(cut[i])
            inlay.face(finish, *loop[::side])


def _panels(work, slices, section, end_finish, *, clasp=False):
    """Sweep the stepped section between two solid, triangulated ends."""
    left, right = slices[0], slices[-1]
    profile = [Vector((r, y)) for r, y, _ in section]
    for a, b, c in tessellate_polygon([profile]):
        # In the (radius, height) plane positive area faces the left joint.
        if (profile[b] - profile[a]).cross(profile[c] - profile[a]) < 0:
            b, c = c, b
        work.face(end_finish, left[a], left[b], left[c])
        work.face(end_finish, right[c], right[b], right[a])
    for j, (left, right) in enumerate(zip(slices, slices[1:])):
        for i, (_, _, finish) in enumerate(section):
            if clasp and j in (0, len(slices) - 2) and finish == 'slate':
                finish = 'brass'
            work.face(finish, left[i - 1], right[i - 1], right[i], left[i])


def _scale_arc(inlay, start, end):
    # Open up the entire scale, including the outer rail, in front of each
    # lantern. Turn both rails into a short return across the stone at the end.
    section = [
        (4.245, -.028, 'bronze'), (4.677, -.028, 'bronze'),
        (4.677, .003, 'bronze'), (4.669, .008, 'brass'), (4.646, .008, 'bronze'),
        (4.635, .005, 'bronze'), (4.583, .005, 'slate'), (4.575, .009, 'bronze'),
        (4.548, .009, 'brass'), (4.54, .005, 'brass'), (4.289, .005, 'slate'),
        (4.281, .009, 'brass'), (4.258, .009, 'brass'), (4.245, .003, 'bronze')]
    count = ceil((end - start) / 1.5)
    bearings = [start + .38 + (end - start - .76) * i / count for i in range(count + 1)]
    slices = []
    for bearing in [start, *bearings, end]:
        a = radians(bearing)
        slices.append([inlay.point(r * sin(a), h, r * cos(a)) for r, h, _ in section])
    _panels(inlay, slices, section, 'bronze', clasp=True)


def _calendar(plaza):
    # Keep just a satin brass line on the stone. The blue-green enamel
    # belongs to the moon phases and to the instrument above the paving.
    inlay = _Work()
    inlay.ring(144, [
        (2.916, -.026, 'bronze'), (3.065, -.026, 'bronze'),
        (3.065, .003, 'bronze'), (3.056, .008, 'brass'), (3.031, .008, 'brass'),
        (3.022, .005, 'bronze'), (2.963, .005, 'slate'), (2.955, .008, 'brass'),
        (2.932, .008, 'bronze'), (2.916, .003, 'bronze')])
    _scale_arc(inlay, -_LAMP_BEARING + _BREAK, _LAMP_BEARING - _BREAK)
    _scale_arc(inlay, _LAMP_BEARING + _BREAK, 360 - _LAMP_BEARING - _BREAK)
    inlay.ring(216, [
        (6.87, -.027, 'bronze'), (6.95, -.027, 'bronze'), (6.95, .004, 'bronze'),
        (6.93, .008, 'bronze'), (6.89, .008, 'brass'), (6.87, .004, 'bronze')])
    for i in range(72):
        ray = turn(i * 5)
        major = i % 2 == 0
        in_break = abs(min(i, 72 - i) * 5 - _LAMP_BEARING) < _BREAK
        if not in_break:
            inlay.chase(ray @ move(0, 0, 4.415), 4, .078 if major else .034,
                        .224 if major else .146, -.014,
                        (1, .008, 'bronze'), (.9, .011, 'brass'), (0, .015, 'brass'))
            if i % 3 == 0:
                stem = ray @ move(0, 0, 3.65)
                inlay.chase(stem, 4, .208, 1.12, -.024,
                            (1, .004, 'bronze'), (.94, .009, 'brass'), (.8, .011, 'brass'),
                            (.69, .006, 'bronze'), (0, .012, 'slate' if major else 'bronze'))
                if major:
                    inlay.chase(stem, 12, .12, .12, .003,
                                (1, .013, 'bronze'), (.87, .016, 'brass'), (.69, .016, 'brass'),
                                (.58, .012, 'bronze'), (0, .017, 'brass'))
        # The outer moon cycle clears the feet and remains continuous.
        if i % 3:
            continue
        transit = ray @ move(0, 0, 6.57)
        inlay.chase(transit, 4, .154, .553, -.02,
                    (1, .004, 'bronze'), (.8, .008, 'brass'), (0, .007, 'bronze'))
        if major:
            inlay.chase(transit, 4, .371, .114, -.023,
                        (1, .009, 'bronze'), (0, .013, 'brass'))
            _moon(inlay, transit, i // 6)
    inlay.emit('HorizonCalendar', plaza)


def _block(work, angle, half_angle, key, section, *, wear=None):
    """A capped voussoir, with a joint between its end planes and the next."""
    work.frame = turn(angle)
    a = radians(half_angle)
    slices = []
    cuts = [(-1, section), *(wear or []), (1, section)]
    for side, profile in cuts:
        slices.append([work.point(side * r * sin(a), y, r * cos(a)) for r, y, _ in profile])
    _panels(work, slices, section, key)


def _tread(r, back, h, key, rounding, sink):
    # Round only the exposed arris. Wear hollows the walked surface, fading
    # out by the metal binding below it and the back edge under the next step.
    arc = [(r - .006 - rounding * (1 - cos(radians(a))),
            h - sink - rounding * (1 - sin(radians(a))), key)
           for a in (0, 26, 48, 69, 90)]
    return [
        (back, h - .191, key), (r - .03, h - .191, key),
        (r - .01, h - .166, key), (r - .01, h - .144, key),
        (r - .017, h - .136, key), (r - .017, h - .12, key),
        (r - .01, h - .113, key), (r - .01, h - .095, key),
        (r, h - .084, key), (r, h - .065, 'bronze'), (r - .006, h - .058, 'brass'),
        *arc, (r - .113, h - sink, key), (r - .12, h - sink - .0015, 'bronze'),
        (r - .145, h - sink - .0015, 'brass'), (r - .151, h - sink, 'bronze'),
        (back, h, key)]


def _stairs(plaza):
    rng = Random(SEED + 1)
    steps = _Work()
    for j in range(4):
        r = 2.62 - .375 * j
        h = .18 * (j + 1)
        key = 'slate' if j % 2 == 0 else 'basalt'
        for i in range(24):
            steps.offset = rng.random(), rng.random()
            back = r - (.46 if j < 3 else .65)
            level = h + rng.uniform(-.002, .001)
            b = rng.uniform(.013, .024)
            joint = degrees(rng.uniform(.0025, .0065) / r)
            worn = []
            if rng.random() < .42:
                centre = rng.uniform(-.38, .38)
                for side in (-.23, .2):
                    profile = _tread(r, back, level, key, b + rng.uniform(.009, .02),
                                     rng.uniform(.002, .006))
                    worn.append((centre + side, profile))
            _block(steps, i * 15 + (j % 2) * 7.5, 7.5 - joint, key,
                   _tread(r, back, level, key, b, 0), wear=worn)
    steps.emit('Treads', plaza)
    lathe('Shrine.RubbleCore', plaza, [(0, -.045), (2.52, -.045), (2.52, .14),
          (2.15, .14), (2.15, .32), (1.78, .32), (1.78, .50), (1.39, .50),
          (1.39, .696), (0, .696)], 'basalt', sides=24, transform=turn(7.5))


def _altar(plaza):
    _turned('Drum', plaza, 72, (0, .675),
            (1.075, .675, 'bronze'), (1.075, .717, 'bronze'), (1.131, .724, 'brass'),
            (1.14, .737, 'brass'), (1.14, .752, 'bronze'), (1.131, .761, 'gold'),
            (1.098, .761, 'brass'), (1.089, .77, 'bronze'), (1.089, .78, 'bronze'),
            (1.056, .794, 'brass'), (1.024, .824, 'brass'), (1.012, .828, 'gold'),
            (1.012, .839, 'brass'), (.992, .847, 'gold'), (.97, .847, 'bronze'),
            (.97, 1.086, 'enamel'), (.995, 1.086, 'bronze'), (1.026, 1.093, 'brass'),
            (1.045, 1.112, 'gold'), (1.045, 1.137, 'bronze'), (0, 1.137, 'bronze'))

    frieze = _Work()
    for i in range(24):
        frame = turn(i * 15 + 7.5) @ move(0, .963, .97) @ turn(90, 'X')
        # A course of winged lozenges. Alternate filled and open centres,
        # carrying the inlaid meridian's dark blue-green through the frieze.
        frieze.chase(frame, 4, .143, .253, -.018,
                     (1, .007, 'bronze'), (.93, .016, 'gold'), (.74, .021, 'brass'),
                     (.63, .014, 'bronze'), (0, .034, 'gold' if i % 2 else 'enamel'))
        if not i % 2:
            frieze.chase(frame, 8, .05, .05, .019,
                         (1, .033, 'bronze'), (.82, .04, 'gold'), (0, .044, 'gold'))
        for side in (-1, 1):
            wing = frame @ move(side * .085, 0, -.018) @ turn(-side * 31)
            frieze.chase(wing, 4, .033, .126, -.014,
                         (1, .004, 'bronze'), (.84, .009, 'brass'), (0, .016, 'brass'))
    frieze.emit('WingedLozenges', plaza)


def _table(plaza):
    rng = Random(SEED + 2)
    table = _Work()
    for i in range(24):
        table.offset = rng.random(), rng.random()
        _block(table, 15 * i, 7.425, 'marble', [
            (.642, 1.129, 'marble'), (1.133, 1.129, 'marble'),
            (1.163, 1.158, 'marble'), (1.194, 1.166, 'marble'),
            (1.21, 1.183, 'marble'), (1.21, 1.213, 'marble'),
            (1.201, 1.22, 'marble'), (1.201, 1.232, 'bronze'),
            (1.21, 1.239, 'marble'), (1.21, 1.256, 'marble'),
            (1.186, 1.287, 'marble'), (1.153, 1.302, 'marble'),
            (1.062, 1.302, 'marble'), (1.053, 1.308, 'bronze'),
            (1.042, 1.31, 'gold'), (1.001, 1.31, 'brass'),
            (.99, 1.306, 'bronze'), (.984, 1.302, 'brass'), (.642, 1.302, 'marble')])
        mark = turn(i * 15) @ move(0, 1.302, .842)
        table.chase(mark, 4, .062, .227 if i % 2 else .115, -.008,
                    (1, .002, 'bronze'), (.79, .005, 'brass'), (0, .005, 'bronze'))
    table.emit('MarbleCrown', plaza)


def _socket(plaza):
    # Meridian.Swivel has a 211 mm radius, bottom y=1.468. Its carrier sits
    # between a pair of high cheeks. Relieve the seat in the plane of the dial
    # for the rolled gold rails, which pass below the 1.48 m bearing line.
    mount = node('Shrine.AzimuthBearing', plaza, turn(-23))
    casting = _Work()
    # A tapered well clears the lower compass point. Two thrust pads carry
    # the swivel just outside the settings of the lower pair of jewels.
    lathe('Shrine.Hub', mount, [(0, 1.127), (.671, 1.127), (.671, 1.282),
          (.207, 1.282), (.207, 1.412), (.118, 1.412), (.024, 1.171),
          (0, 1.171)], 'bronze', sides=48)
    for side in (-1, 1):
        casting.chase(move(0, 1.412, side * .194), 16, .116, .023, -.006,
                      (1, .052, 'bronze'), (.87, .057, 'brass'), (0, .057, 'brass'))

    def clearance(y, z):
        cut = min(1, max(0, (.175 - abs(z)) / .064))
        return y - max(0, y - 1.414) * .82 * cut

    casting.ring(96, [
        (.214, 1.278, 'bronze'), (.658, 1.278, 'bronze'), (.704, 1.304, 'bronze'),
        (.704, 1.318, 'bronze'), (.694, 1.328, 'gold'), (.677, 1.328, 'brass'),
        (.669, 1.343, 'bronze'), (.658, 1.363, 'brass'), (.642, 1.377, 'brass'),
        (.613, 1.382, 'gold'), (.552, 1.382, 'bronze'), (.54, 1.389, 'bronze'),
        (.534, 1.405, 'brass'), (.524, 1.418, 'gold'), (.495, 1.421, 'brass'),
        (.483, 1.421, 'gold'), (.473, 1.415, 'brass'), (.46, 1.413, 'bronze'),
        (.447, 1.419, 'gold'), (.433, 1.423, 'brass'), (.369, 1.43, 'enamel'),
        (.356, 1.437, 'brass'), (.325, 1.449, 'bronze'), (.296, 1.47, 'brass'),
        (.29, 1.48, 'gold'), (.27, 1.48, 'brass'), (.261, 1.474, 'bronze'),
        (.236, 1.474, 'bronze'), (.228, 1.48, 'gold'), (.214, 1.48, 'brass')
    ], relief=clearance)
    for i in range(12):
        frame = turn(15 + 30 * i) @ move(0, 1.382, .582)
        casting.chase(frame, 12, .079, .079, -.011,
                      (1, .001, 'bronze'), (.91, .007, 'brass'), (.77, .007, 'gold'),
                      (.66, .003, 'bronze'), (0, .003, 'bronze'))
        casting.chase(frame, 8, .046, .046, 0,
                      (1, .01, 'brass'), (.84, .015, 'gold'), (0, .017, 'brass'))
        casting.chase(frame @ move(0, 0, -.001) @ turn(90), 4, .048, .245, -.012,
                      (1, .002, 'bronze'), (0, .006, 'brass'))
    casting.emit('Socket', mount)


def build():
    plaza = node('Shrine.Plaza', transform=turn(15))
    _foundation(plaza)
    _pavement(plaza)
    _lamp_pads(plaza)
    _calendar(plaza)
    _stairs(plaza)
    _altar(plaza)
    _table(plaza)
    _socket(plaza)
