"""The two suspended gimbals and the light of the Sun Archive, in metres.

Replaces observatory.cpp:168–192. All frames are right-handed, +Y up before
inclination, +Z the zero of longitude. The two trunnion pairs lie on the actual
intersections of the three dial planes, not on a view-dependent diameter.
"""
from math import atan2, cos, radians, sin, tau

from mathutils import Vector, geometry

from atelier import lathe, mesh, move, node, turn


_UP = Vector((0, 1, 0))
_ECLIPTIC = turn(32, 'Z') @ turn(34, 'X')
_ORBIT = turn(-36, 'Z') @ turn(30, 'X')
_MERIDIAN = turn(-23) @ turn(90, 'X')


class _Work:
    """Fixed pieces on a common spindle, grouped by finish at export."""

    def __init__(self):
        self.vertices = []
        self.faces = []
        self.keys = []
        self.uvs = []
        self.normals = []

    def point(self, p):
        self.vertices.append(p)
        return len(self.vertices) - 1

    def face(self, key, indices, uv=None, normals=None):
        self.keys.append(key)
        self.faces.append(indices)
        if uv is not None:
            self.uvs.append(uv)
        if normals is not None:
            self.normals.append(normals)

    def emit(self, name, parent):
        mesh('Orbits.' + name, parent, self.vertices, self.faces, self.keys,
             uvs=self.uvs or None, normals=self.normals or None, smooth=bool(self.normals))

    def join(self, a, b, key):
        # Each ring winds CCW about the extrusion axis. Collapse the end grain
        # to a fan of real triangles if either cross-section comes to a point.
        for i in range(max(len(a), len(b))):
            if len(a) == 1:
                self.face(key, (a[0], b[i], b[i - 1]))
            elif len(b) == 1:
                self.face(key, (a[i - 1], a[i], b[0]))
            else:
                self.face(key, (a[i - 1], a[i], b[i], b[i - 1]))

    def press(self, frame, sides, section):
        """Faceted turned fittings. Each new point names the preceding facet."""
        base, *steps = section
        lower = [self.point(frame @ Vector((0, base, 0)))]
        for r, h, key in steps:
            upper = [self.point(frame @ Vector((r * sin(a), h, r * cos(a))))
                     for a in (i * tau / sides for i in range(sides if r else 1))]
            self.join(lower, upper, key)
            lower = upper

    def leaf(self, frame, key, sections):
        """A chased lancet: spine along +Z, with relief to both sides."""
        lower = None
        for z, y, half, rise in sections:
            cross = [(0, y)] if not half else [(0, y + rise), (-half, y), (0, y - rise), (half, y)]
            upper = [self.point(frame @ Vector((x, h, z))) for x, h in cross]
            if lower:
                self.join(lower, upper, key)
            lower = upper


def _sphere(work, center, radius, sides, key):
    """Shared poles, exact spherical normals, independent seam and pole UVs."""
    rows = sides // 2
    rings = []
    for j in range(rows + 1):
        a = tau / 2 * (j / rows - .5)
        rings.append([work.point(center + radius * Vector((cos(a) * sin(b), sin(a), cos(a) * cos(b))))
                      for b in (i * tau / sides for i in range(sides if 0 < j < rows else 1))])
    for j, (a, b) in enumerate(zip(rings, rings[1:])):
        low, high = j / rows, (j + 1) / rows
        for i in range(sides):
            t = (i + 1) % sides
            u, w = i / sides, (i + 1) / sides
            if j == 0:
                face = a[0], b[t], b[i]
                uv = ((u + w) / 2, low), (w, high), (u, high)
            elif j == rows - 1:
                face = a[i], a[t], b[0]
                uv = (u, low), (w, low), ((u + w) / 2, high)
            else:
                face = a[i], a[t], b[t], b[i]
                uv = (u, low), (w, low), (w, high), (u, high)
            work.face(key, face, uv, [(work.vertices[k] - center).normalized() for k in face])


