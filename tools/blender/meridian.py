"""The Sun Archive meridian, in metres. Replaces observatory.cpp:148–166.

The dial turns about local Y. Angle zero is the foot of the instrument;
positive angles carry +Z to +X. All 144 stations are cut on both faces.
"""
from math import acos, cos, hypot, sin, tau

from mathutils import Matrix, Vector

from atelier import lathe, mesh, move, node, turn


_RADIUS = 1.85
_STATIONS = 144


class _Parts:
    """Index fixed ornaments together; no node or draw per graduation/rivet."""

    def __init__(self):
        self.vertices = []
        self.faces = []
        self.finishes = []
        self.uv = {}

    def vertex(self, frame, x, y, z):
        self.vertices.append(frame @ Vector((x, y, z)))
        return len(self.vertices) - 1

    def face(self, finish, *indices):
        self.finishes.append(finish)
        self.faces.append(indices)

    def join(self, lower, upper, finish):
        # Each cross section runs from +Z towards +X, or ends on the axis.
        for i in range(max(len(lower), len(upper))):
            if len(lower) == 1:
                self.face(finish, lower[0], upper[i], upper[i - 1])
            elif len(upper) == 1:
                self.face(finish, lower[i - 1], lower[i], upper[0])
            else:
                self.face(finish, lower[i - 1], lower[i], upper[i], upper[i - 1])

    def stamp(self, frame, sides, profile, *, stretch=1):
        """Faceted press work. Each (radius, height, finish) ends a facet."""
        base, *steps = profile
        lower = [self.vertex(frame, 0, base, 0)]
        for r, h, finish in steps:
            upper = [self.vertex(frame, r * stretch * sin(tau * i / sides), h, r * cos(tau * i / sides))
                     for i in range(sides if r else 1)]
            self.join(lower, upper, finish)
            lower = upper

    def emit(self, name, parent):
        obj = mesh(name, parent, self.vertices, self.faces, self.finishes)
        if self.uv:
            # Inset stones need their own continuous charts; leave the machined
            # parts on the standard metric projection, in the same draw batches.
            coords = obj.data.uv_layers.active.data
            for loop in obj.data.loops:
                if loop.vertex_index in self.uv:
                    coords[loop.index].uv = self.uv[loop.vertex_index]


def _case(dial):
    # From the convex outer spine, over a pair of rolled rails and the enamel
    # bed, to the bright inner reveal. Mirror this half section axially.
    section = [
        (1.955, 0, None), (1.951, .041, 'brass'), (1.944, .047, 'bronze'),
        (1.944, .053, 'bronze'), (1.956, .060, 'gold'), (1.961, .066, 'gold'),
        (1.961, .082, 'brass'), (1.958, .088, 'gold'), (1.952, .092, 'gold'),
        (1.934, .092, 'gold'), (1.929, .089, 'gold'), (1.925, .082, 'brass'),
        (1.925, .073, 'bronze'), (1.775, .073, 'bronze'), (1.775, .082, 'bronze'),
        (1.771, .089, 'brass'), (1.766, .092, 'gold'), (1.748, .092, 'gold'),
        (1.742, .088, 'gold'), (1.739, .082, 'gold'), (1.739, .065, 'gold'),
        (1.746, .057, 'gold'), (1.753, .055, 'bronze'), (1.753, .048, 'bronze'),
        (1.747, .043, 'brass'), (1.743, 0, 'gold'),
    ]
    front = [(r, h) for r, h, _ in section]
    finishes = [key for _, _, key in section[1:]]
    lathe('Meridian.RolledCase', dial, front + [(r, -h) for r, h in reversed(front[:-1])],
          finishes + finishes[::-1], sides=_STATIONS)


