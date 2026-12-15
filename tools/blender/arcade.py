"""Sun Archive · the broken haunches, six piers and eight outlying watchtowers.

Blender 4.5, metres, +Y up. The origin is the plaza centre; the springing
line is 2.58 m above its paving. Replaces observatory.cpp:251–299 except
for the standards, and the watchtowers at 339–350 (not the mountains or
sparks). Dressing's crossbars meet the two collars at 5.70 m.
"""
from math import cos, dist, hypot, radians, sin, tau
from random import Random

from mathutils import Vector

from atelier import mesh, move, node, turn
from finishes import SEED


class _Masonry:
    """Closed courses, batched by rigid assembly, not by stone or ornament."""

    def __init__(self, seed):
        self.rng = Random(SEED + seed)
        self.vertices = []
        self.faces = []
        self.materials = []
        self.uvs = []

    def _face(self, key, *indices, uv=None):
        # The cut stones use metric box projection with horizontal bedding.
        # Change quarry sample between blocks but not within one.
        if uv is None:
            a, b, c = (self.vertices[i] for i in indices[:3])
            n = (b - a).cross(c - a)
            plane = max(range(3), key=lambda j: abs(n[j]))
            u, v = ((2, 1), (0, 2), (0, 1))[plane]
            uv = [(self.vertices[i][u], self.vertices[i][v]) for i in indices]
        self.uvs.append([(u + self.du, v + self.dv) for u, v in uv])
        self.faces.append(indices)
        self.materials.append(key)

    def stack(self, courses, *, crown=None, split=False, wrap=None):
        """Each course is (finish, ring), in winding order around local +Y.

        A ring finishes one slope and starts the next. Fan caps also close
        concave fluted profiles and the uneven fracture on the last stone.
        """
        self.du, self.dv = self.rng.random(), self.rng.random()
        first = True
        for j, (key, points) in enumerate(courses):
            ring = list(range(len(self.vertices), len(self.vertices) + len(points)))
            self.vertices.extend(points)
            if first:
                centre = len(self.vertices)
                self.vertices.append(sum(points, Vector()) / len(points))
                for i in range(len(ring)):
                    self._face(key, centre, ring[i], ring[i - 1])
                first = False
            else:
                for i in range(len(ring)):
                    finish = key if isinstance(key, str) else key[i]
                    uv = None
                    if wrap:
                        u, v = wrap
                        uv = [(u[i], v[j - 1]), (u[i + 1], v[j - 1]),
                              (u[i + 1], v[j]), (u[i], v[j])]
                    if split:
                        self._face(finish, last[i - 1], last[i], ring[i], uv=uv[:3] if uv else None)
                        self._face(finish, last[i - 1], ring[i], ring[i - 1],
                                   uv=[uv[0], uv[2], uv[3]] if uv else None)
                    else:
                        self._face(finish, last[i - 1], last[i], ring[i], ring[i - 1], uv=uv)
            last = ring
        centre = len(self.vertices)
        self.vertices.append(sum(points, Vector()) / len(points) if crown is None else crown)
        for i in range(len(ring)):
            self._face(key if isinstance(key, str) else key[i], centre, ring[i - 1], ring[i])

    def profile(self, frame, outline, rows, *, wrap=False):
        # Unroll continuous column flutes and turned mouldings. Keep the
        # joining edge one whole number of texture periods from its mate.
        strip = None
        if wrap:
            lengths, heights = [0], [0]
            for i, point in enumerate(outline):
                lengths.append(lengths[-1] + dist(outline[i - 1], point))
            for (y, r, _), (h, s, _) in zip(rows, rows[1:]):
                heights.append(heights[-1] + hypot(h - y, s - r))
            repeats = max(1, round(lengths[-1] * max(r for _, r, _ in rows)))
            strip = [u * repeats / lengths[-1] for u in lengths], heights
        self.stack(((key, [frame @ Vector((r * x, y, r * z)) for x, z in outline])
                    for y, r, key in rows), wrap=strip)

    def emit(self, name, parent, frame):
        mesh('Arcade.' + name, parent, self.vertices, self.faces, self.materials,
             uvs=self.uvs, transform=frame)


