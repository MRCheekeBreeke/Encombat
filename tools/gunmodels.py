"""Parametric firearm / attachment modeller for Encombat.

Every one of the 76 catalogue weapons gets its own mesh (no shared class placeholder) and
its own attachment anchors, so a module sits where was authored for that gun rather than
at a heuristic guess from the bounding box. Attachment models (suppressors, optics, mags,
grips, underbarrel modules) are modelled here as well and are real 3-D parts: optical
sights are genuine 3-D tubes/frames with lenses, not slabs.

Weapon space: +X right, +Y up, -Z forward (the barrel points down -Z), origin at the
receiver centre. All sizes are metres.
"""
import math, random, hashlib
import meshgen as mg

STEEL = (0.74, 0.78, 0.82)
DARK = (0.24, 0.25, 0.28)
POLY = (0.40, 0.42, 0.45)
WOOD = (0.78, 0.55, 0.34)
TAN = (0.70, 0.60, 0.44)
OD = (0.38, 0.44, 0.32)
BLUED = (0.30, 0.34, 0.42)
CHROME = (0.88, 0.90, 0.92)

PALETTES = {
    'black':  dict(metal=DARK, furn=POLY, accent=STEEL),
    'blued':  dict(metal=BLUED, furn=POLY, accent=STEEL),
    'steel':  dict(metal=STEEL, furn=POLY, accent=DARK),
    'tan':    dict(metal=DARK, furn=TAN, accent=STEEL),
    'od':     dict(metal=DARK, furn=OD, accent=STEEL),
    'wood':   dict(metal=BLUED, furn=WOOD, accent=STEEL),
    'chrome': dict(metal=CHROME, furn=POLY, accent=DARK),
}


def _seed(name):
    h = hashlib.md5(name.encode('utf-8')).digest()
    return int.from_bytes(h[:4], 'little')


class Gun:
    """Triangle accumulator with a running bounding box."""
    def __init__(self):
        self.body = []     # 'tex/metal.etx' bank (metal + polymer via vertex colour)
        self.small = []    # 'tex/metal_etx' hardware bank
        self.zmin = 1e9
        self.zmax = -1e9
        self.ymin = 1e9
        self.ymax = -1e9

    def _track(self, tris):
        for p, n, uv, c in tris:
            self.zmin = min(self.zmin, p[2]); self.zmax = max(self.zmax, p[2])
            self.ymin = min(self.ymin, p[1]); self.ymax = max(self.ymax, p[1])

    def box(self, c, s, col, bevel=0.004, bank=None, taper=0.0):
        t = mg.bevel_box(c, s, bevel, col, 2.2, taper)
        self._track(t)
        (self.body if bank is None else bank).extend(t)

    def prof(self, pts_zy, x0, x1, col, bevel=0.0, bank=None):
        """Extrude an outline given in the (z, y) plane from x0 to x1."""
        # extrude_2d works in XY extruded along Z: remap (z,y) -> (x=z, y=y), extrude along z = x
        t = mg.extrude_2d([(p[0], p[1]) for p in pts_zy], x0, x1, col)
        # remap axes: (px, py, pz) -> (pz, py, px): swap X and Z
        out = []
        for p, n, uv, c in t:
            out.append(((p[2], p[1], p[0]), (n[2], n[1], n[0]), uv, c))
        self._track(out)
        (self.body if bank is None else bank).extend(out)

    def lathe(self, profile, cx, cy, col, segs=14, bank=None, caps=True):
        t = mg.lathe(profile, 'z', (cx, cy, 0.0), segs, col, 2.2, caps, caps)
        self._track(t)
        (self.body if bank is None else bank).extend(t)

    def rod(self, z0, z1, r0, r1, cy, cx=0.0, col=DARK, segs=12, bank=None):
        t = mg.cyl((cx, cy, z0), (cx, cy, z1), r0, r1, segs, col, 2.2)
        self._track(t)
        (self.body if bank is None else bank).extend(t)

    def emd(self):
        return mg and None


def _san(v):
    return v


# ---------------------------------------------------------------- part builders
def _barrel(g, pal, z0, length, r, muzzle='brake', cx=0.0, cy=0.012):
    """Barrel from z0 (breech side, nearer 0) forward (-Z) with a muzzle device."""
    zb = z0 - length
    g.rod(z0, zb, r * 1.25, r, cy, cx, pal['metal'], 14)
    if muzzle == 'brake':
        g.rod(zb + 0.02, zb - 0.055, r * 1.9, r * 1.9, cy, cx, pal['accent'], 12)
        for k in range(3):
            g.box((cx, cy, zb - 0.012 - k * 0.016), (r * 3.6, r * 0.9, 0.008), pal['metal'], 0.002, g.small)
    elif muzzle == 'suppressor':
        g.rod(zb + 0.03, zb - 0.16, r * 2.6, r * 2.5, cy, cx, pal['metal'], 16)
        g.rod(zb - 0.16, zb - 0.175, r * 2.2, r * 2.0, cy, cx, pal['accent'], 16)
    elif muzzle == 'flash':
        g.rod(zb + 0.015, zb - 0.05, r * 1.6, r * 2.2, cy, cx, pal['metal'], 12)
        for k in range(4):
            a = k / 4.0 * math.pi * 2
            g.box((cx + math.cos(a) * r * 1.6, cy + math.sin(a) * r * 1.6, zb - 0.055),
                  (r * 0.9, r * 0.9, 0.022), pal['metal'], 0.002, g.small)
    elif muzzle == 'none':
        g.rod(zb + 0.002, zb - 0.012, r * 1.3, r * 1.3, cy, cx, pal['metal'], 12)
    else:  # 'port' compensator
        g.rod(zb + 0.015, zb - 0.05, r * 1.8, r * 1.8, cy, cx, pal['metal'], 12)
        for k in range(2):
            g.box((cx, cy + r * 0.9, zb - 0.02 - k * 0.018), (r * 2.4, 0.006, 0.010), pal['accent'], 0.001, g.small)
    tip = {'brake': zb - 0.055, 'suppressor': zb - 0.175, 'flash': zb - 0.066,
           'none': zb - 0.012, 'port': zb - 0.05}.get(muzzle, zb)
    return zb, tip


def _handguard(g, pal, z0, length, r, style, cy=0.012):
    zh = z0 - length
    hw = r * 2.6
    if style == 'wood':
        pts = [(-z0, cy - hw * 0.75), (zh, cy - hw * 0.62), (zh, cy + hw * 0.68), (-z0, cy + hw * 0.82)]
        g.prof(pts, -hw, hw, pal['furn'])
        for k in range(3):
            g.box((0, cy - hw * 0.78, z0 - 0.05 - k * 0.07), (hw * 1.5, 0.006, 0.01), pal['metal'], 0.001, g.small)
    elif style == 'quad':
        g.box((0, cy, (z0 + zh) * 0.5), (hw * 2.1, hw * 2.1, length), pal['metal'], hw * 0.35)
        for k in range(int(max(1, length / 0.045))):
            zz = z0 - 0.03 - k * 0.045
            if zz < zh + 0.02:
                break
            g.box((0, cy + hw * 1.06, zz), (hw * 1.5, 0.007, 0.018), pal['accent'], 0.001, g.small)
            g.box((0, cy - hw * 1.06, zz), (hw * 1.5, 0.007, 0.018), pal['accent'], 0.001, g.small)
    elif style == 'mlok':
        pts = [(-z0, cy - hw * 0.95), (zh, cy - hw * 0.85), (zh, cy + hw * 0.95), (-z0, cy + hw * 1.0)]
        g.prof(pts, -hw * 0.92, hw * 0.92, pal['furn'])
        for k in range(int(max(1, length / 0.06))):
            zz = z0 - 0.04 - k * 0.06
            if zz < zh + 0.02:
                break
            for sx in (-1, 1):
                g.box((sx * hw * 0.94, cy - hw * 0.15, zz), (0.005, hw * 0.55, 0.028), pal['accent'], 0.001, g.small)
            g.box((0, cy + hw * 1.01, zz), (hw * 1.1, 0.006, 0.02), pal['accent'], 0.001, g.small)
    elif style == 'short':
        g.box((0, cy - 0.002, (z0 + zh) * 0.5), (hw * 2.0, hw * 1.8, length), pal['furn'], hw * 0.4)
    else:  # 'tube' - shotgun style
        g.rod(z0, zh, r * 2.0, r * 2.0, cy - r * 2.4, 0, pal['furn'], 12)
        return zh, cy - r * 4.4
    return zh, cy - hw * 1.02


def _stock(g, pal, z0, style, cy=0.006, r=0.012, comb_top=0.020):
    """Stock behind the receiver. `comb_top` is the highest point the stock may reach: it
    must stay below the rail/optic line or the shooter sees timber instead of sights."""
    if style == 'none':
        return z0
    lo = cy - 0.058
    hi = min(comb_top, cy + 0.030)

    def clamp(pts):
        return [(z, max(lo, min(hi, y))) for z, y in pts]

    def butt(zc, w=0.046):
        g.box((0, (lo + hi) * 0.5 - 0.004, zc), (w, (hi - lo) + 0.004, 0.020), pal['metal'], 0.006)

    if style == 'skeleton':
        z1 = z0 + 0.05
        g.box((0, cy + 0.010, z1), (r * 2.4, 0.016, 0.05), pal['furn'], 0.004)
        g.box((0, cy - 0.030, z1 + 0.14), (r * 2.0, 0.012, 0.26), pal['furn'], 0.004)
        g.box((0, cy + 0.008, z1 + 0.27), (r * 2.2, 0.018, 0.14), pal['furn'], 0.004)
        butt(z1 + 0.30, r * 3.4)
        return z1 + 0.30
    if style == 'collapsible':
        z1 = z0 + 0.03
        g.rod(z1, z1 + 0.16, r * 1.3, r * 1.3, cy + 0.004, 0, pal['metal'], 10)
        g.box((0, (lo + hi) * 0.5, z1 + 0.22), (r * 3.0, (hi - lo) * 0.92, 0.16), pal['furn'], 0.008)
        butt(z1 + 0.305, r * 3.2)
        g.box((0, hi - 0.006, z1 + 0.20), (r * 2.0, 0.014, 0.13), pal['furn'], 0.004)
        return z1 + 0.31
    if style == 'wood':
        g.prof(clamp([(z0, cy - 0.038), (z0 + 0.30, cy - 0.062), (z0 + 0.32, cy - 0.058),
                      (z0 + 0.34, cy + 0.050), (z0 + 0.06, cy + 0.040), (z0, cy + 0.026)]),
               -0.021, 0.021, pal['furn'])
        butt(z0 + 0.345, 0.048)
        return z0 + 0.35
    if style == 'solid':
        g.prof(clamp([(z0, cy - 0.034), (z0 + 0.24, cy - 0.040), (z0 + 0.26, cy - 0.040),
                      (z0 + 0.26, cy + 0.040), (z0 + 0.05, cy + 0.046), (z0, cy + 0.030)]),
               -0.019, 0.019, pal['furn'])
        butt(z0 + 0.268, 0.044)
        g.box((0, hi - 0.004, z0 + 0.10), (0.030, 0.014, 0.10), pal['furn'], 0.004)
        return z0 + 0.28
    if style == 'sniper':
        g.prof(clamp([(z0, cy - 0.030), (z0 + 0.26, cy - 0.046), (z0 + 0.30, cy - 0.044),
                      (z0 + 0.31, cy + 0.034), (z0 + 0.10, cy + 0.052), (z0, cy + 0.022)]),
               -0.020, 0.020, pal['furn'])
        g.box((0, hi - 0.008, z0 + 0.12), (0.032, 0.022, 0.14), pal['metal'], 0.006)  # cheek pad
        butt(z0 + 0.318, 0.046)
        return z0 + 0.33
    if style == 'lmg':
        g.prof(clamp([(z0, cy - 0.044), (z0 + 0.30, cy - 0.060), (z0 + 0.34, cy - 0.058),
                      (z0 + 0.35, cy + 0.046), (z0 + 0.10, cy + 0.056), (z0, cy + 0.034)]),
               -0.024, 0.024, pal['furn'])
        g.box((0, hi - 0.008, z0 + 0.14), (0.036, 0.022, 0.13), pal['metal'], 0.006)
        butt(z0 + 0.355, 0.052)
        return z0 + 0.37
    return z0


def _magazine(g, pal, z0, style, cy=-0.005, drop=0.10):
    if style == 'none':
        return
    if style == 'curved':
        # two segments angled forward for a banana magazine
        pts = [(z0, cy), (z0 - 0.030, cy), (z0 - 0.048, cy - drop * 0.55), (z0 - 0.075, cy - drop * 0.55),
               (z0 - 0.056, cy - drop), (z0 - 0.012, cy - drop), (z0 + 0.014, cy - drop * 0.55),
               (z0 + 0.008, cy - drop * 0.55)]
        g.prof(pts, -0.013, 0.013, pal['metal'])
        g.box((0, cy - drop - 0.006, z0 - 0.034), (0.032, 0.012, 0.062), pal['furn'], 0.003)
    elif style == 'drum':
        g.rod(0.10, 0.10, 0.072, 0.072, cy - drop * 0.55, 0.0, pal['metal'], 18)
        t = mg.cyl((-0.040, cy - drop * 0.55, z0 - 0.012), (0.040, cy - drop * 0.55, z0 - 0.012),
                   0.075, 0.075, 18, pal['metal'], 2.2)
        g._track(t); g.body.extend(t)
        g.box((0, cy - 0.01, z0 - 0.01), (0.052, 0.05, 0.05), pal['metal'], 0.008)
    elif style == 'straight':
        g.box((0, cy - drop * 0.5, z0), (0.026, drop, 0.050), pal['metal'], 0.005)
        g.box((0, cy - drop - 0.004, z0), (0.032, 0.012, 0.058), pal['furn'], 0.003)
    elif style == 'short':
        g.box((0, cy - drop * 0.30, z0), (0.026, drop * 0.6, 0.044), pal['metal'], 0.005)
        g.box((0, cy - drop * 0.60 - 0.003, z0), (0.030, 0.010, 0.05), pal['furn'], 0.003)
    elif style == 'side':
        g.box((0.055, cy - drop * 0.30, z0 + 0.01), (0.05, drop * 0.75, 0.105), pal['metal'], 0.008)
        g.box((0.058, cy - drop * 0.30, z0 + 0.01), (0.054, drop * 0.45, 0.07), pal['furn'], 0.006)
    elif style == 'tube':
        pass  # shotgun: tube magazine already part of the barrel group
    elif style == 'box':
        g.box((0, cy - drop * 0.35, z0), (0.060, drop * 0.72, 0.10), pal['metal'], 0.008)
        g.box((0, cy - drop * 0.35, z0 + 0.055), (0.064, drop * 0.4, 0.02), pal['furn'], 0.004)


