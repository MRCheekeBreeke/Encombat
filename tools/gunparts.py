"""Detailed firearm part library (v2) for Encombat weapon models.

Weapon space: +X right, +Y up, -Z forward (the barrel points down -Z); origin at the
receiver centre; units are metres.

Every part is emitted through a `Mesh` accumulator which files the triangles into one
bank per material. A bank becomes an .emd submesh with its own tiling texture, so a gun
is not a single flat grey blob any more: steel, parkerised finish, blued steel, polymer,
tan polymer, walnut, camo and rubber each carry their own procedural texture.
"""
import math
import meshgen as mg

# material key -> (texture, vertex colour, uv scale)
MATS = {
    'steel':  ('tex/gun_steel.etx',       (0.78, 0.79, 0.83), 3.6),
    'park':   ('tex/gun_steel.etx',       (0.34, 0.35, 0.39), 3.6),
    'blued':  ('tex/gun_blued.etx',       (0.86, 0.88, 0.95), 3.6),
    'poly':   ('tex/gun_polymer.etx',     (0.78, 0.78, 0.80), 4.4),
    'dark':   ('tex/gun_polymer.etx',     (0.30, 0.31, 0.33), 4.4),
    'tan':    ('tex/gun_polymer_tan.etx', (0.86, 0.84, 0.80), 4.4),
    'wood':   ('tex/gun_wood.etx',        (0.92, 0.88, 0.84), 3.0),
    'camo':   ('tex/gun_camo.etx',        (0.90, 0.90, 0.88), 3.4),
    'rubber': ('tex/rubber_dark.etx',     (0.80, 0.80, 0.82), 6.0),
    'brass':  ('tex/gun_steel.etx',       (0.98, 0.80, 0.36), 6.0),
    'lens':   ('tex/glass_dark.etx',      (0.80, 1.25, 1.70), 2.0),
    # hands / clothing
    'skin':      ('tex/skin.etx',         (1.00, 1.00, 1.00), 5.0),
    'skin_tan':  ('tex/skin.etx',         (1.06, 0.98, 0.90), 5.0),
    'skin_dark': ('tex/skin.etx',         (0.74, 0.70, 0.66), 5.0),
    'glove':     ('tex/glove_black.etx',  (1.00, 1.00, 1.00), 6.0),
    'glove_tan': ('tex/glove_black.etx',  (1.55, 1.34, 1.02), 6.0),
    'urban':     ('tex/combat_sleeve.etx', (1.00, 1.00, 1.00), 4.0),
    'camo':      ('tex/combat_sleeve.etx', (1.10, 1.12, 1.02), 4.0),
    'camo_tan':  ('tex/gun_polymer_tan.etx', (0.95, 0.92, 0.84), 4.0),
    'sweater':   ('tex/sweater_green.etx', (1.00, 1.00, 1.00), 4.0),
}