def _round(n=36, stretch=1):
    return [(stretch * sin(i * tau / n), cos(i * tau / n)) for i in range(n)]


def _ashlar(rng):
    # The dressed faces are square; old knocks have taken unequal bites out
    # of their arrises. Carry each clipped corner through its moulding.
    corners = []
    for _ in range(4):
        x, z = rng.uniform(.76, .92), rng.uniform(.76, .92)
        corners = [(-1, z), (-x, 1)] + [(b, -a) for a, b in corners]
    return corners


def _foot(work, base):
    # The plinth settles flush against the paving. A low, eased shoulder
    # catches the lantern light instead of a dark undercut at the floor.
    work.profile(base, _ashlar(work.rng), [
        (-.018, .659, 'basalt'), (.017, .667, 'slate'), (.048, .665, 'slate'),
        (.073, .657, 'slate'), (.098, .634, 'slate'), (.115, .621, 'basalt'),
        (.236, .615, 'basalt'), (.256, .619, 'slate'), (.274, .643, 'slate'),
        (.292, .652, 'slate'), (.311, .650, 'slate'), (.334, .633, 'slate'),
        (.349, .606, 'slate')])
    # Torus, scotia, and bronze shoe. Thin pale bedding survives beneath the
    # rain-darkened upper roll, not as a stripe down the shaft.
    work.profile(base, _round(), [
        (.338, .590, 'basalt'), (.364, .610, 'basalt'), (.389, .648, 'slate'),
        (.415, .657, 'slate'), (.451, .648, 'slate'), (.474, .623, 'slate'),
        (.482, .594, 'slate'), (.503, .579, 'basalt'), (.522, .574, 'basalt'),
        (.541, .583, 'basalt'), (.552, .603, 'slate'), (.568, .608, 'marble'),
        (.592, .591, 'slate'), (.602, .564, 'slate'), (.628, .562, 'bronze'),
        (.647, .578, 'brass'), (.685, .578, 'brass'), (.699, .561, 'brass'),
        (.748, .561, 'bronze'), (.773, .575, 'brass'), (.834, .575, 'enamel'),
        (.849, .591, 'brass'), (.881, .591, 'brass'), (.898, .559, 'bronze')], wrap=True)


def _drums(work, base, height):
    # Twelve true concave scoops separated by narrow fillets. Ease the
    # entasis into the neck and dress each bed joint separately.
    outline = []
    for i in range(12):
        for phi, depth in [(-15, 0), (-13, 0), (-11, .006), (-8, .028),
                           (-4, .044), (0, .049), (4, .044), (8, .028),
                           (11, .006), (13, 0)]:
            a = radians(30 * i + phi)
            outline.append(((1 - depth / .5) * sin(a), (1 - depth / .5) * cos(a)))
    # Darker mineral remains in the troughs; the crests are dressed clean.
    troughs = ['slate'] * 4 + ['basalt'] * 4 + ['slate'] * 2
    lower, upper = .883, height - .605
    count = max(1, round((upper - lower) / 1.23))

    def station(t):
        return lower + (upper - lower) * t, .553 - .094 * t + .015 * sin(t * tau / 2)

    for i in range(count):
        y, r = station(i / count)
        top, neck = station((i + 1) / count)
        mid, belly = station((i + .5) / count)
        work.profile(base, outline, [
            (y - .002, r - .016, 'basalt'), (y + .014, r, 'slate'),
            (mid, belly, troughs * 12), (top - .014, neck, troughs * 12),
            (top + .002, neck - .018, 'basalt')], wrap=True)
    if height == 7.42:
        work.profile(base @ move(0, 5.70, 0), _round(48), [
            (-.095, .488, 'bronze'), (-.079, .510, 'brass'), (-.058, .510, 'brass'),
            (-.045, .501, 'bronze'), (.045, .501, 'bronze'), (.058, .510, 'brass'),
            (.079, .510, 'brass'), (.095, .488, 'bronze')], wrap=True)