def _grip(g, pal, z0, style, cy=-0.02):
    if style == 'wood':
        g.prof([(z0 + 0.02, cy), (z0 - 0.012, cy), (z0 - 0.030, cy - 0.105), (z0 + 0.008, cy - 0.110),
                (z0 + 0.034, cy - 0.045)], -0.017, 0.017, pal['furn'])
    elif style == 'straight':
        g.box((0, cy - 0.055, z0 + 0.004), (0.032, 0.115, 0.046), pal['furn'], 0.005)
    else:
        g.prof([(z0 + 0.016, cy), (z0 - 0.012, cy), (z0 - 0.030, cy - 0.100), (z0 + 0.002, cy - 0.104),
                (z0 + 0.030, cy - 0.040)], -0.016, 0.016, pal['furn'])
    # trigger guard
    g.box((0, cy - 0.048, z0 + 0.040), (0.010, 0.036, 0.052), pal['metal'], 0.002, g.small)
    g.box((0, cy - 0.066, z0 + 0.014), (0.010, 0.010, 0.084), pal['metal'], 0.002, g.small)
    g.box((0, cy - 0.040, z0 + 0.024), (0.007, 0.026, 0.008), pal['accent'], 0.001, g.small)   # trigger


def _sights(g, pal, z_front, z_rear, top_y, style='irons', tall=0.014):
    if style == 'none':
        return
    # front post in a protective ring
    g.box((0, top_y + tall * 0.5, z_front), (0.010, tall, 0.010), pal['metal'], 0.002, g.small)
    for sx in (-1, 1):
        g.box((sx * 0.011, top_y + tall * 0.6, z_front), (0.005, tall * 1.15, 0.012), pal['metal'], 0.002, g.small)
    # rear notch
    g.box((0, top_y + tall * 0.35, z_rear), (0.030, tall * 0.6, 0.012), pal['metal'], 0.002, g.small)
    for sx in (-1, 1):
        g.box((sx * 0.010, top_y + tall * 0.75, z_rear), (0.008, tall * 0.9, 0.012), pal['metal'], 0.002, g.small)


def _top_rail(g, pal, z0, z1, y, w=0.021):
    g.box((0, y, (z0 + z1) * 0.5), (w, 0.007, abs(z1 - z0)), pal['metal'], 0.003)
    n = int(abs(z1 - z0) / 0.022)
    for k in range(n):
        zz = min(z0, z1) + 0.011 + k * 0.022
        g.box((0, y + 0.0055, zz), (w * 0.92, 0.0045, 0.010), pal['metal'], 0.001, g.small)


# ---------------------------------------------------------------- per-weapon specs
# Class defaults; a stable hash of the weapon name perturbs each knob so no two guns in a
# class share a silhouette. Explicit overrides keep the iconic ones recognisable.
SPECIAL = {
    # name: partial spec override
    'AK-M82':      dict(palette='wood', stock='wood', mag='curved', handguard='wood', muzzle='port', sight='irons'),
    'M4-V3':       dict(palette='black', stock='collapsible', mag='straight', handguard='mlok', muzzle='flash', sight='irons'),
    'SCAR-K':      dict(palette='tan', stock='collapsible', mag='straight', handguard='quad', muzzle='brake'),
    'FN FL-82':    dict(palette='black', stock='collapsible', mag='straight', handguard='quad', muzzle='flash'),
    'HK G36V':     dict(palette='black', stock='collapsible', mag='curved', handguard='quad', muzzle='flash'),
    'AUG-A3':      dict(palette='od', bullpup=True, mag='straight', handguard='short'),
    'Typ-95':      dict(palette='black', bullpup=True, mag='curved', handguard='mlok'),
    'QBZ-83':      dict(palette='black', bullpup=True, mag='curved', handguard='mlok'),
    'Galil-V':     dict(palette='blued', stock='solid', mag='curved', handguard='quad'),
    'M870-B':      dict(palette='wood', stock='wood', mag='tube', handguard='tube', pump=True, no_mag=True),
    'SPAS-17':     dict(palette='black', stock='skeleton', mag='tube', handguard='tube', pump=True, no_mag=True),
    'Bnli M4':     dict(palette='black', stock='solid', mag='tube', handguard='tube', no_mag=True),
    'AA-12V':      dict(palette='black', stock='solid', mag='drum', no_mag=False),
    'Siga-12':     dict(palette='black', stock='collapsible', mag='box', handguard='short'),
    'USAS-12X':    dict(palette='black', stock='solid', mag='drum'),
    'KS-23M':      dict(palette='blued', stock='wood', mag='tube', handguard='tube', pump=True, bulky=True, no_mag=True),
    'Msy 500':     dict(palette='black', stock='skeleton', mag='tube', handguard='tube', pump=True, no_mag=True),
    'RPG-8V':      dict(launcher='rpg'),
    'AT5-CS':      dict(launcher='tube'),
    'M203-40':     dict(launcher='gl'),
    'M136-V':      dict(launcher='tube'),
    'Javelin-J2':  dict(launcher='clu'),
    'CG-84V':      dict(launcher='rpg'),
    'SPG-9M':      dict(launcher='tripod'),
    'XM-25V':      dict(launcher='gl'),
    'PDR-9':       dict(palette='black', bullpup=True, mag='straight', handguard='short'),
    'MP7-V2':      dict(palette='black', stock='collapsible', mag='straight', handguard='short'),
    'VMF-45':      dict(palette='black', stock='collapsible', mag='straight', handguard='short'),
    'PDW-2082':    dict(palette='tan', stock='collapsible', mag='straight', handguard='mlok'),
    'FJ P96':      dict(machine_pistol=True, mag='straight', stock='skeleton'),
    'Skorpion-82': dict(machine_pistol=True, mag='straight', stock='skeleton'),
    'Apex .50':    dict(palette='chrome', big_pistol=True, mag='straight'),
    'Lynx .357':   dict(palette='blued', big_pistol=True, revolver=True),
    'Falcon 1911': dict(palette='blued', mag='straight'),
    'Brtt M82X':   dict(palette='tan', stock='sniper', mag='straight', heavy_barrel=True, bipod=True),
    'Chy M200':    dict(palette='od', stock='sniper', mag='short', heavy_barrel=True),
    'M24-V2':      dict(palette='od', stock='sniper', mag='short', heavy_barrel=True),
    'AWM-V':       dict(palette='od', stock='sniper', mag='short', heavy_barrel=True),
    'SVDM-82':     dict(palette='wood', stock='sniper', mag='curved', handguard='wood'),
    'PSG-82':      dict(palette='black', stock='sniper', mag='short', heavy_barrel=True),
    'L96-V1':      dict(palette='od', stock='sniper', mag='short', heavy_barrel=True),
    'M110-SV':     dict(palette='black', stock='sniper', mag='straight', handguard='mlok'),
    'M249-SV':     dict(palette='black', stock='lmg', mag='box', ammo_box=True, bipod=True),
    'PKM-82':      dict(palette='wood', stock='lmg', mag='box', ammo_box=True, bipod=True),
    'M60-V4':      dict(palette='black', stock='solid', mag='box', ammo_box=True, bipod=True),
    'MG-42V':      dict(palette='black', stock='solid', mag='box', ammo_box=True, bipod=True),
    'RPD-74':      dict(palette='wood', stock='wood', mag='drum', bipod=True),
    'Ngev-7':      dict(palette='black', stock='lmg', mag='box', ammo_box=True, bipod=True),
    'L86-V2':      dict(palette='od', bullpup=True, mag='straight', bipod=True),
    'Ameli-9':     dict(palette='blued', stock='solid', mag='box', ammo_box=True, bipod=True),
}


def _spec(name, cls, row):
    rnd = random.Random(_seed(name))
    cal, rpm, mag = row[2], row[9], row[5]
    sp = dict(palette=rnd.choice(['black', 'black', 'blued', 'steel', 'tan', 'od']),
              stock=rnd.choice(['solid', 'collapsible', 'skeleton']),
              mag=rnd.choice(['straight', 'curved', 'short']),
              handguard=rnd.choice(['short', 'mlok', 'quad', 'mlok']),
              muzzle=rnd.choice(['flash', 'brake', 'port']),
              sight='irons', bullpup=False, no_mag=False, pump=False, bipod=False,
              ammo_box=False, heavy_barrel=False, big_pistol=False, revolver=False,
              machine_pistol=False, bulky=False, launcher=None)
    if cls == 'pistol':
        sp.update(stock='none', handguard='short', muzzle='none', sight='irons')
        sp['mag'] = rnd.choice(['straight', 'short'])
    elif cls == 'machine_pistol':
        sp.update(machine_pistol=True, stock=rnd.choice(['skeleton', 'collapsible']),
                  handguard='short', muzzle=rnd.choice(['none', 'port']))
    elif cls == 'pdw':
        sp.update(stock=rnd.choice(['collapsible', 'skeleton']), handguard=rnd.choice(['short', 'mlok']),
                  muzzle=rnd.choice(['flash', 'brake']))
    elif cls == 'assault_rifle':
        sp.update(stock=rnd.choice(['collapsible', 'solid', 'collapsible']),
                  handguard=rnd.choice(['mlok', 'quad', 'mlok']),
                  muzzle=rnd.choice(['flash', 'brake', 'port']))
    elif cls == 'shotgun':
        sp.update(muzzle='none', no_mag=True, mag='tube')
        if 'tube' not in sp['handguard'] and rnd.random() < 0.6:
            sp['handguard'] = 'tube'
    elif cls == 'sniper':
        sp.update(stock=rnd.choice(['sniper', 'solid', 'sniper']), heavy_barrel=True,
                  muzzle=rnd.choice(['brake', 'suppressor', 'brake']),
                  handguard=rnd.choice(['shot_dummy', 'mlok', 'quad']))
        if sp['handguard'] == 'shot_dummy':
            sp['handguard'] = 'quad'
        sp['mag'] = rnd.choice(['short', 'short', 'straight'])
    elif cls == 'lmg':
        sp.update(stock=rnd.choice(['lmg', 'solid']), bipod=True, mag='box', ammo_box=True,
                  handguard=rnd.choice(['quad', 'mlok']), muzzle=rnd.choice(['flash', 'brake']))
    elif cls == 'launcher':
        sp.update(launcher=rnd.choice(['rpg', 'tube', 'gl']))
    if name in SPECIAL:
        sp.update(SPECIAL[name])
    if mag <= 1 and cls != 'launcher':
        sp['mag'] = 'short'
    if cal >= 10.4 and cls in ('pistol', 'machine_pistol'):
        sp['big_pistol'] = True
    return sp