class Mesh:
    """Triangle accumulator with per-material banks."""

    def __init__(self):
        self.banks = {}
        self.bank_bones = {}
        self.cur = 'steel'
        self.cur_bone = 0
        self.detail = 1
        self.zmin = 1e9; self.zmax = -1e9
        self.ymin = 1e9; self.ymax = -1e9
        self.xmin = 1e9; self.xmax = -1e9

    # -- material / bone switching ----------------------------------------------------
    def mat(self, m):
        self.cur = m
        return self

    def bone(self, b):
        self.cur_bone = b
        return self

    def _track(self, tris):
        for p, n, uv, c in tris:
            if p[2] < self.zmin: self.zmin = p[2]
            if p[2] > self.zmax: self.zmax = p[2]
            if p[1] < self.ymin: self.ymin = p[1]
            if p[1] > self.ymax: self.ymax = p[1]
            if p[0] < self.xmin: self.xmin = p[0]
            if p[0] > self.xmax: self.xmax = p[0]

    def add(self, tris, mat=None, bone=None):
        m = mat or self.cur
        if not tris:
            return
        self.banks.setdefault(m, []).extend(tris)
        self.bank_bones.setdefault(m, []).extend([self.cur_bone if bone is None else bone] * len(tris))
        self._track(tris)

    # -- primitives ----------------------------------------------------------------
    def box(self, c, s, bevel=0.003, mat=None, taper=0.0, uvk=1.0):
        m = mat or self.cur
        col, uvs = MATS[m][1], MATS[m][2] * uvk
        # Chamfers on parts smaller than ~12 mm are sub-pixel in the view model but cost 44
        # vertices each (rail teeth, knurling, pins). Those get plain 12-triangle boxes.
        if min(s) < 0.012 and taper == 0.0:
            t = mg.box_tris(c, s, col, uvs)
        else:
            t = mg.bevel_box(c, s, bevel, col, uvs, taper)
        self.add(t, m)

    def boxr(self, c, s, rot_x=0.0, rot_y=0.0, rot_z=0.0, bevel=0.002, mat=None, uvk=1.0):
        """Oriented chamfered box (rotated about its own centre)."""
        m = mat or self.cur
        col, uvs = MATS[m][1], MATS[m][2] * uvk
        if min(s) < 0.012:
            t = mg.box_tris((0, 0, 0), s, col, uvs)
        else:
            t = mg.bevel_box((0, 0, 0), s, bevel, col, uvs)
        t = mg.transform(t, translate=c, rot_x=rot_x, rot_y=rot_y, rot_z=rot_z)
        self.add(t, m)

    def prof(self, pts_zy, x0, x1, mat=None, uvk=1.0):
        """Extrude a (z, y) outline between x0 and x1."""
        m = mat or self.cur
        col, uvs = MATS[m][1], MATS[m][2] * uvk
        t = mg.extrude_2d([(p[0], p[1]) for p in pts_zy], x0, x1, col, True, col, col, col)
        out = [((p[2], p[1], p[0]), (n[2], n[1], n[0]),
                (uv[0] * uvs, uv[1] * uvs), c) for p, n, uv, c in t]
        self.add(out, m)

    def polyz(self, pts_xy, z0, z1, mat=None, uvk=1.0):
        """Prism along Z from an (x, y) outline (octagonal handguards, rails)."""
        m = mat or self.cur
        col, uvs = MATS[m][1], MATS[m][2] * uvk
        t = mg.extrude_2d(pts_xy, z0, z1, col, True, col, col, col)
        out = [(p, n, (uv[0] * uvs, uv[1] * uvs), c) for p, n, uv, c in t]
        self.add(out, m)

    def lathe(self, profile, cx, cy, mat=None, segs=16, axis='z', uvk=1.0, caps=True):
        m = mat or self.cur
        col, uvs = MATS[m][1], MATS[m][2] * uvk
        t = mg.lathe(profile, axis, (cx, cy, 0.0), segs, col, uvs, caps, caps)
        self.add(t, m)

    def rod(self, z0, z1, r0, r1, cy, cx=0.0, mat=None, segs=14, caps=True, uvk=1.0):
        m = mat or self.cur
        col, uvs = MATS[m][1], MATS[m][2] * uvk
        t = mg.cyl((cx, cy, z0), (cx, cy, z1), r0, r1, segs, col, uvs, caps=caps)
        self.add(t, m)

    def rod_xy(self, p0, p1, r0, r1, mat=None, segs=12, caps=True, uvk=1.0):
        m = mat or self.cur
        col, uvs = MATS[m][1], MATS[m][2] * uvk
        t = mg.cyl(p0, p1, r0, r1, segs, col, uvs, caps=caps)
        self.add(t, m)

    def ball(self, c, radii, mat=None, rings=6, segs=10, uvk=1.0):
        m = mat or self.cur
        col, uvs = MATS[m][1], MATS[m][2] * uvk
        t = mg.sphere(c, radii, rings, segs, col, uvs)
        self.add(t, m)

    def submeshes(self, with_bones=False):
        """-> [(tris, texName[, boneIdx])], merging banks that share a texture."""
        by_tex = {}
        bones = {}
        order = []
        for m, tris in self.banks.items():
            tex = MATS[m][0]
            if tex not in by_tex:
                by_tex[tex] = []
                bones[tex] = []
                order.append(tex)
            by_tex[tex].extend(tris)
            bones[tex].extend(self.bank_bones.get(m, [0] * len(tris)))
        if with_bones:
            return [(by_tex[t], t, bones[t]) for t in order]
        return [(by_tex[t], t) for t in order]


def octagon(rx, ry, chamf=0.42):
    """8-gon outline (x, y) - a flat-sided handguard cross-section."""
    cx, cy = rx * chamf, ry * chamf
    return [(-rx + cx, -ry), (rx - cx, -ry), (rx, -ry + cy), (rx, ry - cy),
            (rx - cx, ry), (-rx + cx, ry), (-rx, ry - cy), (-rx, -ry + cy)]