def _ecliptic_case(parent):
    # One polished reveal on the outside arris. Run the broad axial face
    # straight through to its satin return: no second line catching the light.
    half = [
        (1.581, 0, None), (1.581, .086, 'bronze'), (1.591, .086, 'bronze'),
        (1.596, .0905, 'brass'), (1.6025, .097, 'satin'), (1.6025, .117, 'satin'),
        (1.599, .124, 'gold'), (1.592, .1275, 'gold'), (1.511, .1275, 'satin'),
        (1.502, .124, 'satin'), (1.4975, .117, 'satin'), (1.4975, .099, 'brass'),
        (1.501, .093, 'brass'), (1.510, .088, 'brass'), (1.513, .082, 'bronze'),
        (1.513, .074, 'bronze'), (1.510, .068, 'brass'), (1.510, 0, 'satin'),
    ]
    profile = [(r, h) for r, h, _ in half]
    finish = [key for _, _, key in half[1:]]
    lathe('Orbits.Ecliptic', parent, profile + [(r, -h) for r, h in profile[-2::-1]],
          finish + finish[::-1], sides=144)


def _graduations(parent):
    """72 sealed champlevé cells, each third a broad enamel-edged hour."""
    work = _Work()
    count = 72
    step = tau / count
    # Reuse the boundary vertices of neighbouring cells, including the back.
    def row(angle):
        return [work.point(Vector((r * sin(angle), y, r * cos(angle)))) for y, r in (
            (-.087, 1.590), (0, 1.590), (.087, 1.590), (.087, 1.579), (-.087, 1.579))]

    rows = [row(i * step / 2) for i in range(2 * count)]
    for i, left in enumerate(rows):
        right = rows[(i + 1) % len(rows)]
        for j in (2, 3, 4):
            k = (j + 1) % 5
            work.face('bronze', (left[j], right[j], right[k], left[k]))

    for i in range(count):
        l, m, r = rows[2 * i - 1], rows[2 * i], rows[2 * i + 1]
        border = [m[0], r[0], r[1], r[2], m[2], l[2], l[1], l[0]]
        major = i % 3 == 0
        width, length = (.038, .082) if major else (.016, .059)
        outline = [(0, -1), (.48, -.32), (1, 0), (.48, .32),
                   (0, 1), (-.48, .32), (-1, 0), (-.48, -.32)]
        # The shoulder rolls down into a dark well. The polished ridge stays
        # below the field even at the centre, so no floating decals at grazing angles.
        frame = turn(i * 5)
        for scale, depth, key in ((1, 1.590, 'satin'), (.89, 1.584, 'bronze'),
                                  (.75, 1.585, 'enamel' if major else 'brass')):
            inset = []
            for x, y in outline:
                a = width * x * scale / 1.590
                local = Vector((depth * sin(a), length * y * scale, depth * cos(a)))
                inset.append(work.point(frame @ local))
            work.join(border, inset, key)
            border = inset
        work.join(border, [work.point(frame @ Vector((0, 0, 1.589)))], 'gold')

    # Run the brush grain uninterrupted around the strip. Unwrap across the
    # cut longitude before scaling to ten tiles. Only the satin field is smooth.
    for face, key in zip(work.faces, work.keys):
        points = [work.vertices[k] for k in face]
        us = [atan2(p.x, p.z) / tau for p in points]
        if max(us) - min(us) > .5:
            us = [u % 1 for u in us]
        if all(p.y == points[0].y for p in points):
            work.uvs.append([(p.x, p.z) for p in points])
        else:
            work.uvs.append([(10 * u, p.y) for u, p in zip(us, points)])
        if key == 'satin':
            work.normals.append([Vector((p.x, 0, p.z)).normalized() for p in points])
        else:
            work.normals.append([geometry.normal(points)] * len(points))
    work.emit('InlaidHours', parent)


def _palmettes(work):
    # A quieter, wider cadence on the inside: two sprays of three leaves
    # mounted under a common garniture. Leave the intervening brass bare.
    for i in range(12):
        face = turn(i * 30) @ move(0, 0, 1.510) @ turn(-90, 'X')
        for side in (-90, 90):
            for angle in (-24, 0, 24):
                length = .175 if not angle else .121
                leaf = face @ turn(side + angle)
                work.leaf(leaf, 'brass', [(.018, -.002, 0, 0), (.051, .001, .009, .008),
                                         (.076, .002, .016, .011), (.096, .003, .012, .008),
                                         (length, .007 if not angle else .003, 0, 0)])
        work.press(face, 8, [-.009, (.042, -.009, 'bronze'), (.042, .005, 'bronze'),
                             (.036, .011, 'satin'), (.025, .011, 'satin'), (.021, .009, 'bronze'),
                             (.017, .014, 'enamel'), (0, .017, 'enamel')])