def build_weapon(name, cls, row):
    """Returns (emd_bytes, anchors dict)."""
    sp = _spec(name, cls, row)
    pal = PALETTES[sp['palette']]
    g = Gun()
    rnd = random.Random(_seed(name) ^ 0x5fc3)

    # Overall size knobs from the row: heavier calibre -> chunkier, higher RPM -> shorter.
    cal = float(row[2])
    rpm = float(row[9])
    heavy = min(1.0, cal / 12.0)
    compact = max(0.0, min(1.0, (rpm - 500.0) / 500.0))
    r = 0.0085 + heavy * 0.0045
    rw = r * (1.55 + heavy * 0.35)          # receiver half-width
    rh = r * (2.0 + heavy * 0.55)           # receiver half-height
    bore = 0.010 + heavy * 0.003

    if cls == 'launcher':
        return build_launcher(name, sp, pal, cal, row)

    if sp['launcher'] == 'gl' and cls == 'launcher':
        pass

    # ---------------- receiver length by class
    if cls == 'pistol':
        recv_len = 0.150 + heavy * 0.03 + rnd.uniform(-0.008, 0.008)
    elif cls == 'machine_pistol':
        recv_len = 0.20 + heavy * 0.03
    elif cls == 'pdw':
        recv_len = 0.26 + heavy * 0.02
    elif cls == 'shotgun':
        recv_len = 0.30 + heavy * 0.02
    elif cls == 'sniper':
        recv_len = 0.40 + heavy * 0.04
    elif cls == 'lmg':
        recv_len = 0.46 + heavy * 0.03
    else:  # assault rifle
        recv_len = 0.34 + heavy * 0.03 + rnd.uniform(-0.015, 0.015)

    bullpup = sp['bullpup']
    if bullpup:
        recv_len += 0.10

    recv_z0 = -recv_len * 0.42
    recv_z1 = recv_z0 + recv_len

    # ---------------- receiver body (extruded silhouette with a sloped top rear)
    rear_slope = rnd.uniform(0.010, 0.022)
    top_h = rh * (1.15 if cls in ('sniper', 'lmg') else 1.0)
    outline = [
        (recv_z1, -rh * 0.95),
        (recv_z1 - rear_slope, -rh * 1.05),
        (recv_z1 - 0.01, top_h * 0.55),
        (recv_z1 - 0.05, top_h),
        (recv_z0 + 0.03, top_h),
        (recv_z0, top_h * 0.72),
        (recv_z0 + 0.01, -rh * 0.85),
    ]
    g.prof(outline, -rw, rw, pal['metal'])
    # lower receiver (slimmer, darker)
    g.box((0, -rh * 1.02, (recv_z0 + recv_z1) * 0.5 + 0.01), (rw * 1.45, rh * 0.55, recv_len * 0.72), pal['furn'], 0.005)
    # ejection port + charging handle detail
    g.box((rw * 1.02, rh * 0.45, recv_z0 + recv_len * 0.28), (0.004, rh * 0.42, recv_len * 0.20), pal['accent'], 0.001, g.small)
    g.box((0, rh * 0.20, recv_z1 - 0.035), (0.010, 0.008, 0.05), pal['metal'], 0.002, g.small)
    g.box((-rw * 1.05, 0, recv_z0 + recv_len * 0.36), (0.008, 0.014, 0.05), pal['metal'], 0.003, g.small)  # bolt handle

    # ---------------- barrel + handguard
    if cls == 'pistol' or cls == 'machine_pistol':
        barrel_len = 0.05 + heavy * 0.05 + rnd.uniform(-0.006, 0.01)
        hg_len = 0.0
    elif cls == 'pdw':
        barrel_len = 0.15 + rnd.uniform(-0.02, 0.04)
        hg_len = 0.11
    elif cls == 'shotgun':
        barrel_len = 0.48 + rnd.uniform(-0.05, 0.06)
        hg_len = 0.20
    elif cls == 'sniper':
        barrel_len = 0.58 + rnd.uniform(-0.05, 0.08) + heavy * 0.04
        hg_len = 0.22
    elif cls == 'lmg':
        barrel_len = 0.46 + rnd.uniform(-0.04, 0.06)
        hg_len = 0.24
    else:
        barrel_len = 0.28 + rnd.uniform(-0.03, 0.06)
        hg_len = 0.20 + rnd.uniform(-0.02, 0.03)

    if bullpup:
        # bullpup: trigger/grip forward of the magazine; barrel still exits the front
        hg_len = 0.14
    z_front = recv_z0
    barrel_r = r * (1.35 if sp['heavy_barrel'] else 1.0)
    zb, muzzle_tip = _barrel(g, pal, z_front + 0.01, barrel_len, barrel_r, sp['muzzle'], cy=bore)
    hg_bottom = bore - rh * 0.95
    if hg_len > 0.001:
        _hg_end, hg_bottom = _handguard(g, pal, z_front + 0.005, hg_len, barrel_r, sp['handguard'], cy=bore)
    if cls == 'shotgun' and sp['mag'] == 'tube':
        # magazine tube under the barrel + pump fore-end
        g.rod(z_front, zb + 0.06, barrel_r * 2.05, barrel_r * 2.05, bore - barrel_r * 2.5, 0, pal['metal'], 12)
        if sp['pump']:
            g.box((0, bore - barrel_r * 2.5, z_front - hg_len * 0.55), (barrel_r * 5.6, barrel_r * 4.4, 0.16),
                  pal['furn'], barrel_r * 1.4)
            for k in range(6):
                g.box((0, bore - barrel_r * 2.5, z_front - hg_len * 0.55 - 0.06 + k * 0.024),
                      (barrel_r * 5.9, barrel_r * 4.6, 0.008), pal['metal'], 0.001, g.small)
        else:
            g.box((0, bore - barrel_r * 2.4, z_front - 0.10), (barrel_r * 5.0, barrel_r * 4.0, 0.13), pal['furn'], 0.008)

    # ---------------- top rail / sights / (integral scope for snipers)
    top_y = top_h
    rail_z1 = recv_z1 - 0.055
    rail_z0 = z_front + (0.0 if cls in ('pistol', 'machine_pistol') else 0.02)
    if cls not in ('pistol', 'machine_pistol'):
        _top_rail(g, pal, rail_z0, rail_z1, top_y + 0.004)
    if cls == 'sniper':
        # Long Picatinny rail only: the scope is a real 3-D attachment model (prism_4x /
        # hyb_1x4 / therm_*) that the player fits, so an integral tube would collide with it.
        _top_rail(g, pal, rail_z0, rail_z1, top_y + 0.004)
        for zz in (recv_z0 + 0.10, recv_z1 - 0.16):
            g.box((0, top_y + 0.018, zz), (0.030, 0.010, 0.040), pal['metal'], 0.003, g.small)
    else:
        _sights(g, pal, z_front + 0.045, recv_z1 - 0.06, top_y + 0.008, 'irons', tall=0.013)

    # ---------------- grip + trigger group
    grip_z = recv_z1 - (0.13 if not bullpup else 0.06)
    if cls in ('pistol', 'machine_pistol'):
        grip_z = recv_z1 - 0.06
    _grip(g, pal, grip_z, 'wood' if sp['palette'] == 'wood' else ('straight' if rnd.random() < 0.3 else 'angled'),
          cy=-rh * 0.9)

    # ---------------- magazine
    if sp['mag'] == 'tube' or sp['no_mag']:
        pass
    elif cls in ('pistol', 'machine_pistol'):
        mag_z = grip_z + 0.028
        if sp['revolver']:
            # revolver cylinder
            t = mg.cyl((-0.030, -rh * 0.2, recv_z0 + recv_len * 0.35), (0.030, -rh * 0.2, recv_z0 + recv_len * 0.35),
                       0.038, 0.038, 16, pal['metal'], 2.2)
            g._track(t); g.body.extend(t)
        else:
            _magazine(g, pal, mag_z, 'straight' if sp['mag'] == 'straight' else 'short', cy=-rh * 0.95,
                      drop=0.10 + heavy * 0.03)
    else:
        if bullpup:
            mag_z = recv_z1 - 0.075
        else:
            mag_z = recv_z0 + recv_len * 0.30
        mag_drop = 0.115 + heavy * 0.05
        if sp['mag'] == 'drum':
            _magazine(g, pal, mag_z, 'drum', cy=-rh * 0.95, drop=mag_drop * 1.2)
        elif sp['mag'] == 'box' and sp['ammo_box']:
            g.box((0.058, -rh * 1.7, mag_z + 0.03), (0.062, 0.10, 0.14), pal['metal'], 0.008)
            g.box((0.060, -rh * 1.7, mag_z + 0.03), (0.066, 0.05, 0.09), pal['furn'], 0.006)
            g.box((0.0, -rh * 0.95, mag_z + 0.01), (0.05, 0.04, 0.05), pal['metal'], 0.006)
        else:
            _magazine(g, pal, mag_z, sp['mag'], cy=-rh * 0.95, drop=mag_drop)

    # ---------------- stock
    stock_z = recv_z1
    z_rear = _stock(g, pal, stock_z, sp['stock'], cy=bore - 0.002, r=barrel_r * 1.1, comb_top=top_h - 0.003)

    # ---------------- extras
    if sp['bipod']:
        for sx in (-1, 1):
            g.rod(z_front - hg_len * 0.6, z_front - hg_len * 0.9, 0.006, 0.005, bore - rh * 1.3 - 0.02,
                  0.018 * sx, pal['metal'], 8)
            g.box((0.018 * sx, bore - rh * 1.3 - 0.03, z_front - hg_len * 0.95), (0.02, 0.012, 0.03),
                  pal['metal'], 0.003, g.small)
    if sp['bulky']:
        g.box((0, bore - rh * 0.2, recv_z0 + recv_len * 0.5), (rw * 2.4, rh * 1.5, recv_len * 0.5), pal['furn'], 0.008)

    # ---------------- anchors (unique per weapon; derived from the actual geometry)
    pistol = cls in ('pistol', 'machine_pistol')
    if pistol:
        top_anchor = top_y + 0.012
        fore_z = recv_z0 + recv_len * 0.22
        fore_y = -rh * 0.98
        under_z = recv_z0 + recv_len * 0.34
        grip_mount_z = recv_z0 + recv_len * 0.10
        grip_mount_y = -rh * 1.0
        mag_anchor_z = recv_z1 - 0.062
        mag_anchor_y = -rh * 0.96
    else:
        top_anchor = top_y + 0.010
        fore_z = z_front - (hg_len * 0.62 if hg_len > 0.02 else 0.06)
        fore_y = hg_bottom - 0.002
        under_z = z_front - (hg_len * 0.34 if hg_len > 0.02 else 0.03)
        grip_mount_z = fore_z
        grip_mount_y = fore_y
        if bullpup:
            mag_anchor_z = recv_z1 - 0.075
        else:
            mag_anchor_z = recv_z0 + recv_len * 0.30
        mag_anchor_y = -rh * 0.96
    anchors = {
        'muzzle': (0.0, bore, muzzle_tip + 0.02),
        'optic': (0.0, top_anchor, recv_z0 + recv_len * 0.34),
        'mag': (0.0, mag_anchor_y, mag_anchor_z),
        'grip': (0.0, grip_mount_y, grip_mount_z),
        'underbarrel': (0.0, fore_y, under_z),
    }
    return g, anchors, z_rear


def build_launcher(name, sp, pal, cal, row):
    g = Gun()
    kind = sp.get('launcher') or 'tube'
    rnd = random.Random(_seed(name) ^ 0x77)
    if kind == 'rpg':
        # rocket launcher: fat tube, flared muzzle, shoulder rest
        rr = 0.045 + (cal / 100.0) * 0.02
        g.rod(0.34, -0.42, rr, rr, 0.02, 0, pal['furn'], 18)
        g.rod(-0.42, -0.50, rr * 1.0, rr * 1.35, 0.02, 0, pal['metal'], 18)
        g.rod(0.34, 0.44, rr * 1.25, rr * 1.15, 0.02, 0, pal['metal'], 18)
        g.box((0, 0.02 + rr + 0.012, -0.10), (0.03, 0.024, 0.24), pal['metal'], 0.005)   # sight rail
        g.box((0, 0.02 + rr + 0.038, -0.12), (0.026, 0.030, 0.08), pal['furn'], 0.006)   # optic block
        g.box((0, 0.02 + rr + 0.036, 0.10), (0.020, 0.026, 0.03), pal['metal'], 0.004, g.small)
        # pistol grip + trigger guard
        g.prof([(0.12, 0.02 - rr), (0.09, 0.02 - rr), (0.06, 0.02 - rr - 0.11), (0.10, 0.02 - rr - 0.115),
                (0.135, 0.02 - rr - 0.045)], -0.017, 0.017, pal['furn'])
        g.box((0, 0.02 - rr - 0.055, 0.155), (0.010, 0.036, 0.06), pal['metal'], 0.002, g.small)
        g.box((0, 0.02 - rr - 0.072, 0.125), (0.010, 0.010, 0.09), pal['metal'], 0.002, g.small)
        # fore grip + shoulder rest
        g.box((0, 0.02 - rr - 0.045, -0.20), (0.032, 0.09, 0.055), pal['furn'], 0.006)
        g.box((0, 0.02 - rr - 0.030, 0.255), (0.05, 0.11, 0.06), pal['furn'], 0.008)
        anchors = {
            'muzzle': (0.0, 0.02, -0.50),
            'optic': (0.0, 0.02 + rr + 0.052, -0.12),
            'mag': (0.0, 0.02 - rr - 0.02, 0.10),
            'grip': (0.0, 0.02 - rr - 0.05, -0.22),
            'underbarrel': (0.0, 0.02 - rr - 0.05, -0.14),
        }
        return g, anchors, 0.34
    if kind == 'clu':
        # Javelin-style CLU: box launcher on a pivot
        g.box((0, 0.03, 0.0), (0.13, 0.13, 0.92), pal['furn'], 0.02)
        g.box((0, 0.03, -0.48), (0.145, 0.145, 0.06), pal['metal'], 0.018)
        g.box((0, 0.03, 0.48), (0.145, 0.145, 0.05), pal['metal'], 0.018)
        g.box((0, 0.03 + 0.082, 0.02), (0.05, 0.036, 0.42), pal['metal'], 0.008)   # top rail/CLU
        g.box((0, 0.03 + 0.112, -0.06), (0.07, 0.06, 0.20), pal['furn'], 0.010)    # sight unit
        g.box((0, 0.03 + 0.118, -0.16), (0.05, 0.05, 0.02), pal['accent'], 0.004, g.small)
        g.prof([(0.16, -0.05), (0.12, -0.05), (0.09, -0.17), (0.13, -0.175), (0.175, -0.10)], -0.019, 0.019, pal['furn'])
        g.box((0, -0.03, -0.02), (0.032, 0.10, 0.06), pal['furn'], 0.006)          # fore grip
        anchors = {'muzzle': (0.0, 0.03, -0.52), 'optic': (0.0, 0.03 + 0.10, -0.06),
                   'mag': (0.0, -0.03, 0.05), 'grip': (0.0, -0.02, -0.04), 'underbarrel': (0.0, -0.04, 0.02)}
        return g, anchors, 0.48
    if kind == 'tripod':
        # SPG-9 style: long thin tube with a tripod yoke
        rr = 0.032
        g.rod(0.30, -0.62, rr, rr, 0.02, 0, pal['metal'], 16)
        g.rod(-0.62, -0.70, rr, rr * 1.3, 0.02, 0, pal['metal'], 16)
        g.rod(0.30, 0.40, rr * 1.2, rr * 1.05, 0.02, 0, pal['metal'], 16)
        g.box((0, 0.02 - rr - 0.03, 0.02), (0.05, 0.07, 0.10), pal['furn'], 0.008)   # yoke
        g.prof([(0.22, 0.02 - rr), (0.185, 0.02 - rr), (0.155, 0.02 - rr - 0.10), (0.195, 0.02 - rr - 0.105),
                (0.235, 0.02 - rr - 0.04)], -0.016, 0.016, pal['furn'])
        g.box((0, 0.02 + rr + 0.012, -0.16), (0.028, 0.022, 0.22), pal['metal'], 0.004)
        for sd in (-1, 1):
            g.rod(0.0, -0.16 + sd * 0.0, 0.006, 0.006, -0.20, sd * 0.16, pal['metal'], 6)
        anchors = {'muzzle': (0.0, 0.02, -0.70), 'optic': (0.0, 0.02 + rr + 0.026, -0.16),
                   'mag': (0.0, -0.06, 0.05), 'grip': (0.0, -0.08, -0.10), 'underbarrel': (0.0, -0.06, 0.02)}
        return g, anchors, 0.40
    # 'gl' / 'tube' default: underbarrel-style tube launcher as a standalone weapon
    rr = 0.028
    g.rod(0.20, -0.34, rr, rr, 0.02, 0, pal['metal'], 16)
    g.rod(-0.34, -0.40, rr * 1.05, rr * 1.25, 0.02, 0, pal['metal'], 16)
    g.box((0, 0.02 + rr + 0.006, -0.02), (0.03, 0.018, 0.30), pal['metal'], 0.004)
    g.prof([(0.14, -0.01), (0.10, -0.01), (0.075, -0.13), (0.115, -0.135), (0.155, -0.06)], -0.017, 0.017, pal['furn'])
    g.box((0, -0.035, -0.06), (0.034, 0.085, 0.06), pal['furn'], 0.006)
    g.prof([(0.20, 0.0), (0.26, -0.02), (0.27, 0.05), (0.21, 0.06)], -0.020, 0.020, pal['furn'])  # small stock
    anchors = {'muzzle': (0.0, 0.02, -0.40), 'optic': (0.0, 0.02 + rr + 0.022, -0.02),
               'mag': (0.0, -0.02, 0.05), 'grip': (0.0, -0.05, -0.09), 'underbarrel': (0.0, -0.04, 0.0)}
    return g, anchors, 0.26


def _finish(g):
    return [(g.body + g.small, 'tex/metal.etx')]


def weapon_emd(name, cls, row):
    g, anchors, z_rear = build_weapon(name, cls, row)
    return _finish(g), anchors


ANCHOR_ORDER = ('muzzle', 'optic', 'mag', 'grip', 'underbarrel')


def anchors_str(name, cls, row):
    """Serialised per-weapon mount points for the Lua weapon definition (v2 model anchors)."""
    _m, anchors, _rig, _meta = build_vmodel(name, cls, row)
    return '|'.join('%s:%.4f,%.4f,%.4f' % ((k,) + tuple(anchors[k])) for k in ('muzzle', 'optic', 'mag', 'grip', 'underbarrel'))