def _capital(work, seat):
    work.profile(seat, _round(), [
        (-.626, .466, 'bronze'), (-.608, .505, 'brass'), (-.580, .505, 'brass'),
        (-.568, .492, 'bronze'), (-.516, .492, 'enamel'), (-.505, .503, 'brass'),
        (-.479, .503, 'brass'), (-.468, .476, 'bronze'), (-.438, .473, 'basalt'),
        (-.390, .486, 'basalt'), (-.332, .525, 'slate'), (-.285, .579, 'slate'),
        (-.269, .596, 'slate'), (-.236, .596, 'slate'), (-.217, .578, 'basalt')], wrap=True)
    # Four heavy diagonal corbels beneath the corners of the abacus. The
    # intermediate ribs are shallower and terminate on the bell itself.
    for i in range(12):
        diagonal = i % 3 == 0
        frame = seat @ turn(45 + i * 30)
        reach = .749 if diagonal else .622
        shape = [(0, 1), (.75, .82), (1, .52), (.82, 0), (-.82, 0), (-1, .52), (-.75, .82)]
        rows = [(-.483, .056, .515), (-.418, .082, .538), (-.348, .099, reach - .047),
                (-.310, .115, reach - .005), (-.267, .112, reach), (-.222, .105, reach - .021)]
        work.stack(('slate', [frame @ Vector((x * w, h, .425 + z * (d - .425))) for x, z in shape])
                   for h, w, d in rows)
        if diagonal:
            eye = frame @ move(0, -.296, reach) @ turn(90, 'X')
            work.profile(eye, _round(16), [
                (-.042, .068, 'bronze'), (.001, .066, 'bronze'), (.011, .053, 'brass'),
                (.011, .040, 'brass'), (.006, .035, 'bronze'), (.015, .021, 'enamel')])
    work.profile(seat, _ashlar(work.rng), [
        (-.245, .564, 'basalt'), (-.227, .592, 'slate'), (-.206, .592, 'slate'),
        (-.188, .579, 'slate'), (-.172, .579, 'bronze'), (-.156, .606, 'brass'),
        (-.142, .611, 'slate'), (-.070, .611, 'basalt'), (-.056, .626, 'slate'),
        (-.029, .626, 'slate'), (0, .587, 'slate')])


def _polar(angle, radius, z):
    a = radians(angle)
    return Vector((radius * cos(a), radius * sin(a), z))


def _section(inner, outer, half, cut):
    """Eight-cornered section through the springing, in the XZ plane."""
    return [(inner, half - cut), (inner + cut, half), (outer - cut, half), (outer, half - cut),
            (outer, cut - half), (outer - cut, -half), (inner + cut, -half), (inner, cut - half)]


def _bend(work, ring, start, end, key, steps, offset=0):
    work.stack((key, [_polar(start + (end - start) * i / steps, r, z + offset) for r, z in ring])
               for i in range(steps + 1))


def _rib(work, count):
    # A continuous plate carries the thrust into the abacus. Two rolled
    # flanges project past the broken stone, leaving a recessed bronze web.
    end = count * 7 + 2
    _bend(work, _section(4.75, 4.845, .505, .016), -.05, end - .18, 'bronze', count * 4)
    for sign in (-1, 1):
        _bend(work, _section(4.726, 4.866, .100, .022), -.03, end, 'brass', count * 4, sign * .438)
        _bend(work, _section(4.733, 4.772, .017, .006), -.01, end - .32, 'brass', count * 4, sign * .278)
    # Broad bronze saddles bridge the soffit and return onto both cheeks.
    for angle in [1.1, *range(14, count * 7, 14), end - 1.45]:
        _bend(work, _section(4.691, 4.774, .548, .016), angle - .91, angle + .91, 'bronze', 2)
        for side in (-1, 1):
            pad = turn(angle, 'Z') @ move(4.831, 0, side * .533) @ turn(side * 90, 'X')
            work.profile(pad, _round(8, 1.65), [
                (-.109, .080, 'bronze'), (.011, .089, 'bronze'), (.027, .076, 'brass')])
            work.profile(pad, _round(8), [
                (.016, .049, 'bronze'), (.038, .049, 'bronze'), (.051, .035, 'brass')])
            if angle == 14:
                # A cramp on the first full joint above the springer. Its
                # tongue returns to the saddle; dowels bite into both stones.
                shoe = pad @ move(.266, -.056, 0)
                tongue = [(-.223, .055), (.089, .074), (.128, .130), (.188, .130),
                          (.223, .083), (.223, -.083), (.188, -.130), (.128, -.130),
                          (.089, -.074), (-.223, -.055)]
                work.profile(shoe, tongue, [(-.074, .97, 'bronze'), (.003, 1, 'bronze'),
                                            (.016, .90, 'brass'), (.017, .87, 'bronze')])
                for z in (-.076, .076):
                    work.profile(shoe @ move(.157, 0, z), _round(8), [
                        (-.011, .036, 'bronze'), (.026, .036, 'bronze'), (.036, .026, 'brass')])