# ------------------------------------------------------------------ barrel group
def barrel(m, z0, length, r, muzzle='brake', cy=0.012, heavy=False, mat='park', acc='steel'):
    """Stepped barrel with gas block, gas tube and a machined muzzle device."""
    zb = z0 - length
    # chamber shoulder -> taper -> muzzle.  lathe profile: (radius, z)
    step = 1.5 if heavy else 1.35
    prof = [(r * step, z0 + 0.012), (r * step, z0 - 0.020), (r * step * 0.94, z0 - 0.026),
            (r * 1.12, z0 - 0.060), (r * 1.06, z0 - length * 0.62), (r, z0 - length + 0.006),
            (r, zb)]
    m.lathe(prof, 0.0, cy, mat, 16)
    # gas block + tube (about 3/4 of the way forward on autoloading guns)
    if length > 0.16:
        zg = z0 - length * (0.78 if not heavy else 0.86)
        m.rod(zg + 0.014, zg - 0.016, r * 1.65, r * 1.65, cy, 0.0, acc, 12)
        m.box((0, cy + r * 1.5, zg), (r * 1.5, r * 1.1, 0.026), 0.002, acc)
        m.rod(zg + 0.016, z0 - 0.02, r * 0.42, r * 0.42, cy + r * 1.55, 0.0, acc, 8)
    # muzzle device
    if muzzle == 'brake':
        zm = zb + 0.014
        m.rod(zm, zm - 0.020, r * 1.75, r * 1.90, cy, 0.0, acc, 14)
        m.rod(zm - 0.020, zm - 0.058, r * 1.90, r * 1.90, cy, 0.0, acc, 14)
        m.rod(zm - 0.058, zm - 0.066, r * 1.55, r * 1.35, cy, 0.0, acc, 14)
        for k in range(3):                       # top ports
            m.box((0, cy + r * 1.60, zm - 0.030 - k * 0.014), (r * 1.5, r * 0.55, 0.007), 0.001, 'dark')
        for sx in (-1, 1):                       # side baffles
            m.box((sx * r * 1.72, cy, zm - 0.036), (0.005, r * 1.1, 0.026), 0.001, 'dark')
        tip = zm - 0.066
    elif muzzle == 'port':
        zm = zb + 0.012
        m.rod(zm, zm - 0.014, r * 1.55, r * 1.65, cy, 0.0, acc, 14)
        m.box((0, cy, zm - 0.036), (r * 3.1, r * 2.5, 0.050), 0.004, acc)
        m.rod(zm - 0.058, zm - 0.070, r * 1.15, r * 1.0, cy, 0.0, acc, 12)
        for k in range(3):
            m.box((0, cy + r * 1.15, zm - 0.022 - k * 0.014), (r * 2.3, 0.0034, 0.008), 0.001, 'dark')
        tip = zm - 0.070
    elif muzzle == 'flash':
        zm = zb + 0.010
        m.rod(zm, zm - 0.016, r * 1.35, r * 1.60, cy, 0.0, acc, 14)
        m.rod(zm - 0.016, zm - 0.050, r * 1.60, r * 1.72, cy, 0.0, acc, 14)
        for k in range(5):                       # birdcage slots
            a = (k / 5.0) * math.pi * 2.0
            m.box((math.cos(a) * r * 1.62, cy + math.sin(a) * r * 1.62, zm - 0.034),
                  (r * 0.42, r * 0.42, 0.028), 0.001, 'dark')
        tip = zm - 0.050
    elif muzzle == 'suppressor':
        zm = zb + 0.020
        m.rod(zm, zm - 0.030, r * 2.3, r * 2.6, cy, 0.0, 'park', 16)
        m.rod(zm - 0.030, zm - 0.150, r * 2.6, r * 2.6, cy, 0.0, 'park', 16)
        m.rod(zm - 0.150, zm - 0.164, r * 2.35, r * 2.15, cy, 0.0, acc, 16)
        for k in range(6):
            m.rod(zm - 0.034 - k * 0.019, zm - 0.038 - k * 0.019, r * 2.66, r * 2.66, cy, 0.0, 'dark', 16, caps=False)
        tip = zm - 0.164
    elif muzzle == 'none':
        m.rod(zb + 0.004, zb - 0.008, r * 1.28, r * 1.18, cy, 0.0, acc, 14)
        m.rod(zb - 0.008, zb - 0.012, r * 0.85, r * 0.85, cy, 0.0, 'dark', 14)
        tip = zb - 0.012
    else:  # 'threaded' bare crown
        m.rod(zb + 0.006, zb - 0.010, r * 1.15, r * 1.05, cy, 0.0, acc, 14)
        tip = zb - 0.010
    return zb, tip


# ------------------------------------------------------------------ handguard
def handguard(m, style, z0, length, r, cy=0.012, mat='poly', acc='park'):
    """Railed handguard around the barrel: octagonal bodies, M-LOK slots, vent holes."""
    zh = z0 - length
    R = r * 2.45
    if style == 'wood':
        # AK / SKS style wooden lower + upper handguard
        pts_lo = [(z0, cy - R * 1.05), (z0 - 0.02, cy - R * 0.96), (zh + 0.02, cy - R * 0.84),
                  (zh, cy - R * 0.82), (zh, cy + R * 0.30), (zh + 0.03, cy + R * 0.36),
                  (z0 - 0.03, cy + R * 0.50), (z0, cy + R * 0.56)]
        m.prof(pts_lo, -R * 0.62, R * 0.62, 'wood')
        pts_up = [(z0 - 0.03, cy + R * 0.52), (zh + 0.05, cy + R * 0.38), (zh + 0.06, cy + R * 0.92),
                  (z0 - 0.06, cy + R * 1.06)]
        m.prof(pts_up, -R * 0.42, R * 0.42, 'wood')
        for k in range(3):                       # steel ferrules
            zz = z0 - 0.035 - k * (length * 0.36)
            m.box((0, cy - R * 0.15, zz), (R * 1.34, R * 2.1, 0.012), 0.002, acc)
        zb = cy - R * 1.0
        return zh, zb
    if style == 'quad':
        m.polyz(_off(octagon(R * 1.05, R * 1.05, 0.36), 0, cy), z0, zh, 'park')
        # four rails
        _rail(m, z0 - 0.01, zh + 0.01, cy + R * 1.05 + 0.004, r * 2.4, acc)
        _rail(m, z0 - 0.01, zh + 0.01, cy - R * 1.05 - 0.004, r * 2.4, acc, flip=True)
        for sx in (-1, 1):
            _side_rail(m, sx * (R * 1.05 + 0.004), cy, z0 - 0.01, zh + 0.01, r * 2.0, acc)
        # cooling slots (dark recesses) along the flats
        n = max(2, int(length / 0.055))
        for k in range(n):
            zz = z0 - 0.045 - k * (length - 0.07) / max(1, n - 1)
            for s in (-0.55, 0.55):
                m.box((0, cy + R * s * 1.05, zz), (R * 1.62, R * 0.20, 0.022), 0.001, 'dark')
        return zh, cy - R * 1.05 - 0.006
    if style == 'mlok':
        m.polyz(_off(octagon(R * 0.98, R * 0.98, 0.44), 0, cy), z0, zh, mat)
        _rail(m, z0 - 0.01, zh + 0.01, cy + R * 0.98 + 0.004, r * 2.4, acc)
        n = max(2, int(length / 0.062))
        for k in range(n):
            zz = z0 - 0.050 - k * (length - 0.08) / max(1, n - 1)
            for sx in (-1, 1):
                m.box((sx * R * 0.985, cy, zz), (0.0035, R * 0.42, 0.030), 0.0008, 'dark')
                m.box((sx * R * 0.975, cy - R * 0.55, zz + 0.018), (0.0035, R * 0.16, 0.016), 0.0008, 'dark')
            m.box((0, cy - R * 0.985, zz), (R * 0.42, 0.0035, 0.030), 0.0008, 'dark')
        # barrel nut collar
        m.rod(z0 + 0.008, z0 - 0.016, R * 1.10, R * 1.10, cy, 0.0, acc, 16)
        return zh, cy - R * 0.98 - 0.004
    if style == 'short':
        R2 = R * 0.86
        m.polyz(_off(octagon(R2, R2, 0.40), 0, cy), z0, zh, mat)
        _rail(m, z0 - 0.01, zh + 0.01, cy + R2 + 0.004, r * 2.2, acc)
        n = max(1, int(length / 0.06))
        for k in range(n):
            zz = z0 - 0.04 - k * 0.055
            for sx in (-1, 1):
                m.box((sx * R2 * 0.99, cy, zz), (0.003, R2 * 0.34, 0.026), 0.0008, 'dark')
        return zh, cy - R2 - 0.004
    # 'tube' - shotgun pump fore-end is modelled by the caller; a slim ribbed sleeve here
    m.polyz(_off(octagon(R * 1.0, R * 0.92, 0.42), 0, cy), z0, zh, mat)
    n = max(2, int(length / 0.05))
    for k in range(n):
        zz = z0 - 0.035 - k * (length - 0.06) / max(1, n - 1)
        m.box((0, cy, zz), (R * 2.06, R * 1.9, 0.008), 0.0015, acc)
    return zh, cy - R * 0.92