# ---------------------------------------------------------------- attachments
def attach_emd(name, category, underbarrel=''):
    """Real 3-D models for every attachment slot (was a single 4 cm box for all 38)."""
    rnd = random.Random(_seed(name))
    pal = PALETTES[rnd.choice(['black', 'black', 'blued', 'tan', 'od'])]
    g = Gun()

    if category == 'suppressor':
        rr = 0.016 + rnd.uniform(0.0, 0.006)
        ln = 0.15 + rnd.uniform(0.0, 0.07)
        g.rod(0.02, -ln, rr, rr, 0.0, 0, pal['metal'], 16)
        g.rod(-ln, -ln - 0.012, rr * 0.86, rr * 0.80, 0.0, 0, pal['accent'], 16)
        g.rod(0.02, 0.035, rr * 0.85, rr * 0.85, 0.0, 0, pal['metal'], 14)
        for k in range(int(4 + rnd.randint(0, 3))):
            zz = -0.02 - k * (ln * 0.18)
            t = mg.cyl((0, 0, zz), (0, 0, zz - 0.004), rr * 1.08, rr * 1.08, 16, pal['accent'], 2.2, caps=False)
            g._track(t); g.body.extend(t)
        if 'thermal' in name:
            t = mg.cyl((0, 0, -ln * 0.5), (0, 0, -ln * 0.5 - 0.05), rr * 1.22, rr * 1.22, 16, TAN, 2.2)
            g._track(t); g.body.extend(t)
    elif category == 'flash_hider':
        rr = 0.013 + rnd.uniform(0, 0.004)
        g.rod(0.02, 0.012, rr, rr, 0, 0, pal['metal'], 14)
        g.rod(0.012, -0.030, rr * 1.15, rr * 1.5, 0, 0, pal['metal'], 14)
        n = 4 + rnd.randint(0, 2)
        for k in range(n):
            a = k / float(n) * math.pi * 2
            g.box((math.cos(a) * rr * 1.7, math.sin(a) * rr * 1.7, -0.034),
                  (rr * 0.9, rr * 0.9, 0.030), pal['accent'], 0.002, g.small)
    elif category == 'compensator':
        rr = 0.014 + rnd.uniform(0, 0.004)
        g.rod(0.02, 0.010, rr, rr, 0, 0, pal['metal'], 14)
        g.box((0, 0, -0.022), (rr * 2.4, rr * 1.9, 0.056), pal['metal'], 0.003)
        for k in range(3):
            g.box((0, rr * 0.85, -0.006 - k * 0.016), (rr * 2.0, 0.006, 0.010), pal['furn'], 0.001, g.small)
        g.box((0, -rr * 0.9, -0.030), (rr * 2.2, 0.006, 0.016), pal['metal'], 0.001, g.small)
    elif category in ('red_dot', 'holo'):
        # real 3-D reflex / holographic sight: base, hood frame, glass, emitter
        hood_w = 0.030 if category == 'red_dot' else 0.040
        hood_h = 0.030 if category == 'red_dot' else 0.042
        g.box((0, 0.006, 0), (0.034, 0.012, 0.062), pal['metal'], 0.004)           # mount base
        g.box((0, 0.014, 0.010), (0.030, 0.010, 0.030), pal['furn'], 0.003)        # battery housing
        if category == 'holo':
            g.box((0, 0.020 + hood_h * 0.5, -0.022), (hood_w, hood_h, 0.036), pal['furn'], 0.006)
            g.box((0, 0.020 + hood_h * 0.5, -0.041), (hood_w * 0.86, hood_h * 0.80, 0.006), pal['metal'], 0.002)
            g.box((0, 0.020 + hood_h * 0.5, -0.043), (hood_w * 0.70, hood_h * 0.64, 0.003), (0.35, 0.60, 0.75), 0.0, g.small)
        else:
            # open top frame: thin arch with a slanted glass window
            g.box((0, 0.024 + hood_h * 0.5, -0.020), (0.006, hood_h, 0.026), pal['metal'], 0.002, g.small)
            for sx in (-1, 1):
                g.box((sx * hood_w * 0.5, 0.024 + hood_h * 0.45, -0.020), (0.006, hood_h * 0.95, 0.026),
                      pal['metal'], 0.002, g.small)
            g.box((0, 0.024 + hood_h * 0.88, -0.020), (hood_w, 0.006, 0.026), pal['metal'], 0.002, g.small)
            g.box((0, 0.024 + hood_h * 0.42, -0.029), (hood_w * 0.86, hood_h * 0.78, 0.003), (0.35, 0.60, 0.75), 0.0, g.small)
        # knobs
        for sx in (-1, 1):
            g.box((sx * 0.018, 0.012, 0.010), (0.006, 0.010, 0.010), pal['accent'], 0.002, g.small)
    elif category in ('prismatic', 'hybrid'):
        # magnified prism scope: tube with objective bell, eyepiece, turrets, mount rings
        rr = 0.019
        ln = 0.16 if category == 'prismatic' else 0.13
        g.rod(0.02, -ln, rr, rr, 0.028, 0, pal['metal'], 16)
        g.rod(0.02, 0.055, rr * 1.18, rr * 1.18, 0.028, 0, pal['metal'], 16)
        g.rod(-ln, -ln - 0.045, rr * 1.32, rr * 1.42, 0.028, 0, pal['metal'], 16)
        # lens glass
        t = mg.cyl((0, 0.028, -ln - 0.048), (0, 0.028, -ln - 0.046), rr * 1.25, rr * 1.25, 16, (0.10, 0.30, 0.42), 2.2)
        g._track(t); g.small.extend(t)
        # turrets
        g.box((0, 0.028 + rr + 0.010, 0.0), (0.014, 0.018, 0.018), pal['accent'], 0.003, g.small)
        g.box((rr + 0.008, 0.028, 0.0), (0.018, 0.014, 0.018), pal['accent'], 0.003, g.small)
        # rings
        for zz in (0.01, -ln + 0.02):
            g.box((0, 0.010, zz), (0.030, 0.028, 0.018), pal['metal'], 0.004)
        if category == 'hybrid':
            # piggyback micro red dot on top
            g.box((0, 0.028 + rr + 0.030, 0.0), (0.022, 0.010, 0.030), pal['metal'], 0.003)
            for sx in (-1, 1):
                g.box((sx * 0.11 * 0.5, 0.028 + rr + 0.044, 0.0), (0.004, 0.018, 0.020), pal['metal'], 0.001, g.small)
            g.box((0, 0.028 + rr + 0.052, 0.0), (0.022, 0.004, 0.020), pal['metal'], 0.001, g.small)
    elif category == 'thermal':
        # thermal sight: chunky housing, big objective lens, eyepiece cup, battery pack
        g.box((0, 0.030, -0.020), (0.058, 0.060, 0.13), pal['furn'], 0.008)
        g.box((0, 0.030, 0.045), (0.046, 0.048, 0.035), pal['metal'], 0.006)
        g.rod(-0.085, -0.105, 0.026, 0.028, 0.030, 0, pal['metal'], 16)
        t = mg.cyl((0, 0.030, -0.106), (0, 0.030, -0.108), 0.024, 0.024, 16, (0.08, 0.42, 0.38), 2.2)
        g._track(t); g.small.extend(t)
        g.box((0, 0.008, 0.0), (0.034, 0.014, 0.07), pal['metal'], 0.004)      # mount
        g.box((0.032, 0.030, 0.010), (0.014, 0.030, 0.040), pal['furn'], 0.004)  # battery
        for k in range(3):
            g.box((0, 0.056, -0.05 + k * 0.016), (0.022, 0.006, 0.010), pal['accent'], 0.001, g.small)
    elif category == 'ext_mag':
        if 'drum' in name:
            t = mg.cyl((-0.045, 0, 0.02), (0.045, 0, 0.02), 0.060, 0.060, 18, pal['metal'], 2.2)
            g._track(t); g.body.extend(t)
            g.box((0, 0.052, 0.02), (0.05, 0.03, 0.05), pal['metal'], 0.006)
        else:
            ln = 0.20 if name == 'ext_1' else 0.26
            g.box((0, -ln * 0.5, 0), (0.026, ln, 0.052), pal['metal'], 0.005)
            g.box((0, -ln + 0.010, 0), (0.032, 0.014, 0.060), pal['furn'], 0.003)
            for k in range(int(ln / 0.05)):
                g.box((0.014, -0.03 - k * 0.05, 0), (0.004, 0.012, 0.040), pal['furn'], 0.001, g.small)
    elif category == 'grip':
        if 'vert' in name:
            g.rod(0.02, -0.10, 0.017, 0.015, 0.0, 0, pal['furn'], 14)
            g.box((0, -0.108, 0), (0.040, 0.016, 0.046), pal['metal'], 0.004)
            for k in range(4):
                t = mg.cyl((0, 0, -0.02 - k * 0.022), (0, 0, -0.024 - k * 0.022), 0.019, 0.019, 14, pal['metal'], 2.2, caps=False)
                g._track(t); g.body.extend(t)
            g.box((0, 0.026, 0), (0.030, 0.016, 0.060), pal['metal'], 0.004)   # rail clamp
        else:
            # angled foregrip
            g.prof([(0.04, 0.020), (0.04, -0.012), (-0.02, -0.060), (-0.055, -0.045), (-0.01, 0.010)],
                   -0.016, 0.016, pal['furn'])
            g.box((0, 0.022, 0.012), (0.030, 0.016, 0.050), pal['metal'], 0.004)
    elif category == 'underbarrel':
        if underbarrel == 'shotgun':
            rr = 0.017
            g.rod(0.02, -0.30, rr, rr, -0.015, 0, pal['metal'], 14)
            g.rod(0.02, 0.05, rr * 1.1, rr * 1.1, -0.015, 0, pal['metal'], 14)
            g.box((0, 0.020, 0.0), (0.028, 0.016, 0.30), pal['furn'], 0.004)      # pump/handguard
            for k in range(7):
                g.box((0, 0.020 + 0.008, 0.12 - k * 0.03), (0.030, 0.006, 0.014), pal['metal'], 0.001, g.small)
            g.box((0, 0.030, 0.06), (0.022, 0.022, 0.06), pal['metal'], 0.004)    # rail clamp
            g.box((0, 0.030, -0.14), (0.022, 0.020, 0.05), pal['metal'], 0.004)
        elif underbarrel == 'grenade':
            rr = 0.020
            g.rod(0.02, -0.26, rr, rr, -0.020, 0, pal['metal'], 16)
            g.rod(-0.26, -0.29, rr, rr * 1.25, -0.020, 0, pal['metal'], 16)
            g.rod(0.02, 0.045, rr * 1.05, rr * 1.05, -0.020, 0, pal['metal'], 16)
            g.box((0, 0.014, 0.02), (0.030, 0.020, 0.22), pal['furn'], 0.005)     # frame
            g.box((0, 0.002, -0.03), (0.026, 0.026, 0.05), pal['metal'], 0.004)   # ladder sight block
            # trigger + guard under the frame
            g.box((0, -0.048, 0.055), (0.010, 0.030, 0.012), pal['accent'], 0.002, g.small)
            g.box((0, -0.064, 0.045), (0.010, 0.010, 0.040), pal['metal'], 0.002, g.small)
            if '20' in name:
                g.rod(-0.29, -0.33, rr * 0.8, rr * 0.9, -0.020, 0, pal['metal'], 14)
        elif underbarrel == 'flamethrower':
            g.rod(0.02, -0.20, 0.018, 0.014, -0.018, 0, pal['metal'], 14)
            g.rod(-0.20, -0.25, 0.014, 0.022, -0.018, 0, pal['metal'], 14)
            g.box((0, -0.018, -0.262), (0.028, 0.028, 0.010), pal['furn'], 0.003)  # nozzle
            g.rod(0.06, -0.02, 0.030, 0.030, -0.058, 0, TAN, 14)                    # fuel tank
            g.box((0, 0.020, 0.0), (0.028, 0.016, 0.22), pal['metal'], 0.004)
            g.box((0, -0.036, 0.02), (0.022, 0.070, 0.03), pal['metal'], 0.004)
            g.box((0.040, -0.030, 0.02), (0.010, 0.012, 0.05), pal['accent'], 0.002, g.small)
        else:
            g.box((0, 0, -0.05), (0.04, 0.04, 0.20), pal['metal'], 0.006)
    else:
        g.box((0, 0, 0), (0.04, 0.04, 0.12), pal['metal'], 0.006)

    return _finish(g)


# ====================================================================== v2 models
# The first-person "view" model (v_*) and the shared skeleton.  The hand models
# (c_arms_*) are bound to the same skeleton, so they follow every animation the view
# model plays (weapon sway, fire recoil, reload dip, melee swing).
#
# Skeleton (weapon space, +X right / +Y up / -Z forward, origin in the receiver):
#   0 root_receiver   - the whole gun (sway / dip)
#   1 butt            - shoulder stock
#   2 bolt            - bolt carrier / charging handle (recoil, hold-open)
#   3 trigger         - trigger blade
#   4 mag             - magazine (reload drop)
#   5 slide           - pistol slide (recoil) / pump fore-end (shotguns)
#   6 hand_r          - right-hand grip point (carried by the c_arms model)
#   7 hand_l          - left-hand support point (carried by the c_arms model)
import gunparts as gp
import meshgen as _mg
import math as _math

VP = 0   # bone: root (receiver)
VB = 1   # bone: butt
VBO = 2  # bone: bolt / slide
VTR = 3  # bone: trigger
VMG = 4  # bone: magazine
VHR = 5  # bone: hand right
VHL = 6  # bone: hand left

BONE_NAMES = ['root', 'butt', 'bolt', 'trigger', 'mag', 'hand_r', 'hand_l']
BONE_PARENT = [-1, 0, 0, 0, 0, 0, 0]


def _q_axis(axis, deg):
    """Unit quaternion (x,y,z,w) for a rotation about `axis` by `deg` degrees."""
    a = _math.radians(deg) * 0.5
    sn = _math.sin(a)
    if axis == 'x':
        return (sn, 0.0, 0.0, _math.cos(a))
    if axis == 'y':
        return (0.0, sn, 0.0, _math.cos(a))
    return (0.0, 0.0, sn, _math.cos(a))


def _q_mul(a, b):
    ax, ay, az, aw = a; bx, by, bz, bw = b
    return (aw*bx + ax*bw + ay*bz - az*by,
            aw*by - ax*bz + ay*bw + az*bx,
            aw*bz + ax*by - ay*bx + az*bw,
            aw*bw - ax*bx - ay*by - az*bz)