def _weathering(work, start, end, half, outer, last):
    """Separate overhanging coping. Erode its two lips and spall its crown."""
    # Work in normalized coordinates on the curved stone. Long, shallow
    # flakes break off around a few impacts, not at every tessellation point.
    marks = [(work.rng.uniform(.08, .92), work.rng.uniform(-.9, .9), work.rng.uniform(.013, .032))
             for _ in range(3)]
    marks.extend((work.rng.uniform(.12, .88), side * .94, work.rng.uniform(.023, .040))
                 for side in (-1, 1))
    grit = Random(SEED + round(start * 100))
    scar = [work.rng.uniform(.04, .47) for _ in range(17)]
    courses = []
    heights = []
    for t in (0, .056, .12, .22, .32, .40, .5, .61, .72, .82, .93, 1):
        angle = start + t * (end - start)
        roll = max(0, 1 - min(t, 1 - t) / .12)
        lip = half + .024 - .018 * roll
        high = outer - .023 * roll
        corners = [(5.477, lip - .037), (5.498, lip), (high - .035, lip)]
        section = corners[:]
        keys = ['basalt', 'basalt', 'slate']
        for j in range(17):
            z = 1 - j / 8
            loss = max(depth * max(0, 1 - abs(t - a) * 4.4 - abs(z - b) * 2.4)
                       for a, b, depth in marks)
            # Keep a solid bed beneath the chips. The narrow raised edges
            # and the central field are cut from one stone, not overlaid.
            ridge = .009 if abs(z) > .82 else 0
            cut = loss + work.rng.uniform(-.004, .004)
            z += grit.uniform(-.036, .036) * (1 - abs(z)) * (1 - roll)
            # Run the lip back into a convex arris at each end, so that a
            # single fan closes the bed without folding under the ridge.
            section.append((high + (ridge - cut) * (1 - roll), (lip - .038) * z))
            keys.append('slate')
        section.extend((r, -z) for r, z in reversed(corners))
        keys.extend(('slate', 'slate', 'basalt'))
        ring = []
        for j, (r, z) in enumerate(section):
            chip = scar[min(16, max(0, j - 3))]
            setback = chip * max(0, (t - .72) / .28) if last else 0
            rough = grit.uniform(-.12, .12) * (1 - roll)
            ring.append(_polar(angle - setback + rough, r, z))
        courses.append((keys if t else 'basalt', ring))
        heights.append(radians(angle - start) * outer)
        if t == .5:
            width = [0]
            for j, point in enumerate(section):
                width.append(width[-1] + dist(section[j - 1], point))
    work.stack(courses, split=True, wrap=(width, heights))