def _off(pts, dx, dy):
    return [(p[0] + dx, p[1] + dy) for p in pts]


def _rail(m, z0, z1, y, length, mat='park', flip=False):
    """Picatinny rail: base bar + individual teeth (slots between them stay dark)."""
    a, b = min(z0, z1), max(z0, z1)
    m.box((0, y, (a + b) * 0.5), (0.0215, 0.0085, b - a), 0.0015, mat)
    n = max(1, int((b - a) / 0.0100))
    pitch = (b - a) / n
    for k in range(n):
        zz = a + pitch * (k + 0.5)
        m.box((0, y + 0.0050, zz), (0.0210, 0.0040, pitch * 0.58), 0.0008, mat)


def _side_rail(m, x, y, z0, z1, length, mat='park'):
    a, b = min(z0, z1), max(z0, z1)
    m.box((x, y, (a + b) * 0.5), (0.008, 0.018, b - a), 0.0015, mat)
    n = max(1, int((b - a) / 0.0100))
    pitch = (b - a) / n
    for k in range(n):
        zz = a + pitch * (k + 0.5)
        s = 1.0 if x > 0 else -1.0
        m.box((x + s * 0.0045, y, zz), (0.004, 0.017, pitch * 0.58), 0.0008, mat)


# ------------------------------------------------------------------ receiver
def receiver(m, cls, z0, z1, rw, rh, top_h, pal, rnd, bullpup=False, heavy=False):
    """Upper + lower receiver with ejection port, bolt, pins, controls and lightening cuts."""
    metal, acc, furn = pal['metal'], pal['accent'], pal['furn']
    rl = z1 - z0
    # upper receiver: swept rear top, flat optic shelf, chamfered nose
    slope = rnd.uniform(0.014, 0.026)
    outline = [
        (z1, -rh * 0.72),
        (z1 - slope * 0.55, -rh * 0.98),
        (z1 - 0.020, top_h * 0.62),
        (z1 - 0.060, top_h),
        (z0 + 0.055, top_h),
        (z0 + 0.020, top_h * 0.88),
        (z0, top_h * 0.52),
        (z0 + 0.006, -rh * 0.80),
    ]
    m.prof(outline, -rw, rw, metal)
    # flat machined top deck (lighter steel) where the rail is bolted
    m.box((0, top_h + 0.0015, (z0 + z1) * 0.5 + 0.004), (rw * 1.30, 0.005, rl * 0.80), 0.0015, acc)
    # lower receiver: narrower, sweeps down behind the magwell
    low = [
        (z1 - 0.010, -rh * 0.70),
        (z1 - 0.020, -rh * 1.08),
        (z0 + rl * 0.34, -rh * 1.10),
        (z0 + rl * 0.26, -rh * 1.35),
        (z0 + rl * 0.10, -rh * 1.35),
        (z0 + 0.008, -rh * 0.98),
        (z0 + 0.004, -rh * 0.62),
    ]
    m.prof(low, -rw * 0.90, rw * 0.90, furn)
    # magwell flare
    mz = z0 + rl * (0.66 if bullpup else 0.30)
    m.box((0, -rh * 1.28, mz), (rw * 1.72, rh * 0.62, 0.062), 0.005, furn)
    m.box((0, -rh * 1.575, mz), (rw * 1.86, 0.010, 0.070), 0.003, metal)
    # ejection port (right side) - dark recess with the bolt carrier visible inside
    ezc = z0 + rl * 0.34
    m.box((rw * 1.002, rh * 0.30, ezc), (0.0045, rh * 0.56, rl * 0.34), 0.001, 'dark')
    m.box((rw * 1.010, rh * 0.30, ezc + rl * 0.02), (0.004, rh * 0.30, rl * 0.20), 0.001, acc)
    # dust cover hinge line + brass deflector
    m.box((rw * 1.004, rh * 0.63, ezc), (0.004, rh * 0.10, rl * 0.38), 0.001, metal)
    m.boxr((rw * 1.02, rh * 0.36, ezc + rl * 0.20), (0.012, rh * 0.44, 0.020), 0.0, 0.7, 0.0, 0.003, metal)
    # charging handle (rear of upper, ambidextrous latch)
    m.box((0, top_h * 0.55, z1 + 0.006), (rw * 1.35, 0.011, 0.016), 0.003, acc)
    for sx in (-1, 1):
        m.box((sx * rw * 0.78, top_h * 0.50, z1 + 0.004), (0.014, 0.012, 0.018), 0.002, acc)
    # forward assist (right rear) and a sling loop
    m.rod_xy((rw * 0.72, rh * 0.18, z0 + rl * 0.52), (rw * 1.34, rh * 0.24, z0 + rl * 0.56),
             rh * 0.22, rh * 0.19, metal, 10)
    # takedown pins, selector, bolt catch (both sides)
    for sx in (-1, 1):
        for zz in (z0 + rl * 0.16, z0 + rl * 0.58):
            m.rod_xy((sx * rw * 0.94, -rh * 0.42, zz), (sx * (rw * 0.94 + 0.006), -rh * 0.42, zz),
                     rh * 0.22, rh * 0.22, acc, 10)
    # selector lever
    m.rod_xy((-rw * 0.90, -rh * 0.78, z0 + rl * 0.50), (-rw * 1.08, -rh * 0.78, z0 + rl * 0.50),
             rh * 0.26, rh * 0.26, acc, 10)
    m.boxr((-rw * 1.06, -rh * 0.66, z0 + rl * 0.535), (0.005, rh * 0.62, 0.020), 0.55, 0.0, 0.0, 0.002, acc)
    m.box((rw * 1.02, -rh * 0.30, z0 + rl * 0.62), (0.006, rh * 0.70, 0.016), 0.002, acc)        # bolt catch
    # lightening cuts / serrations on the upper sides
    n = max(2, int(rl / 0.045))
    for k in range(n):
        zz = z1 - 0.075 - k * 0.022
        if zz < z0 + 0.05:
            break
        for sx in (-1, 1):
            m.box((sx * (rw + 0.0006), -rh * 0.15, zz), (0.0016, rh * 0.55, 0.006), 0.0004, 'dark')
    # stamped rivets on wood/AK style receivers and on the trunnion
    if metal in ('wood', 'blued'):
        for zz in (z0 + rl * 0.10, z0 + rl * 0.18, z0 + rl * 0.72, z0 + rl * 0.82):
            for sx in (-1, 1):
                m.rod_xy((sx * rw * 0.95, -rh * 0.20, zz), (sx * (rw * 0.95 + 0.004), -rh * 0.20, zz),
                         rh * 0.10, rh * 0.10, acc, 8)
    return mz