def _rail(work, begin, end, section):
    """A capped arc between jewel collets; brushed along the run of the rail."""
    steps = 20
    angles = [radians(begin + (end - begin) * i / steps) for i in range(steps + 1)]
    radial = [Vector((sin(a), 0, cos(a))) for a in angles]
    rows = [[work.point(d * r + _UP * h) for r, h, _ in section] for d in radial]
    for i, row in ((0, rows[0]), (-1, rows[-1][::-1])):
        n = _UP.cross(radial[i]) * (-1 if not i else 1)
        center = work.point(sum((work.vertices[k] for k in row), Vector()) / len(row))
        for j, tip in enumerate(row):
            face = center, row[j - 1], tip
            uv = [(radial[i].dot(work.vertices[v]), work.vertices[v].y) for v in face]
            work.face('bronze', face, uv, [n] * 3)
    v = 0
    for j, (r, h, key) in enumerate(section):
        last_r, last_h, _ = section[j - 1]
        dr, dy = r - last_r, h - last_h
        length = (dr * dr + dy * dy) ** .5
        normals = [(d * dy - _UP * dr) / length for d in radial]
        for i, (a, b) in enumerate(zip(rows, rows[1:])):
            u, w = r * angles[i], r * angles[i + 1]
            work.face(key, (a[j - 1], b[j - 1], b[j], a[j]),
                      ((u, v), (w, v), (w, v + length), (u, v + length)),
                      (normals[i], normals[i + 1], normals[i + 1], normals[i]))
        v += length


def _jewel(work, seat, large):
    # A broad ferrule ties both rails to the large enamel moon. The smaller
    # gilded moon has a narrow enamel belt and no climbing leaves.
    if large:
        section = [
            -.029, (.119, -.029, 'brass'), (.126, -.033, 'gold'), (.130, -.031, 'gold'),
            (.134, -.022, 'gold'), (.134, -.016, 'gold'), (.131, -.012, 'brass'),
            (.131, .012, 'bronze'), (.134, .016, 'brass'), (.134, .022, 'gold'),
            (.130, .031, 'gold'), (.126, .033, 'gold'), (.119, .029, 'gold'), (0, .029, 'brass'),
        ]
    else:
        section = [
            -.022, (.073, -.022, 'brass'), (.084, -.031, 'gold'), (.093, -.031, 'gold'),
            (.097, -.024, 'brass'), (.097, -.016, 'gold'), (.094, -.011, 'brass'),
            (.094, .011, 'enamel'), (.097, .016, 'brass'), (.097, .024, 'gold'),
            (.093, .031, 'brass'), (.084, .031, 'gold'), (.073, .022, 'gold'), (0, .022, 'brass'),
        ]
    work.press(seat, 32 if large else 24, section)
    if not large:
        return
    for side in (seat, seat @ turn(180, 'Z')):
        for i in range(4):
            claw = side @ turn(45 + i * 90) @ turn(-90, 'X') @ turn(180, 'Z')
            work.leaf(claw, 'satin', [(.017, .118, 0, 0), (.033, .116, .021, .012),
                                      (.053, .107, .014, .010), (.077, .089, 0, 0)])
        # Little star-shaped pole cap seen from either side of the gimbal.
        for i in range(4):
            work.leaf(side @ turn(i * 90), 'satin', [(.013, .115, 0, 0), (.026, .116, .011, .007),
                                                     (.054, .104, 0, 0)])
        work.press(side, 12, [.103, (.023, .111, 'bronze'), (.024, .118, 'brass'),
                              (.020, .122, 'satin'), (.013, .122, 'satin'), (0, .126, 'satin')])


def _satellites(parent):
    rails, settings, moons = _Work(), _Work(), _Work()
    rim = [
        (1.268, -.0295, 'satin'), (1.312, -.0295, 'satin'), (1.3175, -.024, 'gold'),
        (1.3175, -.014, 'brass'), (1.3175, .014, 'bronze'), (1.3175, .024, 'brass'),
        (1.312, .0295, 'gold'), (1.268, .0295, 'satin'), (1.2625, .024, 'satin'),
        (1.2625, -.024, 'brass'),
    ]
    wire = [
        (1.162, -.013, 'satin'), (1.178, -.013, 'brass'), (1.1815, -.009, 'satin'),
        (1.1815, .009, 'brass'), (1.178, .013, 'satin'), (1.162, .013, 'brass'),
        (1.1585, .009, 'satin'), (1.1585, -.009, 'brass'),
    ]
    for i in range(8):
        large = i % 2 == 0
        angle = 22 + i * 45
        seat = turn(angle) @ move(0, 0, 1.23)
        _sphere(moons, seat.translation, .118 if large else .078, 40 if large else 32,
                'enamel' if large else 'gold')
        _jewel(settings, seat, large)
        # Terminate both arc ends *inside* the respective cast sockets.
        start, stop = (3.85, 1.05) if large else (1.05, 3.85)
        for profile in (rim, wire):
            _rail(rails, angle + start, angle + 45 - stop, profile)
    rails.emit('TwinRails', parent)
    settings.emit('Collets', parent)
    moons.emit('Moons', parent)