def _voussoir(work, i, last):
    """Tapered stones with chipped bed joints and a torn terminal core."""
    start, end = 7 * i, 7 * (i + 1)
    deep = i % 3 == 0
    half = (.50 if deep else .454) + work.rng.uniform(-.009, .009)
    face = 'basalt' if deep and not last else 'slate'
    outline = _section(4.821, 5.497, half, work.rng.uniform(.036, .063))
    ring = []
    for j, (r, z) in enumerate(outline):
        if j % 2 == 0:
            a, b = outline[j - 1]
            for t in (.20, .40, .58, .81):
                ring.append((a + t * (r - a), b + t * (z - b)))
        ring.append((r, z))

    def course(angle, scale=1):
        return [_polar(angle, 5.16 + (r - 5.16) * scale, z * scale) for r, z in ring]

    # A short chipped run on one edge of each cheek widens the bevel
    # locally. The closed lower faces still bear on the course below.
    def bed(angle, direction):
        breaks = (work.rng.randrange(6, 11), work.rng.randrange(18, 23))
        profile = []
        keys = []
        for j, (r, z) in enumerate(ring):
            wear = max(0, 1 - min(abs(j - k) for k in breaks) / 1.7)
            profile.append(_polar(angle + direction * (.30 + .42 * wear),
                                  r, z * (1 - .038 * wear)))
            keys.append('quarry' if wear > .8 and face == 'slate' else 'slate')
        return keys, profile

    rows = [('basalt', course(start - .015, .928)), bed(start, 1), (face, course(start + 3.5))]
    if last:
        # The west cladding shears toward the intrados; the shorter east
        # haunch retains a high off-axis splinter of the exposed core.
        west = i == 5
        spur = 1.6 if west else 5.2
        shift = -.111 if west else .133
        torn = [work.rng.uniform(.12, 2.02) for _ in ring]
        rows.append((face, [_polar(end - chip, r, z) for (r, z), chip in zip(ring, torn)]))
        for scale, reach in ((.82, .13), (.61, .45), (.41, .96)):
            ledge, keys = [], []
            for (r, z), chip in zip(ring, torn):
                slope = (r - 5.16) * (-1 if west else .6) + .28 * z
                depth = reach * spur * (.77 + slope) - chip * .58
                ledge.append(_polar(end + depth, 5.16 + shift * reach + (r - 5.16) * scale,
                                    z * scale + .105 * reach))
                keys.append('quarry' if chip > .72 or reach > .9 else 'slate')
            rows.append((keys, ledge))
        work.stack(rows, crown=_polar(end + spur, 5.16 + shift, .094), split=True)
    else:
        bevel, edge = bed(end, -1)
        rows.extend([(face, edge), (bevel, course(end + .012, .938))])
        work.stack(rows, split=True)
    outer = (5.65 if deep else 5.598) + work.rng.uniform(-.009, .009)
    _weathering(work, start - .01, end - (1.47 if last else .03), half, outer, last)


def _lancet(work, frame, pane):
    """One closed window. The original 82 × 436 mm opening is the rebate."""
    arch = [(-.041, -.218), (.041, -.218), (.041, .130), (.031, .173),
            (0, .218), (-.031, .173), (-.041, .130)]
    # Build in the wall's XY plane. The sill and sloping reveals shield the
    # light at grazing angles, without a floating or double-sided light card.
    work.du = work.dv = 0
    for depth, width, height, finish in [
            (.449, 1.86, 1.11, 'basalt'), (.503, 1.86, 1.11, 'slate'),
            (.505, 1.22, 1.05, 'slate'), (.475, 1, 1, 'basalt')]:
        ring = list(range(len(work.vertices), len(work.vertices) + len(arch)))
        work.vertices.extend(frame @ Vector((x * width, y * height, depth)) for x, y in arch)
        if depth == .449:
            centre = len(work.vertices)
            work.vertices.append(frame @ Vector((0, 0, depth)))
            for j in range(len(ring)):
                work._face(finish, centre, ring[j], ring[j - 1])
        else:
            for j in range(len(ring)):
                work._face(finish, last[j - 1], last[j], ring[j], ring[j - 1])
        last = ring
    centre = len(work.vertices)
    work.vertices.append(frame @ Vector((0, 0, .475)))
    # Three adjacent panes of one low-luminance atlas, bottom to apex.
    uv = [((pane + .5 + x / .082) / 3, .5 + y / .436) for x, y in arch]
    for j in range(len(ring)):
        work._face('watchlight', centre, ring[j - 1], ring[j],
                   uv=[((pane + .5) / 3, .5), uv[j - 1], uv[j]])