# ------------------------------------------------------------------ sights
def front_sight(m, z, top_y, tal=0.020, mat='park', acc='steel'):
    """A-frame front sight: base, protective wings, post, bayonet lug."""
    m.box((0, top_y + tal * 0.22, z), (0.022, tal * 0.44, 0.030), 0.003, mat)
    for sx in (-1, 1):
        m.boxr((sx * 0.0105, top_y + tal * 0.72, z), (0.0045, tal * 1.10, 0.016), 0.0, 0.0, sx * -0.10, 0.0015, mat)
    m.rod(z + 0.004, z - 0.004, 0.0028, 0.0022, top_y + tal * 0.78, 0.0, acc, 8)
    m.box((0, top_y + tal * 0.80, z), (0.0050, tal * 0.30, 0.0045), 0.001, acc)
    m.box((0, top_y + 0.002, z + 0.026), (0.020, 0.008, 0.030), 0.002, mat)     # bayonet lug base
    m.box((0, top_y - 0.010, z + 0.030), (0.010, 0.012, 0.012), 0.0015, mat)


def rear_sight(m, z, top_y, tal=0.022, mat='park', acc='steel', flip=True):
    """Rear aperture sight with windage knob, elevation drum and protective ears."""
    m.box((0, top_y + tal * 0.26, z), (0.030, tal * 0.52, 0.040), 0.004, mat)
    for sx in (-1, 1):
        m.box((sx * 0.0115, top_y + tal * 0.80, z), (0.0050, tal * 0.78, 0.020), 0.0015, mat)
    # aperture ring (four blocks forming a square ring so a real hole reads through)
    yc = top_y + tal * 0.86
    for sx in (-1, 1):
        m.box((sx * 0.0046, yc, z), (0.0026, 0.014, 0.005), 0.0006, acc)
    for sy in (-1, 1):
        m.box((0, yc + sy * 0.0056, z), (0.0118, 0.0026, 0.005), 0.0006, acc)
    # windage knob (right) + elevation drum (top/front)
    m.rod_xy((0.015, yc - 0.004, z), (0.024, yc - 0.004, z), 0.0052, 0.0052, acc, 12)
    m.rod_xy((0.0, yc + 0.009, z), (0.0, yc + 0.016, z), 0.0050, 0.0050, acc, 12)
    for k in range(6):                             # knurling on the knob
        a = k / 6.0 * math.pi * 2.0
        m.box((0.0245, yc - 0.004 + math.sin(a) * 0.0052, z + math.cos(a) * 0.0052),
              (0.003, 0.0012, 0.0012), 0.0003, 'dark')
    if flip:
        m.box((0, top_y + tal * 0.02, z + 0.030), (0.024, tal * 0.30, 0.022), 0.002, mat)