def _scale(parts, frame, tick_width):
    """Continuous enamel insert. The gold lies *inside* diamond-shaped cuts."""
    rows = []
    for i in range(2 * _STATIONS):
        angle = tau * i / (2 * _STATIONS)
        rows.append([parts.vertex(frame, r * sin(angle), h, r * cos(angle)) for r, h in (
            (1.774, .0805), (_RADIUS, .0805), (1.926, .0805), (1.926, .070), (1.774, .070))])
    for i, a in enumerate(rows):
        b = rows[(i + 1) % len(rows)]
        for j in (2, 3, 4):
            k = (j + 1) % 5
            parts.face('enamel', a[j], a[k], b[k], b[j])

    for i in range(_STATIONS):
        left, middle, right = rows[2 * i - 1], rows[2 * i], rows[2 * i + 1]
        if i % 18 == 0:  # A through-pin and a jewel replace this division.
            for a, b in ((left, middle), (middle, right)):
                for j in (0, 1):
                    parts.face('enamel', a[j], a[j + 1], b[j + 1], b[j])
            continue
        seat = frame @ turn(i * 360 / _STATIONS) @ move(0, 0, _RADIUS)
        half = (.147 if i % 3 == 0 else .074) / 2
        corners = [(0, -half), (-tick_width / 2, 0), (0, half), (tick_width / 2, 0)]
        rim = [parts.vertex(seat, x, .0805, z) for x, z in corners]
        bed = [parts.vertex(seat, x * .88, .0775, z * .94) for x, z in corners]
        crest = parts.vertex(seat, 0, .080, 0)
        edges = (middle[0], left[1], middle[2], right[1])
        ends = (left[0], left[2], right[2], right[0])
        for j in range(4):
            k = (j + 1) % 4
            parts.face('enamel', edges[j], ends[j], rim[j])
            parts.face('enamel', ends[j], rim[k], rim[j])
            parts.face('enamel', ends[j], edges[k], rim[k])
            parts.face('brass', rim[j], rim[k], bed[k], bed[j])
            parts.face('gold', bed[j], bed[k], crest)


def _needle(parts, frame, length, *, flat_foot=False):
    # A single double-faced compass point. Flute each arris before it tapers
    # to the tip. The original 270 mm span and 148 mm relief meet the bezel.
    quarter = [(.014, .130), (.026, .121), (.045, .110), (.126, .014)]
    finish = ('gold', 'bronze', 'gold', 'gold', 'brass')
    tips = {-1: parts.vertex(frame, 0, 0, -length / 2),
            1: parts.vertex(frame, 0, 0, 0 if flat_foot else length / 2)}
    shoulders = {sx: parts.vertex(frame, sx * .135, 0, 0) for sx in (-1, 1)}
    ridges = {sy: parts.vertex(frame, 0, sy * .148, 0) for sy in (-1, 1)}
    for sx in (-1, 1):
        for sy in (-1, 1):
            contour = [ridges[sy]]
            contour.extend(parts.vertex(frame, sx * x, sy * y, 0) for x, y in quarter)
            contour.append(shoulders[sx])
            for end, tip in tips.items():
                for i, (a, b) in enumerate(zip(contour, contour[1:])):
                    edge = (b, a) if sx * sy * end > 0 else (a, b)
                    parts.face(finish[i], *edge, tip)


def _rose(parts, frame):
    # Stagger each tier by half a facet. One radial UV chart spans the entire
    # crown, including the steep teal girdle, without a longitude seam.
    def point(r, h, angle, uv_radius):
        x, z = sin(angle), cos(angle)
        index = parts.vertex(frame, r * x, h, r * z)
        parts.uv[index] = (.5 + uv_radius * z, .5 + uv_radius * x)
        return index

    lower = [point(0, .149, 0, 0)]
    for r, h, uv_radius in ((.078, .155, .44), (.078, .175, .38)):
        upper = [point(r, h, tau * i / 8, uv_radius) for i in range(8)]
        parts.join(lower, upper, 'enamel')
        lower = upper
    tiers = [(.063, .186, .29, 'enamel'), (.043, .202, .19, 'turquoise'),
             (.024, .209, .11, 'turquoise')]
    for step, (r, h, uv_radius, finish) in enumerate(tiers, 1):
        upper = [point(r, h, tau * (i + step / 2) / 8, uv_radius) for i in range(8)]
        for i in range(8):
            parts.face(finish, lower[i - 1], lower[i], upper[i - 1])
            parts.face(finish, lower[i], upper[i], upper[i - 1])
        lower = upper
    parts.join(lower, [point(0, .211, 0, 0)], 'turquoise')