def _vmodel_anims(pivot, bolt_z, bolt_y, mag_y, slide_len=0.045, has_slide=False, has_bolt=True,
                  prof=None):
    """Animation clips for one view model.  Keys only move the parts that exist.

    Every gun gets its OWN clips: `prof` (built per weapon by _anim_profile) carries the
    character of this piece - weight, class, caliber, cyclic rate, magazine size, barrel
    length, break-action / bolt-action / pump / auto - and drives the durations, amplitudes
    and phases of idle, fire, reload, draw, melee and inspect.  A 7.62 LMG sways heavy and
    slow, a PDW flicks quick and tight, a break-open shotgun swings its barrel up, a
    bolt rifle works the handle, and every weapon's inspect has its own roll/tilt/roll-back
    angles and beat timing."""
    if prof is None:
        prof = dict(heavy=0.4, cls='assault_rifle', rpm=650.0, mag=30, caliber=5.56, length=0.8,
                    phase=0.0, brk=False, bolt_act=False, pump=False, auto=True,
                    sway=1.0, kick=1.0, roll=1.0, tilt=1.0, inspect_dur=2.0, draw_dur=0.55,
                    reload_dur=2.0, melee_dur=0.50, magdrop=1.0, seed=0.0)
    heavy = prof['heavy']
    sway = prof['sway']; kick = prof['kick']; roll = prof['roll']; tilt = prof['tilt']
    ph = prof['phase']
    def jit(k, a):                      # per-weapon jitter keyed on a stable seed
        return _math.sin(prof['seed'] * (k * 1.73 + 0.37) + k) * a
    anims = []
    # --- idle: subtle breathing sway of the whole gun (loops) -------------------------
    idle_dur = 3.2 + 1.6 * (1.0 - min(1.0, prof['rpm'] / 900.0)) + jit(1, 0.25)
    aidle = 0.0016 * sway * (1.0 + 0.9 * heavy)
    an = (0.0005 * sway) * (1.0 + 0.6 * heavy)
    anims.append(dict(name='idle', dur=idle_dur, loop=True,
                      tracks=[(VP, [(0.0, (0, 0, 0), (0, 0, 0, 1)),
                                    (idle_dur * 0.25, (0.0004 * sway, aidle, 0.0), _q_axis('x', 0.35 * tilt + jit(2, 0.06))),
                                    (idle_dur * 0.50, (0.0, 0.0, an + jit(3, 0.0003)), _q_axis('z', jit(4, 0.25))),
                                    (idle_dur * 0.75, (-0.0004 * sway, -aidle, 0.0), _q_axis('x', -0.35 * tilt + jit(2, 0.06))),
                                    (idle_dur, (0, 0, 0), (0, 0, 0, 1))])]))
    # --- fire: short sharp kick + bolt/slide travel then return ------------------------
    # Cyclic-rate aware kick: 500 rpm guns punch slow and hard, 900+ rpm guns snap quick.
    # 900+ rpm: quick snap (~0.11 s) .. 45 rpm bolt guns / launchers: heavy lurch (~0.21 s).
    f_dur = max(0.09, min(0.24, 0.105 + 0.07 * (1.0 - min(1.0, prof['rpm'] / 1000.0))
                                           + 0.055 * heavy + jit(17, 0.012)))
    kz = (0.016 + 0.006 * heavy) * kick
    ky = (0.0028 + 0.0022 * heavy) * kick
    ka = (2.1 + 1.6 * heavy + 0.7 * roll) * kick
    tr = [(VP, [(0.0, (0, 0, 0), (0, 0, 0, 1)),
                (0.030 * (0.85 + 0.3 * heavy), (0.0, ky, kz), _q_axis('x', ka)),
                (0.075 * (0.85 + 0.3 * heavy), (0.0, ky * 0.28, kz * 0.40), _q_axis('x', ka * 0.30)),
                (f_dur, (0, 0, 0), (0, 0, 0, 1))])]
    if has_slide:
        sl = slide_len * (1.0 + 0.25 * heavy + jit(5, 0.08))
        tr.append((VBO, [(0.0, (0, bolt_y, bolt_z), (0, 0, 0, 1)),
                         (0.020, (0, bolt_y, bolt_z + sl), (0, 0, 0, 1)),
                         (0.060, (0, bolt_y, bolt_z + sl * 0.90), (0, 0, 0, 1)),
                         (0.090, (0, bolt_y, bolt_z), (0, 0, 0, 1))]))
    elif has_bolt:
        bh = 0.022 + 0.018 * heavy + jit(6, 0.006)
        tr.append((VBO, [(0.0, (0, bolt_y, bolt_z), (0, 0, 0, 1)),
                         (0.016, (0, bolt_y, bolt_z + bh), (0, 0, 0, 1)),
                         (0.050, (0, bolt_y, bolt_z + bh), (0, 0, 0, 1)),
                         (0.080, (0, bolt_y, bolt_z), (0, 0, 0, 1))]))
    pull = 12.0 + 8.0 * heavy
    tr.append((VTR, [(0.0, (0, 0, 0), (0, 0, 0, 1)),
                     (0.012, (0, 0, 0), _q_axis('x', pull)),
                     (0.060, (0, 0, 0), (0, 0, 0, 1))]))
    anims.append(dict(name='fire', dur=f_dur, loop=False, tracks=tr))
    # --- reload: gun dips, magazine drops, bolt is racked, gun returns ----------------
    dipY = -(0.026 + 0.020 * heavy + jit(7, 0.005))
    dipZ = 0.010 + 0.008 * heavy
    dipA = -(9.0 + 9.0 * heavy + 3.0 * tilt)
    if prof['brk']:
        # Break-open shotgun / grenade tube: the barrel block hinges down, no magazine.
        tr = [(VP, [(0.0, (0, 0, 0), (0, 0, 0, 1)),
                    (0.25, (0.0, dipY, dipZ), _q_axis('x', dipA)),
                    (1.35, (0.0, dipY * 1.15, dipZ * 1.1), _q_axis('x', dipA * 1.15)),
                    (1.65, (0.0, dipY * 0.75, dipZ), _q_axis('x', dipA * 0.6)),
                    (2.00, (0, 0, 0), (0, 0, 0, 1))])]
        tr.append((VBO, [(0.0, (0, bolt_y, bolt_z), (0, 0, 0, 1)),
                         (0.30, (0, bolt_y, bolt_z), (0, 0, 0, 1)),
                         (0.55, (0, bolt_y - 0.02, bolt_z + 0.01), _q_axis('x', 26.0)),
                         (1.15, (0, bolt_y - 0.02, bolt_z + 0.01), _q_axis('x', 26.0)),
                         (1.35, (0, bolt_y, bolt_z), (0, 0, 0, 1)),
                         (2.0, (0, bolt_y, bolt_z), (0, 0, 0, 1))]))
    elif prof['bolt_act']:
        # Bolt-action rifle: the bolt handle is lifted, drawn back and pushed home.
        tr = [(VP, [(0.0, (0, 0, 0), (0, 0, 0, 1)),
                    (0.22, (0.0, dipY * 0.6, dipZ), _q_axis('x', dipA * 0.5)),
                    (0.55, (0.0, dipY * 0.8, dipZ), _q_mul(_q_axis('x', dipA * 0.6), _q_axis('y', 10.0 + 6.0 * roll))),
                    (1.30, (0.0, dipY * 0.8, dipZ), _q_mul(_q_axis('x', dipA * 0.6), _q_axis('y', 8.0 + 4.0 * roll))),
                    (1.70, (0.0, dipY * 0.3, dipZ * 0.8), _q_axis('x', dipA * 0.3)),
                    (2.00, (0, 0, 0), (0, 0, 0, 1))])]
        tr.append((VBO, [(0.0, (0, bolt_y, bolt_z), (0, 0, 0, 1)),
                         (0.30, (0, bolt_y, bolt_z), (0, 0, 0, 1)),
                         (0.45, (0, bolt_y + 0.02, bolt_z), _q_axis('y', -40.0)),
                         (0.75, (0, bolt_y + 0.02, bolt_z + 0.075 + 0.02 * heavy), _q_axis('y', -40.0)),
                         (1.10, (0, bolt_y + 0.02, bolt_z + 0.075 + 0.02 * heavy), _q_axis('y', -40.0)),
                         (1.35, (0, bolt_y, bolt_z), (0, 0, 0, 1)),
                         (2.0, (0, bolt_y, bolt_z), (0, 0, 0, 1))]))
    else:
        tr = [(VP, [(0.0, (0, 0, 0), (0, 0, 0, 1)),
                    (0.25, (0.0, dipY, dipZ), _q_axis('x', dipA)),
                    (1.35, (0.0, dipY * 1.12, dipZ * 1.1), _q_axis('x', dipA * 1.15)),
                    (1.65, (0.0, dipY * 0.75, dipZ), _q_axis('x', dipA * 0.55)),
                    (2.00, (0, 0, 0), (0, 0, 0, 1))])]
        mg_drop = -(0.13 + 0.06 * heavy) * prof['magdrop'] + jit(8, 0.012)
        mg_up = 0.006 + 0.010 * prof['magdrop']
        tr.append((VMG, [(0.0, (0, 0, 0), (0, 0, 0, 1)),
                         (0.20, (0, 0, 0), (0, 0, 0, 1)),
                         (0.42, (0, mg_drop, 0.01), _q_axis('x', 12.0 + 6.0 * heavy)),
                         (0.95, (0, mg_drop, 0.01), _q_axis('x', 8.0 + 4.0 * heavy)),
                         (1.22, (0, mg_up, 0), _q_axis('x', 0.0)),
                         (1.32, (0, 0, 0), (0, 0, 0, 1)),
                         (2.0, (0, 0, 0), (0, 0, 0, 1))]))
    if has_slide and not prof['brk']:
        tr.append((VBO, [(0.0, (0, bolt_y, bolt_z), (0, 0, 0, 1)),
                         (1.50, (0, bolt_y, bolt_z), (0, 0, 0, 1)),
                         (1.60, (0, bolt_y, bolt_z + slide_len), (0, 0, 0, 1)),
                         (1.72, (0, bolt_y, bolt_z), (0, 0, 0, 1)),
                         (2.0, (0, bolt_y, bolt_z), (0, 0, 0, 1))]))
    elif has_bolt and not prof['brk'] and not prof['bolt_act']:
        rk = 0.026 + 0.022 * heavy + jit(9, 0.004)
        tr.append((VBO, [(0.0, (0, bolt_y, bolt_z), (0, 0, 0, 1)),
                         (1.50, (0, bolt_y, bolt_z), (0, 0, 0, 1)),
                         (1.58, (0, bolt_y, bolt_z + rk), (0, 0, 0, 1)),
                         (1.68, (0, bolt_y, bolt_z), (0, 0, 0, 1)),
                         (2.0, (0, bolt_y, bolt_z), (0, 0, 0, 1))]))
    anims.append(dict(name='reload', dur=2.0, loop=False, tracks=tr))
    # --- draw / equip: gun swings up from below ---------------------------------------
    dr_dur = prof['draw_dur']
    dr_y = -(0.11 + 0.06 * heavy + jit(10, 0.01))
    dr_a = -(30.0 + 16.0 * heavy)
    anims.append(dict(name='draw', dur=dr_dur, loop=False,
                      tracks=[(VP, [(0.0, (0.01 * prof['magdrop'], dr_y, 0.02), _q_axis('x', dr_a)),
                                    (dr_dur * 0.55, (0.0, dr_y * 0.22, 0.005), _q_axis('x', dr_a * 0.2)),
                                    (dr_dur, (0, 0, 0), (0, 0, 0, 1))])]))
    # --- melee: butt-stroke swipe ------------------------------------------------------
    me_dur = prof['melee_dur']
    sw = 1.0 + 0.55 * heavy + jit(11, 0.12)
    anims.append(dict(name='melee', dur=me_dur, loop=False,
                      tracks=[(VP, [(0.0, (0, 0, 0), (0, 0, 0, 1)),
                                    (me_dur * 0.28, (-0.03 * sw, 0.02 * sw, -0.05 * sw),
                                     _q_mul(_q_axis('y', 20.0 * sw), _q_axis('x', 12.0 * sw))),
                                    (me_dur * 0.60, (0.05 * sw, -0.01 * sw, 0.07 * sw),
                                     _q_mul(_q_axis('y', -28.0 * sw), _q_axis('x', -14.0 * sw))),
                                    (me_dur, (0, 0, 0), (0, 0, 0, 1))])]))
    # --- inspect: roll the gun to show the left side ----------------------------------
    in_dur = prof['inspect_dur']
    y1 = (20.0 + 12.0 * roll + jit(12, 5.0))
    z1 = (14.0 + 14.0 * tilt * (1.0 + 0.5 * heavy) + jit(13, 4.0))
    y2 = -(10.0 + 12.0 * roll + jit(14, 5.0))
    z2 = -(8.0 + 14.0 * tilt * (1.0 + 0.5 * heavy) + jit(15, 4.0))
    lift = 0.008 + 0.014 * heavy + jit(16, 0.003)
    pull = 0.012 + 0.016 * heavy
    anims.append(dict(name='inspect', dur=in_dur, loop=False,
                      tracks=[(VP, [(0.0, (0, 0, 0), (0, 0, 0, 1)),
                                    (in_dur * 0.30, (0.0, lift, pull), _q_mul(_q_axis('y', y1), _q_axis('z', z1))),
                                    (in_dur * 0.70, (0.0, lift * 0.8, pull * 0.85), _q_mul(_q_axis('y', y2), _q_axis('z', z2))),
                                    (in_dur, (0, 0, 0), (0, 0, 0, 1))])]))
    return anims