def rail(m, z0, z1, y, mat='park'):
    _rail(m, z0, z1, y, abs(z1 - z0), mat)


# ------------------------------------------------------------------ magazine
def magazine(m, style, z0, cy, drop, rnd, mat='park', heavy=False):
    """Detachable magazines: curved banana with ribs, straight box, drum, casket."""
    if style == 'none':
        return
    if style == 'curved':
        # 4-segment arc bending forward (-Z) as it drops
        segs = 4
        w = 0.026
        h = drop / segs
        ang = 0.0
        x_off = 0.0
        z_cur = z0
        y_cur = cy
        for s in range(segs):
            ang += 0.055
            zc = z_cur - math.sin(ang) * h * 0.5
            yc = y_cur - math.cos(ang) * h * 0.5
            m.boxr((0, yc, zc), (w, h * 1.04, 0.046), ang, 0.0, 0.0, 0.004, mat)
            # side ribs
            for sx in (-1, 1):
                m.boxr((sx * (w * 0.52), yc, zc), (0.003, h * 0.72, 0.016), ang, 0.0, 0.0, 0.0008, 'dark')
            z_cur -= math.sin(ang) * h
            y_cur -= math.cos(ang) * h
        # floor plate
        m.boxr((0, y_cur - 0.004, z_cur - 0.004), (w * 1.18, 0.012, 0.058), ang, 0.0, 0.0, 0.003, 'poly' if mat != 'poly' else 'dark')
        # top cartridge (brass) peeking out
        m.boxr((0, cy + 0.010, z0 - 0.008), (w * 0.72, 0.010, 0.034), 0.05, 0.0, 0.0, 0.003, 'brass')
        return
    if style == 'drum':
        rr = 0.070 + (0.012 if heavy else 0.0)
        cyy = cy - drop * 0.62
        m.rod_xy((-0.030, cyy, z0 - 0.004), (0.030, cyy, z0 - 0.004), rr, rr, mat, 20)
        m.rod_xy((-0.036, cyy, z0 - 0.004), (-0.030, cyy, z0 - 0.004), rr * 0.94, rr, 'dark', 20)
        m.rod_xy((0.030, cyy, z0 - 0.004), (0.036, cyy, z0 - 0.004), rr, rr * 0.94, 'dark', 20)
        m.rod_xy((-0.034, cyy, z0 - 0.004), (0.034, cyy, z0 - 0.004), rr * 0.30, rr * 0.30, 'steel', 16)
        m.box((0, cy - 0.012, z0 - 0.004), (0.054, 0.052, 0.058), 0.006, mat)
        for k in range(8):                        # radial ribs on the drum face
            a = k / 8.0 * math.pi * 2.0
            m.boxr((0.0315, cyy + math.sin(a) * rr * 0.62, z0 - 0.004 + math.cos(a) * rr * 0.62),
                   (0.003, 0.012, 0.012), 0.0, 0.0, 0.0, 0.001, 'dark')
        return
    if style == 'box':
        # LMG ammo box with a visible belt of cartridges
        m.box((0.060, cy - drop * 0.62, z0 - 0.010), (0.066, drop * 1.10, 0.150), 0.006, mat)
        m.box((0.064, cy - drop * 0.70, z0 - 0.010), (0.070, drop * 0.42, 0.100), 0.004, 'dark')
        m.box((0.0, cy - drop * 0.10, z0 - 0.024), (0.060, 0.046, 0.052), 0.005, mat)
        for k in range(7):                        # belt of rounds feeding the feed tray
            zz = z0 - 0.064 + k * 0.014
            m.rod_xy((0.060, cy - drop * 0.06, zz), (0.060, cy - drop * 0.06 + 0.008, zz + 0.002),
                     0.0075, 0.0070, 'brass', 8)
        m.box((0.060, cy - drop * 0.02, z0 - 0.020), (0.030, 0.016, 0.086), 0.003, 'park')
        return
    if style == 'short':
        m.box((0, cy - drop * 0.34, z0), (0.026, drop * 0.66, 0.046), 0.004, mat)
        m.box((0, cy - drop * 0.66 - 0.004, z0), (0.032, 0.011, 0.054), 0.003, 'dark')
        for sx in (-1, 1):
            m.box((sx * 0.0135, cy - drop * 0.34, z0), (0.0025, drop * 0.42, 0.018), 0.0008, 'dark')
        return
    if style == 'side':
        m.box((0.052, cy - drop * 0.32, z0 + 0.008), (0.050, drop * 0.80, 0.100), 0.006, mat)
        m.box((0.056, cy - drop * 0.32, z0 + 0.008), (0.054, drop * 0.48, 0.068), 0.004, 'dark')
        m.box((0.0, cy - 0.006, z0), (0.050, 0.036, 0.058), 0.004, mat)
        return
    if style == 'tube':
        return
    # 'straight'
    m.box((0, cy - drop * 0.50, z0), (0.026, drop, 0.048), 0.004, mat)
    m.box((0, cy - drop - 0.004, z0), (0.032, 0.012, 0.056), 0.003, 'dark')
    for sx in (-1, 1):
        for k in range(2):
            m.box((sx * 0.0135, cy - drop * (0.30 + k * 0.34), z0), (0.0025, drop * 0.22, 0.016), 0.0008, 'dark')
    m.box((0, cy + 0.010, z0 - 0.006), (0.018, 0.009, 0.032), 0.002, 'brass')