def _bezel(parts, frame):
    # Dark pressed shoulder, flared knuckle and gold retaining lip.
    # Shanks of the four little clinch pins terminate in the lip.
    parts.stamp(frame, 16, [
        .071, (.124, .071, 'bronze'), (.129, .092, 'bronze'), (.124, .100, 'gold'),
        (.112, .107, 'brass'), (.112, .131, 'bronze'), (.118, .139, 'gold'),
        (.118, .149, 'brass'), (.112, .163, 'gold'), (.105, .168, 'gold'),
        (.084, .168, 'brass'), (.080, .172, 'gold'), (.073, .172, 'gold'),
        (0, .159, 'bronze'),
    ])
    _rose(parts, frame)
    for i in range(4):
        pin = frame @ turn(45 + i * 90) @ move(0, .168, .094)
        parts.stamp(pin, 8, [-.005, (.008, -.005, 'bronze'), (.008, .002, 'bronze'),
                             (.005, .005, 'gold'), (0, .006, 'gold')])


def _inlay(parts, frame):
    # Non-cardinal stations are low, non-luminous enamel plugs, not bearings.
    parts.stamp(frame, 12, [
        .072, (.098, .072, 'bronze'), (.098, .097, 'bronze'), (.089, .105, 'brass'),
        (.082, .126, 'brass'), (.075, .132, 'gold'), (.057, .132, 'bronze'),
        (.052, .136, 'gold'), (.042, .149, 'enamel'), (0, .153, 'enamel'),
    ])


def _cartouche(parts, frame):
    """Enamel maker's leaves on the spine of each eighth of the hoop."""
    parts.stamp(frame, 4, [
        -.014, (.045, -.014, 'bronze'), (.045, .001, 'bronze'), (.039, .005, 'gold'),
        (.031, .005, 'gold'), (.027, .002, 'bronze'), (0, .005, 'enamel'),
    ], stretch=3.1)
    parts.stamp(frame, 12, [
        -.004, (.021, -.004, 'bronze'), (.021, .007, 'bronze'),
        (.016, .011, 'gold'), (.012, .013, 'gold'), (0, .013, 'brass'),
    ])


def _hinge(parts, frame):
    # Three knuckles on a common pin above the joint of two chased covers.
    # Axis parallel to the dial axle. Both leaves are riveted to the spine.
    parts.stamp(frame, 12, [
        -.050, (.010, -.048, 'brass'), (.016, -.044, 'gold'), (.016, -.021, 'brass'),
        (.011, -.018, 'bronze'), (.011, -.015, 'bronze'), (.017, -.012, 'gold'),
        (.017, .012, 'gold'), (.011, .015, 'gold'), (.011, .018, 'bronze'),
        (.016, .021, 'bronze'), (.016, .044, 'brass'), (.010, .048, 'gold'), (0, .050, 'brass'),
    ])
    for sign in (-1, 1):
        leaf = frame @ move(sign * .034, 0, 0) @ turn(90, 'X')
        parts.stamp(leaf, 8, [-.009, (.030, -.009, 'bronze'), (.030, .004, 'bronze'),
                              (.024, .008, 'brass'), (0, .008, 'brass')], stretch=1.24)
        parts.stamp(leaf, 8, [.005, (.010, .005, 'bronze'), (.010, .011, 'gold'),
                              (0, .015, 'gold')])


def _shoe(parts, frame):
    # Only the two circular segments bear on the shrine thrust pads. Leave a
    # 262 mm slot right through the turntable for the passing 184 mm rails.
    lower = [parts.vertex(frame, 0, -.012, .165)]
    for r, h, key in ((.211, -.012, 'bronze'), (.211, .003, 'bronze'), (.265, .009, 'bronze'),
                      (.265, .021, 'bronze'), (.260, .027, 'brass'), (.253, .031, 'bronze')):
        arc = acos(.131 / r)
        upper = [parts.vertex(frame, r * sin(a), h, r * cos(a))
                 for a in (arc * (i / 12 - 1) for i in range(25))]
        parts.join(lower, upper, key)
        lower = upper
    parts.join(lower, [parts.vertex(frame, 0, .031, .165)], 'bronze')