def _gimbal(parent, name, outer, inner, start, end):
    """A stationary blind socket and a movable pin at each end of local Y."""
    axis = (outer @ _UP).cross(inner @ _UP).normalized()
    bearing = _UP.rotation_difference(outer.transposed() @ axis).to_matrix().to_4x4()
    pivot = node('Orbits.' + name + 'Pivot', parent, bearing)
    sockets, pins = _Work(), _Work()
    for side in (turn(0), turn(180, 'Z')):
        # The stationary shoulder seats 17 mm into the parent rim. Its
        # patinated sleeve carries a single burnished ring at the mouth.
        sockets.press(bearing @ side @ move(0, end, 0), 32, [
            -.006, (.032, -.006, 'bronze'), (.032, -.066, 'bronze'),
            (.036, -.070, 'bronze'), (.048, -.070, 'satin'), (.053, -.065, 'gold'),
            (.053, -.052, 'gold'), (.049, -.048, 'satin'), (.049, -.036, 'bronze'),
            (.054, -.027, 'bronze'), (.067, -.023, 'satin'), (.072, -.016, 'bronze'),
            (.072, .017, 'bronze'), (0, .017, 'bronze'),
        ])
        # A narrow foot clears the adjoining hour cuts, flaring to a broad
        # thrust collar above them. The 60 mm pin runs in a 64 mm blind bore.
        pins.press(side, 32, [
            start - .013, (.040, start - .013, 'bronze'), (.040, start + .003, 'bronze'),
            (.053, start + .007, 'bronze'), (.058, start + .013, 'satin'),
            (.058, start + .027, 'bronze'), (.054, start + .032, 'satin'),
            (.041, start + .036, 'satin'), (.038, start + .041, 'bronze'),
            (.038, start + .047, 'bronze'), (.030, start + .051, 'satin'),
            (.030, end - .015, 'satin'), (0, end - .015, 'bronze'),
        ])
    sockets.emit(name + 'Sockets', parent)
    pins.emit(name + 'Pins', pivot)
    return node('Orbits.' + name + 'Frame', pivot, bearing.transposed() @ outer.transposed() @ inner)


def _luminary(parent):
    sun = _Work()
    _sphere(sun, Vector((0, 0, 0)), .52, 112, 'sun')
    sun.emit('Photosphere', parent)
    halo = node('Orbits.Corona', parent, turn(82, 'X'))
    lathe('Orbits.Nimbus', halo, [
        (.622, -.0045), (.625, -.0075), (.635, -.0075), (.638, -.0045),
        (.638, .0045), (.635, .0075), (.625, .0075), (.622, .0045), (.622, -.0045),
    ], 'amber', sides=160)
    flames = _Work()
    for i in range(32):
        length = (.38, .091, .20, .091)[i % 4]
        ray = turn(11.25 * i) @ move(0, 0, .69)
        # Detached glints of light retain the negative space around the hoop.
        # The longest rays flare near the base, then draw out to a fine point.
        flames.leaf(ray, 'amber', [(0, 0, 0, 0), (.32 * length, 0, .022, .017),
                                   (.53 * length, 0, .018, .020), (length, 0, 0, 0)])
    flames.emit('Sunbursts', halo)


def build():
    center = node('Orbits.Solstice', transform=move(0, 3.4, 0) @ turn(15))
    fixed = node('Orbits.MeridianSeat', center, _MERIDIAN)
    ecliptic = _gimbal(fixed, 'Ecliptic', _MERIDIAN, _ECLIPTIC, 1.590, 1.743)
    _ecliptic_case(ecliptic)
    _graduations(ecliptic)
    chasing = _Work()
    _palmettes(chasing)
    chasing.emit('Palmettes', ecliptic)
    orbit = _gimbal(ecliptic, 'Lunar', _ECLIPTIC, _ORBIT, 1.353, 1.510)
    _satellites(orbit)
    _luminary(center)