# ------------------------------------------------------------------ grip + trigger
def grip(m, style, z0, cy, mat='poly', acc='park', heavy=False):
    """Pistol grip with finger swells, backstrap and a proper trigger guard + trigger."""
    gr = mat
    if style == 'wood':
        pts = [(z0 + 0.020, cy), (z0 - 0.012, cy), (z0 - 0.034, cy - 0.048), (z0 - 0.038, cy - 0.095),
               (z0 + 0.004, cy - 0.106), (z0 + 0.022, cy - 0.070), (z0 + 0.034, cy - 0.040)]
        m.prof(pts, -0.017, 0.017, 'wood')
    elif style == 'straight':
        m.box((0, cy - 0.055, z0 + 0.002), (0.032, 0.118, 0.046), 0.005, gr, taper=-0.06)
    else:
        pts = [(z0 + 0.018, cy), (z0 - 0.014, cy), (z0 - 0.030, cy - 0.040), (z0 - 0.038, cy - 0.082),
               (z0 - 0.030, cy - 0.104), (z0 + 0.002, cy - 0.110), (z0 + 0.026, cy - 0.066),
               (z0 + 0.032, cy - 0.036)]
        m.prof(pts, -0.0165, 0.0165, gr)
        # front finger swells
        for k in range(3):
            yy = cy - 0.030 - k * 0.026
            m.box((0, yy, z0 - 0.027 - k * 0.004), (0.030, 0.016, 0.012), 0.005, gr)
        # textured side panels (darker inserts)
        for sx in (-1, 1):
            m.box((sx * 0.0172, cy - 0.052, z0 - 0.006), (0.0022, 0.070, 0.036), 0.002, 'dark')
    # trigger guard: three bars forming a rounded loop
    m.box((0, cy - 0.050, z0 + 0.046), (0.011, 0.008, 0.056), 0.002, acc)
    m.box((0, cy - 0.068, z0 + 0.020), (0.011, 0.008, 0.086), 0.002, acc)
    m.boxr((0, cy - 0.058, z0 + 0.068), (0.011, 0.008, 0.030), 0.85, 0.0, 0.0, 0.002, acc)
    # trigger blade
    m.boxr((0, cy - 0.046, z0 + 0.030), (0.007, 0.030, 0.009), 0.30, 0.0, 0.0, 0.0015, 'steel')