def _ear(parts, frame):
    # Section normal to the pin: flared foot, half-round crown and a through
    # bore. Here +Z points down towards the thrust shoe and +Y along the axle.
    foot = [(0, .103), (.055, .103), (.107, .103), (.137, .103),
            (.137, .088), (.118, .056), (.109, .026)]
    crown = [(.108 * cos(tau * i / 32), -.108 * sin(tau * i / 32)) for i in range(17)]
    outline = foot + crown + [(-x, z) for x, z in reversed(foot[1:])]
    bore = [(x * .064 / hypot(x, z), z * .064 / hypot(x, z)) for x, z in outline]
    back = lower = [parts.vertex(frame, x, .146, z) for x, z in bore]
    for section, scale, h, key in ((outline, .91, .146, 'bronze'), (outline, 1, .156, 'brass'),
                                   (outline, 1, .204, 'bronze'), (outline, .91, .214, 'brass'),
                                   (bore, 1, .214, 'bronze')):
        upper = [parts.vertex(frame, x * scale, h, z * scale) for x, z in section]
        parts.join(lower, upper, key)
        lower = upper
    parts.join(lower, back, 'bronze')

    # Fixed, bored sleeve. Only the narrow turned edge picks up the light.
    circle = [(sin(tau * i / 32), cos(tau * i / 32)) for i in range(32)]
    first = lower = [parts.vertex(frame, .051 * x, .138, .051 * z) for x, z in circle]
    for r, h, key in ((.070, .138, 'bronze'), (.070, .147, 'brass'), (.064, .148, 'bronze'),
                      (.064, .212, 'bronze'), (.086, .213, 'bronze'), (.088, .225, 'brass'),
                      (.082, .231, 'gold'), (.072, .231, 'bronze'), (.065, .235, 'bronze'),
                      (.051, .235, 'bronze')):
        upper = [parts.vertex(frame, r * x, h, r * z) for x, z in circle]
        parts.join(lower, upper, key)
        lower = upper
    parts.join(lower, first, 'bronze')


def _support(azimuth):
    swivel = node('Meridian.Swivel', azimuth, move(0, -1.92, 0))
    axle = move(0, .125, 0) @ turn(90, 'X')
    yoke = _Parts()
    for side in (turn(0), turn(180)):
        _shoe(yoke, side)
        _ear(yoke, side @ axle)
    yoke.emit('Meridian.SplitYoke', swivel)

    # The shaft runs between the two blue caps. Parent the instrument to the
    # true pin at 1.605 m; the split yoke remains rigid with the 1.48 m seat.
    pivot = node('Meridian.Trunnion', swivel, axle)
    section = [
        (.050, 0, None), (.050, .088, 'bronze'), (.068, .089, 'brass'),
        (.068, .099, 'brass'), (.050, .105, 'bronze'), (.050, .236, 'bronze'),
        (.063, .237, 'bronze'), (.063, .247, 'brass'), (.057, .254, 'gold'),
        (.048, .254, 'brass'), (.047, .265, 'turquoise'), (.037, .276, 'turquoise'),
        (0, .280, 'turquoise'),
    ]
    half = [(r, h) for r, h, _ in section]
    keys = [key for _, _, key in section[1:]]
    lathe('Meridian.Axle', pivot, [(r, -h) for r, h in half[:0:-1]] + half,
          keys[::-1] + keys, sides=24)
    return node('Meridian.Dial', pivot, move(0, 0, -1.795))


def build(tick_width):
    azimuth = node('Meridian.Azimuth', transform=move(0, 3.4, 0) @ turn(15) @ turn(-23))
    dial = _support(azimuth)
    _case(dial)
    scale, needles, settings, spine = _Parts(), _Parts(), _Parts(), _Parts()
    for side in (turn(0), turn(180, 'Z')):
        _scale(scale, side, tick_width)
        for i in range(1, 8):
            setting = _inlay if i % 2 else _bezel
            setting(settings, side @ turn(i * 45) @ move(0, 0, _RADIUS))
    # The north-facing half of the foot index stops inside the rail. Nothing
    # projects below the hoop into the seat or across the two running gaps.
    _needle(needles, move(0, 0, 1.78) @ Matrix.Diagonal((.76, .51, 1, 1)), .58, flat_foot=True)
    for i in range(8):
        if i:
            frame = turn(i * 45) @ move(0, 0, _RADIUS)
            if i % 2:
                frame = frame @ Matrix.Diagonal((.80, .75, .80, 1))
            _needle(needles, frame, .46 if i % 2 else .72)
        _hinge(spine, turn(i * 45 + 22.5) @ move(0, 0, 1.955))
        for offset in (15, 30):
            _cartouche(spine, turn(i * 45 + offset) @ move(0, 0, 1.955) @ turn(90, 'X'))
    scale.emit('Meridian.Champleve', dial)
    needles.emit('Meridian.CompassPoints', dial)
    settings.emit('Meridian.JewelBearings', dial)
    spine.emit('Meridian.Spine', dial)