def _anim_profile(name, cls, row, sp, rest):
    """Per-weapon animation character for _vmodel_anims.  Everything that makes one gun
    move differently from another lives here: weight (caliber + class), cyclic rate,
    magazine size (how far the mag has to drop), barrel/overall length, action type
    (break-open, bolt-action, pump, auto) and a stable per-name seed so every weapon's
    idle / fire / reload / draw / melee / inspect clips are their OWN, not a shared copy."""
    cal = float(row[2]); rpm = float(row[9]); mag = int(row[5])
    heavy = min(1.0, cal / 12.0)
    rnd = random.Random(_seed(name) ^ 0x2b1f)
    length = max(0.30, rest['butt'][2] - rest['hand_l'][2])
    brk = cls == 'shotgun' and sp.get('mag') == 'tube' and not sp.get('pump') or sp.get('revolver', False)
    bolt_act = cls == 'sniper'
    pump = bool(sp.get('pump', False))
    auto = bool(row[10]) if len(row) > 10 else True
    # Uniqueness knobs: bounded random multipliers keyed on the weapon name.
    prof = dict(
        heavy=heavy, cls=cls, rpm=rpm, mag=mag, caliber=cal, length=length,
        phase=rnd.uniform(0.0, 6.283), brk=brk and not pump, bolt_act=bolt_act, pump=pump,
        auto=auto,
        sway=rnd.uniform(0.82, 1.22) * (0.85 + 0.5 * heavy),
        kick=rnd.uniform(0.86, 1.18),
        roll=rnd.uniform(0.75, 1.35),
        tilt=rnd.uniform(0.78, 1.30),
        magdrop=rnd.uniform(0.88, 1.14) * (0.8 + 0.35 * min(1.0, mag / 30.0)),
        draw_dur=round(rnd.uniform(0.42, 0.66) + 0.10 * heavy, 3),
        inspect_dur=round(rnd.uniform(1.7, 2.45) + 0.12 * heavy, 3),
        melee_dur=round(rnd.uniform(0.40, 0.58) + 0.10 * heavy, 3),
        seed=rnd.uniform(0.0, 100.0),
    )
    return prof


def _vmodel_rig(bones_rest):
    """bones_rest: {name: (pos, parent)} -> rig dict for make_emd(rig=...)."""
    bones = []
    for i, nm in enumerate(BONE_NAMES):
        pos = bones_rest.get(nm, (0.0, 0.0, 0.0))
        bones.append((nm, BONE_PARENT[i], pos, (0.0, 0.0, 0.0, 1.0)))
    return dict(bones=bones, skin=True)


def build_vmodel(name, cls, row, lod=False):
    """Detailed first-person view model.  Returns (submeshes_with_bones, anchors, rig, meta).
    `lod=True` builds the lighter third-person variant (skips the finest hardware details)."""
    sp = _spec(name, cls, row)
    pal = {'metal': 'steel'}
    rnd = random.Random(_seed(name) ^ 0x5fc3)
    cal = float(row[2]); rpm = float(row[9])
    heavy = min(1.0, cal / 12.0)
    r = 0.0085 + heavy * 0.0045
    rw = r * (1.55 + heavy * 0.35)
    rh = r * (2.0 + heavy * 0.55)
    bore = 0.010 + heavy * 0.003

    if cls == 'launcher':
        return build_vlauncher(name, sp, cal, row)

    # material palette from the spec (v2 uses real materials, not vertex tints)
    MET = {'black': 'park', 'blued': 'blued', 'steel': 'steel', 'tan': 'park',
           'od': 'park', 'wood': 'blued', 'chrome': 'steel'}.get(sp['palette'], 'park')
    FUR = {'black': 'poly', 'blued': 'poly', 'steel': 'poly', 'tan': 'tan',
           'od': 'camo', 'wood': 'wood', 'chrome': 'dark'}.get(sp['palette'], 'poly')
    ACC = {'wood': 'steel', 'chrome': 'dark'}.get(sp['palette'], 'steel')

    m = gp.Mesh()
    # ---- overall proportions by class ------------------------------------------------
    if cls == 'pistol':
        recv_len = 0.150 + heavy * 0.03 + rnd.uniform(-0.008, 0.006)
    elif cls == 'machine_pistol':
        recv_len = 0.215 + heavy * 0.02
    elif cls == 'pdw':
        recv_len = 0.275 + heavy * 0.02
    elif cls == 'shotgun':
        recv_len = 0.300 + heavy * 0.02
    elif cls == 'sniper':
        recv_len = 0.400 + heavy * 0.03
    elif cls == 'lmg':
        recv_len = 0.450 + heavy * 0.03
    else:
        recv_len = 0.330 + heavy * 0.025 + rnd.uniform(-0.012, 0.012)
    bullpup = sp['bullpup']
    if bullpup:
        recv_len += 0.095
    recv_z0 = -recv_len * 0.42
    recv_z1 = recv_z0 + recv_len
    top_h = rh * (1.15 if cls in ('sniper', 'lmg') else 1.0)

    # ---- receiver -------------------------------------------------------------------
    m.bone(VP)
    mag_z = gp.receiver(m, cls, recv_z0, recv_z1, rw, rh, top_h,
                        dict(metal=MET, accent=ACC, furn=FUR), rnd, bullpup, heavy)

    # ---- barrel + handguard -----------------------------------------------------------
    if cls in ('pistol', 'machine_pistol'):
        barrel_len = 0.050 + heavy * 0.040 + rnd.uniform(-0.005, 0.008)
        hg_len = 0.0
    elif cls == 'pdw':
        barrel_len = 0.150 + rnd.uniform(-0.02, 0.03); hg_len = 0.110
    elif cls == 'shotgun':
        barrel_len = 0.470 + rnd.uniform(-0.04, 0.05); hg_len = 0.190
    elif cls == 'sniper':
        barrel_len = 0.580 + rnd.uniform(-0.04, 0.06) + heavy * 0.04; hg_len = 0.210
    elif cls == 'lmg':
        barrel_len = 0.460 + rnd.uniform(-0.03, 0.05); hg_len = 0.230
    else:
        barrel_len = 0.270 + rnd.uniform(-0.02, 0.05); hg_len = 0.190 + rnd.uniform(-0.02, 0.03)
    if bullpup:
        hg_len = 0.135
    z_front = recv_z0
    barrel_r = r * (1.35 if sp['heavy_barrel'] else 1.0)
    zb, muzzle_tip = gp.barrel(m, z_front + 0.012, barrel_len, barrel_r, sp['muzzle'],
                               cy=bore, heavy=sp['heavy_barrel'], mat=MET, acc=ACC)
    hg_bottom = bore - rh * 0.95
    if hg_len > 0.001:
        _hg_end, hg_bottom = gp.handguard(m, sp['handguard'], z_front + 0.006, hg_len,
                                          barrel_r, cy=bore, mat=FUR, acc=MET)
    # shotgun tube magazine + pump fore-end on the slide bone
    slide_z = 0.0; slide_y = 0.0
    if cls == 'shotgun' and sp['mag'] == 'tube':
        m.bone(VP)
        m.rod(z_front + 0.004, zb + 0.055, barrel_r * 2.0, barrel_r * 2.0, bore - barrel_r * 2.45,
              0.0, MET, 14)
        m.rod(zb + 0.060, zb + 0.048, barrel_r * 2.35, barrel_r * 2.15, bore - barrel_r * 2.45, 0.0, ACC, 14)
        m.box((0, bore - barrel_r * 2.45, z_front - 0.05), (barrel_r * 2.6, barrel_r * 2.4, 0.050), 0.004, ACC)
        if sp['pump']:
            slide_z = z_front - hg_len * 0.60
            slide_y = bore - barrel_r * 2.45
            m.bone(VBO)
            m.polyz(gp._off(gp.octagon(barrel_r * 2.5, barrel_r * 2.0, 0.42), 0, slide_y),
                    slide_z + 0.080, slide_z - 0.080, FUR)
            for k in range(7):                     # grip ribs
                zz = slide_z + 0.060 - k * 0.020
                m.box((0, slide_y, zz), (barrel_r * 5.2, barrel_r * 4.2, 0.008), 0.002, 'dark')
            m.bone(VP)
        else:
            m.box((0, bore - barrel_r * 2.4, z_front - 0.095), (barrel_r * 5.0, barrel_r * 4.2, 0.130),
                  0.008, FUR)

    # ---- top rail / sights -------------------------------------------------------------
    rail_z1 = recv_z1 - 0.050
    rail_z0 = z_front + (0.0 if cls in ('pistol', 'machine_pistol') else 0.012)
    if cls not in ('pistol', 'machine_pistol'):
        gp.rail(m, rail_z0, rail_z1, top_h + 0.0045, MET)
    if cls == 'sniper':
        for zz in (recv_z0 + 0.10, recv_z1 - 0.16):
            m.box((0, top_h + 0.016, zz), (0.030, 0.010, 0.040), 0.003, ACC)
    else:
        fz = z_front + (0.035 if cls not in ('pistol', 'machine_pistol') else 0.03)
        rz = recv_z1 - (0.05 if cls in ('pistol', 'machine_pistol') else 0.06)
        gp.front_sight(m, fz, top_h + 0.010 if cls not in ('pistol', 'machine_pistol') else top_h - 0.002,
                       tal=0.011 if cls in ('pistol', 'machine_pistol') else 0.016, mat=MET, acc=ACC)
        gp.rear_sight(m, rz, top_h + 0.010 if cls not in ('pistol', 'machine_pistol') else top_h - 0.002,
                      tal=0.013 if cls in ('pistol', 'machine_pistol') else 0.018, mat=MET, acc=ACC)

    # ---- grip + trigger ------------------------------------------------------------------
    grip_z = recv_z1 - (0.125 if not bullpup else 0.065)
    if cls in ('pistol', 'machine_pistol'):
        grip_z = recv_z1 - 0.055
    gstyle = 'wood' if sp['palette'] == 'wood' else ('straight' if rnd.random() < 0.3 else 'angled')
    m.bone(VTR)
    m.bone(VP)
    gp.grip(m, gstyle, grip_z, -rh * 0.86, mat=FUR, acc=MET)

    # ---- magazine -------------------------------------------------------------------------
    mag_used = False
    if not (sp['mag'] == 'tube' or sp['no_mag']):
        if cls in ('pistol', 'machine_pistol'):
            mz = grip_z + 0.026
            if sp['revolver']:
                zc = recv_z0 + recv_len * 0.36
                m.rod_xy((-0.028, -rh * 0.15, zc), (0.028, -rh * 0.15, zc), 0.036, 0.036, MET, 18)
                for k in range(6):
                    a = k / 6.0 * math.pi * 2.0
                    m.rod_xy((-0.031, -rh * 0.15 + math.sin(a) * 0.024, zc + math.cos(a) * 0.024),
                             (0.031, -rh * 0.15 + math.sin(a) * 0.024, zc + math.cos(a) * 0.024),
                             0.0092, 0.0092, 'dark', 10)
                m.rod_xy((-0.030, -rh * 0.15, zc), (0.030, -rh * 0.15, zc), 0.008, 0.008, 'steel', 10)
            else:
                m.bone(VMG)
                gp.magazine(m, 'straight' if sp['mag'] == 'straight' else 'short', mz,
                            -rh * 0.95, 0.100 + heavy * 0.03, rnd, MET, heavy)
                m.bone(VP)
                mag_used = True
        else:
            mz = (recv_z1 - 0.075) if bullpup else (recv_z0 + recv_len * 0.30)
            mag_drop = 0.115 + heavy * 0.05
            m.bone(VMG)
            if sp['mag'] == 'drum':
                gp.magazine(m, 'drum', mz, -rh * 0.95, mag_drop * 1.2, rnd, MET, heavy)
            elif sp['mag'] == 'box' and sp['ammo_box']:
                gp.magazine(m, 'box', mz, -rh * 0.95, mag_drop, rnd, MET, heavy)
            else:
                gp.magazine(m, sp['mag'], mz, -rh * 0.95, mag_drop, rnd, MET, heavy)
            m.bone(VP)
            mag_used = True
    else:
        mz = recv_z0 + recv_len * 0.30

    # ---- stock -----------------------------------------------------------------------------
    m.bone(VB)
    z_rear = gp.stock(m, sp['stock'], recv_z1, bore - 0.002, barrel_r * 1.1, top_h - 0.003,
                      mat=FUR, acc=MET)
    m.bone(VP)

    # ---- extras ----------------------------------------------------------------------------
    if sp['bipod']:
        gp.bipod(m, z_front - hg_len * 0.7, bore, hg_bottom, ACC)
    if sp['bulky']:
        m.box((0, bore - rh * 0.2, recv_z0 + recv_len * 0.5), (rw * 2.2, rh * 1.3, recv_len * 0.45),
              0.008, FUR)

    # ---- pistol slide: the whole top end rides on the bolt bone -----------------------------
    has_slide = cls in ('pistol', 'machine_pistol')
    bolt_z = 0.0; bolt_y = 0.0; slide_len = 0.045
    if has_slide and not sp['revolver']:
        # slim slide shell over the frame, serrated rear, port, front sight blade
        sz0 = recv_z0 + 0.004; sz1 = recv_z1 - 0.004
        m.bone(VBO)
        m.box((0, top_h * 0.72, (sz0 + sz1) * 0.5), (rw * 1.62, 0.018, (sz1 - sz0) * 0.96), 0.004, MET)
        for k in range(5):                        # rear cocking serrations
            zz = sz1 - 0.022 - k * 0.010
            m.box((-rw * 0.82, top_h * 0.72, zz), (0.003, 0.014, 0.005), 0.0008, 'dark')
            m.box((rw * 0.82, top_h * 0.72, zz), (0.003, 0.014, 0.005), 0.0008, 'dark')
        m.box((rw * 0.75, top_h * 0.70, (sz0 + sz1) * 0.5 - 0.012), (0.004, 0.010, 0.034), 0.001, 'dark')
        m.bone(VP)
        m.bone(VBO)
        bolt_z = 0.0; bolt_y = 0.0
        slide_len = 0.040
        m.bone(VP)
    has_bolt = (not has_slide) and cls in ('assault_rifle', 'pdw', 'machine_pistol', 'shotgun', 'sniper', 'lmg')
    if has_bolt:
        # charging handle / bolt carrier on the right side of the receiver
        m.bone(VBO)
        bz = recv_z0 + recv_len * 0.30
        count = 0
        m.bone(VP)

    # ---- anchors -----------------------------------------------------------------------------
    pistol = cls in ('pistol', 'machine_pistol')
    if pistol:
        top_anchor = top_h + 0.012
        fore_z = recv_z0 + recv_len * 0.22
        fore_y = -rh * 0.98
        under_z = recv_z0 + recv_len * 0.34
        grip_mount_z = recv_z0 + recv_len * 0.10
        grip_mount_y = -rh * 1.0
        mag_anchor_z = recv_z1 - 0.062
        mag_anchor_y = -rh * 0.96
    else:
        top_anchor = top_h + 0.010
        fore_z = z_front - (hg_len * 0.62 if hg_len > 0.02 else 0.06)
        fore_y = hg_bottom - 0.002
        under_z = z_front - (hg_len * 0.34 if hg_len > 0.02 else 0.03)
        grip_mount_z = fore_z
        grip_mount_y = fore_y
        mag_anchor_z = (recv_z1 - 0.075) if bullpup else (recv_z0 + recv_len * 0.30)
        mag_anchor_y = -rh * 0.96
    anchors = {
        'muzzle': (0.0, bore, muzzle_tip + 0.02),
        'optic': (0.0, top_anchor, recv_z0 + recv_len * 0.34),
        'mag': (0.0, mag_anchor_y, mag_anchor_z),
        'grip': (0.0, grip_mount_y, grip_mount_z),
        'underbarrel': (0.0, fore_y, under_z),
    }

    # ---- skeleton + animations -----------------------------------------------------------------
    # Bone rest positions: the view model is authored in weapon space and the "root" bone
    # sits at the origin, so every other bone's rest offset is its pivot point.
    rest = {
        'root': (0.0, 0.0, 0.0),
        'butt': (0.0, bore, recv_z1),
        'bolt': (0.0, bolt_y, bolt_z),
        'trigger': (0.0, -rh * 0.9, grip_z + 0.03),
        'mag': (0.0, -rh * 0.95, mag_z),
        'hand_r': (0.0, -rh * 0.86 - 0.052, grip_z - 0.012),
        'hand_l': (0.0, fore_y, fore_z),
    }
    rig = _vmodel_rig(rest)
    prof = _anim_profile(name, cls, row, sp, rest)
    rig['anims'] = _vmodel_anims((0, 0, 0), bolt_z, bolt_y, -rh * 0.95,
                                 slide_len=slide_len, has_slide=has_slide, has_bolt=has_bolt,
                                 prof=prof)
    return m, anchors, rig, dict(z_rear=z_rear, recv_z0=recv_z0, recv_z1=recv_z1,
                                 bore=bore, top_h=top_h, rw=rw, rh=rh, grip_z=grip_z,
                                 fore_z=fore_z, fore_y=fore_y, heavy=heavy,
                                 has_slide=has_slide, has_bolt=has_bolt,
                                 slide_len=slide_len, cls=cls, bullpup=bullpup,
                                 barrel_r=barrel_r, hg_len=hg_len,
                                 met=MET, fur=FUR, acc=ACC)