def _spire(work, tower, style):
    # Keep the original eave, shoulder and apex exactly. Between them a
    # shallow bell, folded skirt or two-pitch hip breaks the repeated cones.
    skirts = (
        [(1.22, .492, 'slate'), (1.47, .409, 'slate'), (1.51, .419, 'basalt')],
        [(1.18, .506, 'slate'), (1.26, .442, 'slate'), (1.52, .355, 'basalt')],
        [(1.23, .543, 'slate'), (1.46, .372, 'slate'), (1.49, .389, 'basalt')],
    )
    rows = [
        (1.024, .546, 'basalt'), (1.050, .630, 'basalt'), (1.104, .628, 'slate'),
        (1.130, .588, 'slate'), *skirts[style], (1.815, .229, 'slate'),
        (1.860, .210, 'slate'), (1.884, .222, 'basalt'), (2.134, .099, 'slate'),
        (2.258, .059, 'basalt'), (2.302, .075, 'bronze'), (2.354, .042, 'bronze'),
        (2.499, .019, 'basalt')]
    octagon = _round(8)
    work.stack(((key, [tower @ Vector((x * r, h, z * r)) for x, z in octagon])
                for h, r, key in rows), crown=tower @ Vector((0, 2.61, 0)))


def _watchtowers(plaza):
    """One rigid skyline mesh, batched by finish. No new lights or terrain."""
    work = _Masonry(8)
    for side in (-1, 1):
        for i in range(4):
            h = .5 + sin(i * 7.23 + side) * 1.24
            tower = move(side * (6.19 + 2.63 * i), h, -4 * (i % 2))
            work.profile(tower, _round(8), [
                (-14, .73, 'basalt'), (0, .620, 'basalt'), (.128, .724, 'basalt'),
                (.18, .82, 'slate'), (.247, .82, 'slate'), (.267, .794, 'basalt'),
                (.303, .794, 'basalt'), (.333, .82, 'slate'), (.365, .82, 'slate'),
                (.38, .801, 'slate'), (.38, .577, 'slate'), (.409, .546, 'basalt'),
                (.445, .51, 'slate'), (.966, .51, 'basalt'), (.982, .536, 'slate'),
                (1.012, .536, 'basalt'), (1.041, .592, 'basalt')], wrap=True)
            _spire(work, tower, (i + side) % 3)
            for j in range(8):
                corner = tower @ turn(45 * j)
                # Raked brackets under the walk, slender piers at the hips.
                work.profile(corner @ move(0, 0, .618), _round(6), [
                    (-.175, .042, 'basalt'), (-.035, .069, 'basalt'),
                    (.123, .150, 'slate'), (.205, .152, 'basalt')])
                work.profile(corner @ move(0, 0, .499), _round(6), [
                    (.387, .070, 'basalt'), (.466, .047, 'slate'), (.907, .039, 'basalt'),
                    (.978, .068, 'slate'), (1.038, .068, 'basalt')])
                pane = (1, 0, 2, 1, 2, 0, 1, 2)[(j + 3 * i + side) % 8]
                _lancet(work, corner @ turn(22.5) @ move(0, .742, 0), pane)
    work.emit('Watchtowers', plaza, move(0, 0, -17))


def build():
    plaza = node('Arcade.Piazza', transform=turn(15))
    # Each range is fixed masonry. The two arch fragments have separate
    # origins at the focus of their common curvature; no mirrored scales.
    for index, (name, span, z, west, east) in enumerate([
            ('Springers', 5.20, -6.65, 2.58, 2.58),
            ('Outliers', 7.24, -3.33, 3.09, 4.81),
            ('StandardBearers', 5.80, -.20, 7.42, 7.42)]):
        work = _Masonry(index)
        for x, height in [(-span, west), (span, east)]:
            base = move(x, 0, 0)
            _foot(work, base)
            _drums(work, base, height)
            _capital(work, move(x, height, 0))
        work.emit(name, plaza, move(0, 0, z))
    for count, name, yaw in [(6, 'WestHaunch', 180), (4, 'EastHaunch', 0)]:
        work = _Masonry(count)
        _rib(work, count)
        for i in range(count):
            _voussoir(work, i, i == count - 1)
        work.emit(name, plaza, move(0, 2.58, -6.65) @ turn(yaw))
    _watchtowers(plaza)