# ------------------------------------------------------------------ stock
def stock(m, style, z0, cy, r, top_limit, mat='poly', acc='park', pad='rubber'):
    """Shoulder stock: solid, collapsible, skeleton, wood, sniper, LMG. Returns rear-most Z."""
    lo = cy - 0.058
    hi = min(top_limit, cy + 0.034)

    def cl(pts):
        return [(z, max(lo, min(hi, y))) for z, y in pts]

    def butt(zc, w=0.046, h=None):
        hh = (hi - lo) + 0.006 if h is None else h
        m.box((0, (lo + hi) * 0.5 - 0.003, zc), (w * 0.90, hh * 0.94, 0.014), 0.005, acc)
        m.box((0, (lo + hi) * 0.5 - 0.003, zc + 0.010), (w, hh, 0.016), 0.006, pad)
        for k in range(3):                        # pad grooves
            m.box((0, (lo + hi) * 0.5 - 0.003 + (k - 1) * hh * 0.26, zc + 0.019),
                  (w * 0.94, 0.004, 0.003), 0.001, 'dark')

    if style == 'none':
        return z0
    if style == 'skeleton':
        z1 = z0 + 0.040
        m.box((0, cy + 0.012, z1 + 0.02), (r * 2.4, 0.016, 0.05), 0.004, mat)
        m.box((0, cy - 0.030, z1 + 0.140), (r * 2.0, 0.012, 0.250), 0.004, mat)
        m.boxr((0, cy - 0.008, z1 + 0.140), (r * 1.8, 0.010, 0.270), 0.28, 0.0, 0.0, 0.003, mat)
        m.box((0, cy + 0.010, z1 + 0.265), (r * 2.2, 0.020, 0.130), 0.004, mat)
        m.rod(z1 + 0.03, z1 + 0.27, r * 0.55, r * 0.55, cy + 0.004, 0.0, acc, 8)
        butt(z1 + 0.300, r * 3.4)
        return z1 + 0.300
    if style == 'collapsible':
        z1 = z0 + 0.030
        # buffer tube with position notches
        m.rod(z1, z1 + 0.190, r * 1.35, r * 1.35, cy + 0.004, 0.0, acc, 14)
        for k in range(5):
            m.rod(z1 + 0.050 + k * 0.030, z1 + 0.054 + k * 0.030, r * 1.48, r * 1.48, cy + 0.004, 0.0, 'dark', 12, caps=False)
        # slider body
        m.box((0, (lo + hi) * 0.5 + 0.002, z1 + 0.215), (r * 3.0, (hi - lo) * 0.90, 0.150), 0.008, mat)
        m.box((0, hi - 0.007, z1 + 0.190), (r * 2.2, 0.016, 0.115), 0.004, mat)          # cheek riser
        m.box((0, lo + 0.016, z1 + 0.215), (r * 2.6, 0.020, 0.110), 0.004, mat)          # lower rail
        m.box((0, (lo + hi) * 0.5, z1 + 0.146), (r * 1.4, (hi - lo) * 0.52, 0.018), 0.003, acc)  # latch
        butt(z1 + 0.300, r * 3.2)
        return z1 + 0.310
    if style == 'wood':
        m.prof(cl([(z0, cy - 0.040), (z0 + 0.070, cy - 0.050), (z0 + 0.285, cy - 0.064),
                   (z0 + 0.318, cy - 0.060), (z0 + 0.330, cy + 0.052), (z0 + 0.070, cy + 0.042),
                   (z0, cy + 0.026)]), -0.022, 0.022, 'wood')
        m.box((0, cy - 0.062, z0 + 0.290), (0.048, 0.018, 0.030), 0.004, acc)             # sling swivel shoe
        butt(z0 + 0.345, 0.048)
        return z0 + 0.350
    if style == 'sniper':
        m.prof(cl([(z0, cy - 0.030), (z0 + 0.070, cy - 0.038), (z0 + 0.265, cy - 0.048),
                   (z0 + 0.305, cy - 0.046), (z0 + 0.315, cy + 0.038), (z0 + 0.110, cy + 0.052),
                   (z0, cy + 0.022)]), -0.021, 0.021, mat)
        # adjustable cheek piece on two posts
        m.box((0, hi - 0.008, z0 + 0.130), (0.034, 0.024, 0.145), 0.006, mat)
        for zz in (z0 + 0.075, z0 + 0.185):
            m.rod_xy((0, hi - 0.022, zz), (0, hi - 0.002, zz), 0.0045, 0.0045, acc, 8)
        m.box((0, lo + 0.020, z0 + 0.270), (0.040, 0.020, 0.045), 0.004, acc)             # monopod stub
        butt(z0 + 0.318, 0.046)
        return z0 + 0.330
    if style == 'lmg':
        m.prof(cl([(z0, cy - 0.046), (z0 + 0.090, cy - 0.054), (z0 + 0.300, cy - 0.062),
                   (z0 + 0.342, cy - 0.060), (z0 + 0.352, cy + 0.048), (z0 + 0.100, cy + 0.056),
                   (z0, cy + 0.034)]), -0.024, 0.024, mat)
        m.box((0, hi - 0.008, z0 + 0.150), (0.036, 0.024, 0.130), 0.006, mat)
        m.box((0, lo + 0.024, z0 + 0.270), (0.044, 0.022, 0.050), 0.004, acc)
        butt(z0 + 0.355, 0.052)
        return z0 + 0.370
    # 'solid' (synthetic fixed)
    m.prof(cl([(z0, cy - 0.034), (z0 + 0.060, cy - 0.040), (z0 + 0.240, cy - 0.042),
               (z0 + 0.262, cy - 0.040), (z0 + 0.262, cy + 0.040), (z0 + 0.070, cy + 0.046),
               (z0, cy + 0.030)]), -0.019, 0.019, mat)
    m.box((0, hi - 0.005, z0 + 0.105), (0.030, 0.014, 0.100), 0.004, mat)
    m.box((0, lo + 0.018, z0 + 0.230), (0.036, 0.016, 0.030), 0.003, acc)
    butt(z0 + 0.268, 0.044)
    return z0 + 0.280


# ------------------------------------------------------------------ small extras
def bipod(m, z, cy, y_bot, acc='park', spread=0.030, leg=0.10):
    m.box((0, y_bot - 0.004, z), (0.036, 0.020, 0.030), 0.004, acc)
    for sx in (-1, 1):
        m.rod_xy((sx * 0.010, y_bot - 0.008, z), (sx * spread, y_bot - leg, z - 0.014),
                 0.0055, 0.0045, 'steel', 10)
        m.rod_xy((sx * spread, y_bot - leg, z - 0.014), (sx * spread * 1.05, y_bot - leg - 0.008, z - 0.015),
                 0.0085, 0.0085, 'rubber', 10)
        m.rod(z, z - 0.030, 0.004, 0.004, y_bot - leg * 0.5, sx * spread * 0.55, 'dark', 8)


def sling_loop(m, z, y, sx=1, acc='park'):
    m.box((sx * 0.012, y, z), (0.006, 0.018, 0.010), 0.002, acc)
    m.rod_xy((sx * 0.014, y - 0.006, z - 0.008), (sx * 0.014, y - 0.006, z + 0.008),
             0.0035, 0.0035, acc, 8, caps=False)