def build_vlauncher(name, sp, cal, row):
    """Detailed first-person view model for launchers (RPG / CLU / tripod / tube)."""
    g, anchors, z_rear = build_launcher(name, sp, {'metal': DARK, 'furn': POLY, 'accent': STEEL}, cal, row)
    m = gp.Mesh()
    m.banks['park'] = list(g.body) + list(g.small)
    m.bank_bones['park'] = [0] * len(m.banks['park'])
    rest = {'root': (0.0, 0.0, 0.0), 'butt': (0.0, 0.0, z_rear),
            'bolt': (0.0, 0.0, 0.0), 'trigger': (0.0, -0.06, 0.10),
            'mag': (0.0, -0.06, 0.0), 'hand_r': (0.0, -0.08, 0.06), 'hand_l': (0.0, -0.07, -0.18)}
    rig = _vmodel_rig(rest)
    prof = _anim_profile(name, 'launcher', row, sp, rest)
    prof.update(brk=True, bolt_act=False, sway=1.35, roll=0.7, tilt=1.25, draw_dur=0.72,
                inspect_dur=2.3, melee_dur=0.62, magdrop=1.0)
    rig['anims'] = _vmodel_anims((0, 0, 0), 0.0, 0.0, 0.0, has_slide=False, has_bolt=False,
                                 prof=prof)
    return m, anchors, rig, dict(z_rear=z_rear, recv_z0=-0.1, recv_z1=0.2, bore=0.02, top_h=0.08,
                                 rw=0.05, rh=0.05, grip_z=0.1, fore_z=-0.2, fore_y=-0.06,
                                 heavy=0.5, has_slide=False, has_bolt=False, slide_len=0.0,
                                 cls='launcher', bullpup=False, barrel_r=0.04, hg_len=0.0,
                                 met='park', fur='poly', acc='steel')


def vmodel_emd(name, cls, row):
    """-> (submeshes_with_bones, anchors, rig) for the first-person model (v_*)."""
    m, anchors, rig, meta = build_vmodel(name, cls, row)
    return m.submeshes(with_bones=True), anchors, rig


def wmodel_emd(name, cls, row):
    """-> submeshes for the third-person / dropped-object model (w_*): same detailed part
    library, static (no skeleton / animations), slightly coarser mesh detail."""
    m, anchors, rig, meta = build_vmodel(name, cls, row, lod=True)
    return m.submeshes(with_bones=False), anchors


# ====================================================================== arms (c_arms_*)
# The hand/arm models bind to the view-model skeleton (root, hand_r, hand_l from
# gunmodels.BONE_NAMES).  Weapon space again: +X right, +Y up, -Z forward.
# Every skin variant is a full model:  c_arms_<skin>_<variant>.
ARMS_BONE_R = 5   # matches gunmodels.VHR
ARMS_BONE_L = 6   # matches gunmodels.VHL


def _arms_rings(rings, mat, mesh, bone, tint=None, closed=True):
    """Loft a tube through circular rings [(z, y, x, r), ...] with smooth normals."""
    col = gp.MATS[mat][1] if tint is None else tint
    uvs = gp.MATS[mat][2]
    n = len(rings)
    segs = 14
    tris = []
    prev = None
    for ri, (x, y, z, rr) in enumerate(rings):
        ring = []
        for si in range(segs + 1):
            a = si / float(segs) * math.pi * 2.0
            # ellipse: wider in X than Y (limbs are flattened)
            rx = rr * 1.05
            ry = rr * 0.92
            px = x + math.cos(a) * rx
            py = y + math.sin(a) * ry
            ring.append((px, py, z))
        if prev is not None:
            for si in range(segs):
                p00, p01 = prev[si], prev[si + 1]
                p10, p11 = ring[si], ring[si + 1]
                # normals: radial from the ring centre
                def nrm(p, x0, y0):
                    return mg._norm((p[0] - x0, p[1] - y0, 0.05))
                n00 = nrm(p00, rings[ri-1][0], rings[ri-1][1])
                n01 = nrm(p01, rings[ri-1][0], rings[ri-1][1])
                n10 = nrm(p10, x, y)
                n11 = nrm(p11, x, y)
                z0 = rings[ri-1][2]; z1 = z
                u0 = si / float(segs) * 2.0 * math.pi * rr * 4.0
                u1 = (si + 1) / float(segs) * 2.0 * math.pi * rr * 4.0
                tris += mg._tri(p00, p10, p11, n00, n10, n11, (u0, z0 * 4.0), (u0, z1 * 4.0), (u1, z1 * 4.0), col)
                tris += mg._tri(p00, p11, p01, n00, n11, n01, (u0, z0 * 4.0), (u1, z1 * 4.0), (u1, z0 * 4.0), col)
        prev = ring
    mesh.add(tris, mat, bone=bone)


def _capsule(m, p0, p1, r0, r1, mat, bone, segs=10):
    """Rounded finger segment: tapered cylinder plus hemispherical end caps."""
    m.bone(bone)
    m.rod_xy(p0, p1, r0, r1, mat, segs, caps=False)
    m.ball(p0, (r0, r0, r0), mat, 4, segs)
    m.ball(p1, (r1, r1, r1), mat, 4, segs)


def _finger(m, base, limbs, mat, bone, r0=0.0072, bend_z=0.0, bend_x=0.0, cream=False):
    """A finger as a chain of capsule segments. `limbs` = [(dx,dy,dz,len,r), ...]."""
    x, y, z = base
    for (dx, dy, dz, r) in limbs:
        nx, ny, nz = x + dx, y + dy, z + dz
        _capsule(m, (x, y, z), (nx, ny, nz), r, r * 0.94, mat, bone, 8)
        x, y, z = nx, ny, nz
        # knuckle
        m.ball((x, y, z), (r * 1.06, r * 1.06, r * 1.06), mat, 4, 8)
    if cream:   # fingernail plate on the last segment
        m.box((x, y + 0.004, z + 0.004), (0.0075, 0.0016, 0.010), 0.0006, 'skin' if mat != 'skin' else 'skin')


# UV tiles per metre for the sleeve/hand materials.  The view-model forearm is ~30 px
# wide for a 76 mm diameter (~370 px/m) on a 1280-wide frame, so the gun-part default of
# 4-5 tiles/m (256 texels per tile -> >1000 texels/m) oversampled the camo 3x across the
# limb: point-sampled by the software path, the camo's thin fingers aliased into 1-px
# dark dashes.  <1 tile/m keeps the texel density at or below one texel per pixel.
ARM_UVK = {'urban': 2.4, 'camo': 2.4, 'camo_tan': 2.4, 'sweater': 2.0,
           'skin': 2.2, 'skin_tan': 2.2, 'skin_dark': 2.2,
           'glove': 2.6, 'glove_tan': 2.6}


def _limb(m, rings, mat, bone, segs=16):
    """Loft a tube through 3D centreline rings [(x, y, z, r), ...].

    Every ring is emitted in the plane PERPENDICULAR to the local tangent, with a frame
    parallel-transported along the path.  The earlier version stacked the rings in XY at
    fixed z: fine for a limb pointing along Z, but the forearms drop down, forward and
    outward, so consecutive rings sat almost in the same plane, cut through each other and
    folded the sleeve surface into sliver triangles -- which sampled stray dark camo
    texels and showed up as dark streaks running down the arm."""
    col = gp.MATS[mat][1]
    uvs = ARM_UVK.get(mat, gp.MATS[mat][2])
    n = len(rings)

    def sub3(a, b):
        return (a[0] - b[0], a[1] - b[1], a[2] - b[2])

    def cross(a, b):
        return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])

    def dot3(a, b):
        return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]

    # tangents + parallel-transported frames
    frames = []
    prev_u = None
    for i, (x, y, z, r) in enumerate(rings):
        if i == 0:
            t = sub3(rings[1], rings[0])
        elif i == n - 1:
            t = sub3(rings[-1], rings[-2])
        else:
            t = sub3(rings[i + 1], rings[i - 1])
        T = mg._norm(t)
        ref = (0.0, 0.0, 1.0) if abs(T[2]) < 0.9 else (1.0, 0.0, 0.0)
        if prev_u is not None:
            u = sub3(prev_u, (T[0] * dot3(prev_u, T), T[1] * dot3(prev_u, T), T[2] * dot3(prev_u, T)))
            if dot3(u, u) < 1e-8:
                u = cross(ref, T)
        else:
            u = cross(ref, T)
        U = mg._norm(u)
        V = mg._norm(cross(T, U))
        prev_u = U
        frames.append((U, V))

    ringpts = []
    for i, (x, y, z, r) in enumerate(rings):
        U, V = frames[i]
        pts = []
        for si in range(segs + 1):
            a = si / float(segs) * math.pi * 2.0
            ca, sa = math.cos(a) * 1.10, math.sin(a) * 0.96   # flattened ellipse
            pts.append((x + (U[0] * ca + V[0] * sa) * r,
                        y + (U[1] * ca + V[1] * sa) * r,
                        z + (U[2] * ca + V[2] * sa) * r))
        ringpts.append(pts)

    # V from the real arc length so the fabric doesn't stretch round the bend
    arc = [0.0]
    for i in range(1, n):
        d = sub3(rings[i][:3], rings[i - 1][:3])
        arc.append(arc[-1] + math.sqrt(dot3(d, d)))

    def nrm(a, U, V):
        c, sn = math.cos(a), math.sin(a)
        return mg._norm((U[0] * c + V[0] * sn, U[1] * c + V[1] * sn, U[2] * c + V[2] * sn))

    tris = []
    for i in range(1, n):
        r0, r1 = rings[i - 1][3], rings[i][3]
        U0, V0 = frames[i - 1]
        U1, V1 = frames[i]
        prev, ring = ringpts[i - 1], ringpts[i]
        v0, v1 = arc[i - 1] * uvs, arc[i] * uvs
        for si in range(segs):
            a0 = si / float(segs) * math.pi * 2.0
            a1 = (si + 1) / float(segs) * math.pi * 2.0
            p00, p01 = prev[si], prev[si + 1]
            p10, p11 = ring[si], ring[si + 1]
            n00 = nrm(a0, U0, V0); n01 = nrm(a1, U0, V0)
            n10 = nrm(a0, U1, V1); n11 = nrm(a1, U1, V1)
            ua0, ua1 = a0 * r0 * uvs, a1 * r0 * uvs
            ub0, ub1 = a0 * r1 * uvs, a1 * r1 * uvs
            tris += mg._tri(p00, p10, p11, n00, n10, n11,
                            (ua0, v0), (ub0, v1), (ub1, v1), col)
            tris += mg._tri(p00, p11, p01, n00, n11, n01,
                            (ua0, v0), (ub1, v1), (ua1, v0), col)
    m.add(tris, mat, bone=bone)


def _cuff(m, r0, r1, mat, bone, segs=16, margin=0.006):
    """Turned-back sleeve cuff: a short flared band hugging the sleeve.

    Built from the two sleeve rings it spans (r0 -> r1) and always left `margin` wider
    than the sleeve *at the same point along the axis*.  The previous version scaled a
    single ring radius, so its last band dipped inside the already-widening sleeve: the
    two camo surfaces interleaved per pixel and sampled different texels, which read as
    dark dashes running down the forearm."""
    x0, y0, z0, a0 = r0
    x1, y1, z1, a1 = r1
    dx, dy, dz = _axis(r0, r1)
    L = math.sqrt((x1 - x0) ** 2 + (y1 - y0) ** 2 + (z1 - z0) ** 2) or 1.0

    def at(t, extra):
        """Ring t metres along the axis, matching the sleeve's own radius + extra."""
        f = max(0.0, min(1.0, t / L))
        return (x0 + dx * t, y0 + dy * t, z0 + dz * t,
                a0 + (a1 - a0) * f + extra)

    _limb(m, [at(-0.004, margin - 0.002),
              at(0.003, margin),
              at(0.013, margin + 0.002),
              at(0.019, margin - 0.001)],
          mat, bone, segs)


def _axis(a, b):
    """Unit vector from ring point a to b (the forearm's local direction)."""
    d = (b[0] - a[0], b[1] - a[1], b[2] - a[2])
    l = math.sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) or 1.0
    return (d[0] / l, d[1] / l, d[2] / l)


def _glove_palm(m, c, s, rot, mat):
    """Palm block of a glove: a rounded slab (two bevelled boxes so the profile is not a
    hard cuboid) with a slightly domed back."""
    cx, cy, cz = c
    sx, sy, sz = s
    rx, ry, rz = rot
    m.boxr((cx, cy, cz), (sx, sy, sz), rx, ry, rz, 0.010, mat)
    m.boxr((cx + 0.002, cy + 0.003, cz - 0.004), (sx * 0.86, sy * 0.90, sz * 0.90), rx, ry, rz, 0.008, mat)


def _glove_fingers(m, base, spread_x, mat, bone, lens=(0.034, 0.026, 0.020), r0=0.0080, tip_z=0.034):
    """Four fingers wrapped around a grip: proximal phalanx runs forward (toward -Z in the
    hand frame), then two curled phalanges turn inboard. Spacing across X keeps knuckles
    together; `spread_x` scales the finger-to-finger gap."""
    for k in range(4):
        x = base[0] + (k - 1.5) * spread_x
        rr = r0 * (0.94 ** k)
        y = base[1] + (3.0 - abs(k - 1.5) * 2.0) * 0.0015
        z = base[2]
        ax, ay, az = x, y, z
        # Proximal
        bx, by, bz = ax, ay - 0.004, az - lens[0]
        _capsule(m, (ax, ay, az), (bx, by, bz), rr * 1.02, rr, mat, bone, 8)
        m.ball((bx, by, bz), (rr * 1.08, rr * 1.02, rr * 1.02), mat, 4, 8)
        # Middle - curls inboard (toward -Z) around the front strap
        cx, cy, cz = bx - 0.002, by - 0.002, bz - lens[1]
        _capsule(m, (bx, by, bz), (cx, cy, cz), rr, rr * 0.95, mat, bone, 8)
        m.ball((cx, cy, cz), (rr * 1.04, rr * 0.98, rr * 0.98), mat, 4, 8)
        # Distal - wraps around the side and points back up the grip
        dx, dy, dz = cx - 0.004, cy + lens[2] * 0.35, cz + 0.012
        _capsule(m, (cx, cy, cz), (dx, dy, dz), rr * 0.95, rr * 0.86, mat, bone, 8)
        m.ball((dx, dy, dz), (rr * 0.90, rr * 0.90, rr * 0.90), mat, 4, 8)


def _glove_thumb(m, base, dir_vec, mat, bone, r=0.0098, lens=(0.030, 0.024)):
    """Thumb: two phalanges, thicker than a finger, angled across the grip."""
    bx, by, bz = base
    d = dir_vec
    l = math.sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) or 1.0
    ux, uy, uz = d[0] / l, d[1] / l, d[2] / l
    ax, ay, az = bx + ux * lens[0], by + uy * lens[0], bz + uz * lens[0]
    _capsule(m, base, (ax, ay, az), r, r * 0.94, mat, bone, 8)
    m.ball((ax, ay, az), (r * 1.05, r * 1.05, r * 1.05), mat, 4, 8)
    # Distal bends toward the fingers
    ex, ey, ez = ax + ux * lens[1] * 0.80 - 0.004, ay + uy * lens[1] * 0.80 - 0.002, az + uz * lens[1] * 0.55
    _capsule(m, (ax, ay, az), (ex, ey, ez), r * 0.94, r * 0.80, mat, bone, 8)
    m.ball((ex, ey, ez), (r * 0.84, r * 0.84, r * 0.84), mat, 4, 8)


def _arm_hand_r(m, sk, bone):
    """Right hand wrapped around the pistol grip, authored in the hand bone's LOCAL frame
    (origin = the grip pivot on the weapon). The grip volume, relative to that pivot, is
    roughly x -0.016..0.016, y -0.058..0.052, z -0.054..0.016 (front strap at z = -0.054).

    Rebuilt from primitives that read as a gloved hand rather than a stack of blocks:
    - a rounded palm slab behind the backstrap,
    - four fingers laid side by side along Z (index..little), each a chain of three
      capsules that run forward, curl around the front strap and tuck back onto the far
      side of the grip (so the knuckles form a visible row across the grip front),
    - a two-segment thumb riding up the left side and over the backstrap,
    - a bare wrist ring and a proper sleeve: a slightly tapered tube with a ribbed cuff
      and a small cloth bunch at the elbow end. The old sleeve was a single 16-gon tube of
      constant radius that looked like a hosepipe.
    """
    skin, glove, sleeve = sk['skin'], sk['glove'], sk['sleeve']
    m.bone(bone)
    # --- back of the hand / palm slab on the right side of the grip -------------------------
    _glove_palm(m, (0.024, -0.002, 0.004), (0.030, 0.074, 0.052), (0.0, 0.07, 0.0), glove)
    # Webbing between thumb and index, wrapping the backstrap
    m.boxr((0.014, 0.026, 0.022), (0.026, 0.030, 0.020), 0.0, 0.16, 0.0, 0.008, glove)
    # Slight bare-skin strip of the palm at the heel (gloves here are fingerless in the
    # original art direction: keep a sliver of skin on the inner palm so the hand is not a
    # single-coloured mitten)
    m.boxr((0.006, -0.026, -0.022), (0.018, 0.030, 0.024), 0.0, 0.05, 0.0, 0.006, skin)

    # --- four fingers: knuckles lined up along Z across the front of the grip ----------------
    # Base sits on the right-front edge of the grip; fingers go forward (toward -Z is the
    # front strap at z = -0.054) and curl left (-X) around it.
    for k in range(4):
        zz = -0.014 - k * 0.017        # index near the top (z=-0.014), little finger lowest
        rr = 0.0084 - k * 0.0005
        bx, by, bz = 0.022, 0.012 - k * 0.002, zz
        # proximal: forward and slightly inboard
        ax, ay, az = bx - 0.004, by - 0.004, bz - 0.026
        _capsule(m, (bx, by, bz), (ax, ay, az), rr * 1.04, rr * 0.98, glove, bone, 8)
        m.ball((ax, ay, az), (rr * 1.10, rr * 1.05, rr * 1.05), glove, 4, 8)   # knuckle
        # middle: curls around the front strap toward -X
        cx, cy, cz = ax - 0.020, ay - 0.002, az - 0.010
        _capsule(m, (ax, ay, az), (cx, cy, cz), rr * 0.98, rr * 0.92, glove, bone, 8)
        m.ball((cx, cy, cz), (rr * 1.02, rr * 0.98, rr * 0.98), glove, 4, 8)
        # distal: tucks back onto the left face of the grip (+Z), fingertips hidden
        dx, dy, dz = cx - 0.022, cy + 0.002, cz + 0.018
        _capsule(m, (cx, cy, cz), (dx, dy, dz), rr * 0.92, rr * 0.80, glove, bone, 8)
        m.ball((dx, dy, dz), (rr * 0.86, rr * 0.86, rr * 0.86), glove, 4, 8)

    # --- thumb: starts at the top of the palm, runs up-forward along the left side -----------
    _glove_thumb(m, (-0.020, 0.020, 0.004), (0.42, 0.46, -0.78), glove, bone, 0.0102, (0.028, 0.022))
    # Thumb pad pressing the backstrap
    m.ball((-0.020, 0.044, -0.024), (0.011, 0.010, 0.012), glove, 5, 10)

    # --- wrist: bare skin ring, then sleeve ------------------------------------------------
    # The elbow is at the shooter's right hip: the forearm runs BACK (+Z, toward the camera)
    # and slightly down/right, not straight down like a pole. It leaves the frame at the
    # bottom-right corner after ~20 cm instead of standing in the middle of the view.
    R = [(0.024, -0.040, 0.048, 0.0240),
         (0.032, -0.056, 0.078, 0.0255),
         (0.048, -0.076, 0.122, 0.0280),
         (0.074, -0.100, 0.188, 0.0305),
         (0.102, -0.124, 0.262, 0.0328),
         (0.130, -0.146, 0.340, 0.0345),
         (0.154, -0.166, 0.420, 0.0358),
         (0.170, -0.180, 0.480, 0.0362),
         (0.196, -0.212, 0.640, 0.0368),
         (0.224, -0.246, 0.820, 0.0372),
         (0.252, -0.282, 1.000, 0.0375)]
    _limb(m, R[:2], skin, bone, 14)
    # Glove gauntlet cuff over the wrist (short flared band, glove material)
    _limb(m, [(R[0][0], R[0][1], R[0][2], R[0][3] + 0.0035),
              (R[1][0], R[1][1], R[1][2], R[1][3] + 0.0030)], glove, bone, 14)
    # Ribbed fabric cuff
    _cuff(m, (R[1][0], R[1][1], R[1][2], R[1][3] + 0.0045),
          (R[2][0], R[2][1], R[2][2], R[2][3] + 0.0045), sleeve, bone, 14)
    # Sleeve tube (slightly wider than the skin so it never z-fights)
    _limb(m, [(x, y, z, r + 0.0045) for (x, y, z, r) in R[1:]], sleeve, bone, 16)
    # Two cloth bunch rings near the cuff to break the tube shape
    _limb(m, [(R[2][0] - 0.001, R[2][1] - 0.004, R[2][2] - 0.006, R[2][3] + 0.0070),
              (R[2][0] + 0.002, R[2][1] - 0.010, R[2][2] + 0.006, R[2][3] + 0.0058)], sleeve, bone, 16)
    return m


def _arm_hand_l(m, sk, bone):
    """Left hand cupping the handguard from below. Local frame origin = under the handguard
    (the handguard's bottom face is the y = 0 plane here).

    The palm is a rounded slab along Z under the handguard; four fingers climb the left side
    with visible knuckles, the thumb comes forward on the near side, and the sleeve has the
    same tapered/ribbed treatment as the right arm.
    """
    skin, glove, sleeve = sk['skin'], sk['glove'], sk['sleeve']
    m.bone(bone)
    # --- palm slab under the handguard -----------------------------------------------------
    _glove_palm(m, (-0.004, -0.014, 0.000), (0.044, 0.024, 0.078), (0.0, -0.18, 0.0), glove)
    # heel of the hand, bare skin sliver
    m.boxr((-0.014, -0.012, 0.032), (0.020, 0.020, 0.030), 0.0, -0.14, 0.0, 0.007, skin)
    # --- fingers climb the left (-X) side of the handguard ---------------------------------
    for k in range(4):
        zz = -0.028 + k * 0.021
        rr = 0.0082 - k * 0.0004
        bx, by, bz = -0.018, -0.010, zz
        ax, ay, az = bx - 0.012, by + 0.012, bz + 0.002
        _capsule(m, (bx, by, bz), (ax, ay, az), rr * 1.04, rr * 0.98, glove, bone, 8)
        m.ball((ax, ay, az), (rr * 1.10, rr * 1.05, rr * 1.05), glove, 4, 8)
        cx, cy, cz = ax + 0.004, ay + 0.016, az - 0.002
        _capsule(m, (ax, ay, az), (cx, cy, cz), rr * 0.98, rr * 0.92, glove, bone, 8)
        m.ball((cx, cy, cz), (rr * 1.02, rr * 0.98, rr * 0.98), glove, 4, 8)
        # fingertips folding over the top edge of the handguard
        dx, dy, dz = cx + 0.014, cy + 0.006, cz + 0.002
        _capsule(m, (cx, cy, cz), (dx, dy, dz), rr * 0.92, rr * 0.80, glove, bone, 8)
        m.ball((dx, dy, dz), (rr * 0.86, rr * 0.86, rr * 0.86), glove, 4, 8)
    # --- thumb on the near side pointing forward -------------------------------------------
    _glove_thumb(m, (-0.030, 0.004, 0.030), (0.30, 0.16, -0.94), glove, bone, 0.0100, (0.030, 0.022))
    m.ball((-0.020, 0.006, -0.010), (0.011, 0.010, 0.012), glove, 5, 10)

    # --- wrist + forearm: the left elbow sits low and to the left; the forearm sweeps back
    # toward the camera and out to the left so it clears the stock and leaves the frame -----
    R = [(-0.008, -0.030, 0.022, 0.0240),
         (-0.024, -0.052, 0.050, 0.0255),
         (-0.050, -0.078, 0.094, 0.0280),
         (-0.084, -0.100, 0.156, 0.0305),
         (-0.122, -0.112, 0.226, 0.0328),
         (-0.160, -0.116, 0.300, 0.0345),
         (-0.196, -0.112, 0.376, 0.0358),
         (-0.224, -0.104, 0.440, 0.0362),
         (-0.252, -0.170, 0.610, 0.0368),
         (-0.282, -0.260, 0.790, 0.0372),
         (-0.312, -0.370, 0.960, 0.0375)]
    _limb(m, R[:2], skin, bone, 14)
    _limb(m, [(R[0][0], R[0][1], R[0][2], R[0][3] + 0.0035),
              (R[1][0], R[1][1], R[1][2], R[1][3] + 0.0030)], glove, bone, 14)
    _cuff(m, (R[1][0], R[1][1], R[1][2], R[1][3] + 0.0045),
          (R[2][0], R[2][1], R[2][2], R[2][3] + 0.0045), sleeve, bone, 14)
    _limb(m, [(x, y, z, r + 0.0045) for (x, y, z, r) in R[1:]], sleeve, bone, 16)
    _limb(m, [(R[2][0] - 0.001, R[2][1] - 0.004, R[2][2] - 0.006, R[2][3] + 0.0070),
              (R[2][0] + 0.002, R[2][1] - 0.010, R[2][2] + 0.006, R[2][3] + 0.0058)], sleeve, bone, 16)
    return m


ARMS_SKINS = {
    # id -> build params.  'marine' is the default (Urban camo sleeve, black gloves).
    'marine': dict(skin='skin_tan', glove='glove', sleeve='urban'),
    'desert': dict(skin='skin', glove='glove_tan', sleeve='camo_tan'),
    'dark':   dict(skin='skin_dark', glove='glove', sleeve='camo'),
}

# Authoring pivots: the right hand is modelled around its wrist/heel, the left hand around
# the centre of the handguard.  They become the bone rest positions, so the arm model is
# self-consistent, and -- because the bones carry the view-model's names -- drawing the
# arms with the view model's bone pose snaps them onto that weapon's hand bones.
ARM_PIVOT_R = (0.0, -0.085, 0.0)
ARM_PIVOT_L = (0.0, 0.0, 0.0)


def arms_emd(skin='marine'):
    """Build a c_arms_* model (hands + forearms bound to the view-model skeleton).
    Geometry is authored in each hand bone's LOCAL frame and every arm bone rests at the
    origin (identity inverse bind), so ModelManager::drawPose(arms, gunBoneWorld, vm) with
    the VIEW MODEL's hand bone matrices drops each hand exactly onto that weapon's grip and
    handguard (the gun skeleton's hand bones sit at the grip / fore-end pivots).
    Returns (submeshes_with_bones, rig)."""
    sk = ARMS_SKINS.get(skin, ARMS_SKINS['marine'])
    m = gp.Mesh()
    _arm_hand_r(m, sk, ARMS_BONE_R)
    _arm_hand_l(m, sk, ARMS_BONE_L)
    subs = m.submeshes(with_bones=True)
    bones = [(nm, -1, (0.0, 0.0, 0.0), (0.0, 0.0, 0.0, 1.0)) for nm in BONE_NAMES]
    rig = dict(bones=bones, skin=True, anims=[])
    return subs, rig
