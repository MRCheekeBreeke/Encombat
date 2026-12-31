"""Procedural building-material and foliage texture synthesiser.

Used by make_assets.py to build the .etx textures that turn flat boxes into readable
architecture: brick and panel facades with real windows, storeys, balconies, grime
and water streaks; plastered walls; roof tiles; corrugated metal; concrete; asphalt
with lane markings and puddles; plus alpha foliage cards for tree canopies.

All generators are pure Python (no PIL/numpy) and fully deterministic.
Every image tiles horizontally and vertically (all noise is periodic).
"""
import math, random

# ------------------------------------------------------------------ periodic noise
def _hash2(ix, iy, seed):
    n = (ix * 374761393 + iy * 668265263 + seed * 1274126177) & 0xffffffff
    n = (n ^ (n >> 13)) * 1274126177 & 0xffffffff
    return ((n ^ (n >> 16)) & 0xffff) / 65535.0

def pnoise(u, v, period, seed):
    """Periodic value noise: u,v in texel/tile units, wraps at `period` cells."""
    x = u * period; y = v * period
    ix, iy = math.floor(x), math.floor(y)
    fx, fy = x - ix, y - iy
    ux = fx * fx * (3 - 2 * fx); uy = fy * fy * (3 - 2 * fy)
    ix0 = int(ix) % period; iy0 = int(iy) % period
    ix1 = (ix0 + 1) % period; iy1 = (iy0 + 1) % period
    a = _hash2(ix0, iy0, seed); b = _hash2(ix1, iy0, seed)
    c = _hash2(ix0, iy1, seed); d = _hash2(ix1, iy1, seed)
    return a + (b - a) * ux + (c - a) * uy + (a - b - c + d) * ux * uy

def pfbm(u, v, period, seed, octaves=4, gain=0.5):
    total, norm, amp, p = 0.0, 0.0, 1.0, period
    for o in range(octaves):
        total += pnoise(u, v, p, seed + o * 131) * amp
        norm += amp
        amp *= gain; p *= 2
    return total / norm

# ------------------------------------------------------------------ canvas
class Img:
    def __init__(self, w, h, fill=(0, 0, 0, 255)):
        self.w, self.h = w, h
        self.px = bytearray(w * h * 4)
        r, g, b, a = fill
        for i in range(0, w * h * 4, 4):
            self.px[i] = r; self.px[i+1] = g; self.px[i+2] = b; self.px[i+3] = a

    def put(self, x, y, r, g, b, a=255):
        if x < 0 or y < 0 or x >= self.w or y >= self.h: return
        i = (y * self.w + x) * 4
        self.px[i] = max(0, min(255, int(r)))
        self.px[i+1] = max(0, min(255, int(g)))
        self.px[i+2] = max(0, min(255, int(b)))
        self.px[i+3] = max(0, min(255, int(a)))

    def blend(self, x, y, r, g, b, a):
        """Alpha-blend a colour over the canvas."""
        if a <= 0: return
        if a >= 1.0:
            self.put(x, y, r, g, b, 255); return
        if x < 0 or y < 0 or x >= self.w or y >= self.h: return
        i = (y * self.w + x) * 4
        self.px[i] = max(0, min(255, int(self.px[i] * (1 - a) + r * a)))
        self.px[i+1] = max(0, min(255, int(self.px[i+1] * (1 - a) + g * a)))
        self.px[i+2] = max(0, min(255, int(self.px[i+2] * (1 - a) + b * a)))
        self.px[i+3] = 255

    def mul(self, x, y, k):
        if x < 0 or y < 0 or x >= self.w or y >= self.h: return
        i = (y * self.w + x) * 4
        self.px[i] = max(0, min(255, int(self.px[i] * k)))
        self.px[i+1] = max(0, min(255, int(self.px[i+1] * k)))
        self.px[i+2] = max(0, min(255, int(self.px[i+2] * k)))

    def rect(self, x0, y0, x1, y1, col, a=1.0):
        x0 = max(0, int(x0)); y0 = max(0, int(y0))
        x1 = min(self.w, int(x1)); y1 = min(self.h, int(y1))
        for y in range(y0, y1):
            for x in range(x0, x1):
                self.blend(x, y, col[0], col[1], col[2], a)

    def rgba(self):
        return bytes(self.px)

    def copy(self):
        c = Img(self.w, self.h)
        c.px = bytearray(self.px)
        return c

    def paste_mul(self, other, x0, y0):
        """Multiply `other` over this canvas at (x0,y0) (clipped, wrapping)."""
        for y in range(other.h):
            for x in range(other.w):
                oi = (y * other.w + x) * 4
                k = other.px[oi] / 255.0
                self.mul((x0 + x) % self.w, (y0 + y) % self.h, k)

# ------------------------------------------------------------------ shading helpers
def add_grain(img, amp, period=64, seed=11, octaves=3):
    """Fine periodic noise added to every channel — breaks flat fills into material."""
    w, h = img.w, img.h
    for y in range(h):
        v = y / h
        for x in range(w):
            n = pfbm(x / w, v, period, seed, octaves) - 0.5
            i = (y * w + x) * 4
            d = n * 2.0 * amp
            for c in range(3):
                img.px[i+c] = max(0, min(255, int(img.px[i+c] + d)))

def mortar_layer(img, base_col, mortar_w, period=8, seed=3, depth=0.25):
    """Multiply a mortar/joint grid (period cells) over the canvas."""
    for y in range(img.h):
        v = (y + 0.5) / img.h * period
        fy = v - math.floor(v)
        if fy < mortar_w:
            for x in range(img.w): img.mul(x, y, 1.0 - depth)
    for x in range(img.w):
        u = (x + 0.5) / img.w * period
        fu = u - math.floor(u)
        if fu < mortar_w:
            for y in range(img.h): img.mul(x, y, 1.0 - depth)

# ------------------------------------------------------------------ facade primitives
def draw_window(img, x0, y0, w, h, seed=1, lit=False, frame=(176, 176, 168), sill=True,
                blinds=False, depth=1.0, dirty=0.0):
    """A window with recessed glass, frame, sash bars, optional blinds and a sill."""
    rnd = random.Random(seed)
    # frame
    img.rect(x0 - 2, y0 - 2, x0 + w + 2, y0 + h + 2, frame)
    # glass base
    gx0, gy0 = int(x0), int(y0)
    for y in range(gy0, gy0 + h):
        for x in range(gx0, gx0 + w):
            # vertical reflection gradient + faint sky reflection bands
            t = (y - gy0) / max(1, h - 1)
            base = 26 + 34 * (1 - t)
            band = 10 * math.sin((x - gx0) * 0.18 + t * 5.0 + seed)
            if lit:
                r = 250 - 40 * t + band; g = 206 - 50 * t + band * 0.8; b = 120 - 40 * t
            else:
                r = base * 0.55 + band * 0.7; g = base * 0.72 + band * 0.8; b = base * 1.0 + band
            img.put(x, y, r, g, b)
    # blinds (horizontal slats on the upper part)
    if blinds:
        bh = rnd.randint(int(h * 0.35), int(h * 0.70))
        for y in range(gy0, gy0 + bh):
            for x in range(gx0, gx0 + w):
                k = 0.72 + 0.28 * (1 if (y - gy0) % 3 else 0.55)
                img.mul(x, y, k)
                img.blend(x, y, 205, 198, 176, 0.16)
    # sash bars: vertical centre + horizontal transom
    bar = frame
    cxm = gx0 + w // 2
    img.rect(cxm - 1, gy0, cxm + 1, gy0 + h, bar, 0.92)
    if h > 30:
        hor = gy0 + int(h * 0.42)
        img.rect(gx0, hor - 1, gx0 + w, hor + 1, bar, 0.92)
    # glass highlight streak
    for k in range(-h, w, 7):
        for t in range(3):
            px = gx0 + k + t; py = gy0 + t
            if gx0 <= px < gx0 + w and gy0 <= py < gy0 + h:
                img.blend(px, py, 255, 255, 255, 0.06)
    # sill (light ledge under the frame) and shadow under the lintel
    if sill:
        img.rect(x0 - 4, y0 + h + 2, x0 + w + 4, y0 + h + 5, (208, 206, 196), 0.85)
        img.rect(x0 - 3, y0 + h + 5, x0 + w + 3, y0 + h + 7, (40, 40, 38), 0.55)
    if depth > 0:
        img.rect(x0 - 3, y0 - 5, x0 + w + 3, y0 - 2, (30, 30, 30), 0.42 * depth)
    if dirty > 0:
        # grime streaks running down from the sill
        rn = random.Random(seed * 7 + 3)
        for _ in range(max(1, int(w * 0.08))):
            sx = x0 + rn.randint(0, max(1, w - 1))
            ln = rn.randint(int(h * 0.2), int(h * 1.1))
            for y in range(y0 + h + 6, min(img.h, y0 + h + 6 + ln)):
                img.mul(sx, y, 1.0 - 0.10 * dirty)
                img.mul(sx + 1, y, 1.0 - 0.05 * dirty)

def draw_door(img, x0, y0, w, h, col=(74, 52, 36), seed=2):
    rnd = random.Random(seed)
    img.rect(x0 - 4, y0 - 4, x0 + w + 4, y0 + h + 4, (150, 148, 140))     # stone surround
    img.rect(x0 - 2, y0 - 2, x0 + w + 2, y0 + h + 2, (60, 58, 54))
    for y in range(y0, y0 + h):
        t = (y - y0) / max(1, h)
        img.rect(x0, y, x0 + w, y + 1, (col[0] * (0.86 + 0.2 * t), col[1] * (0.86 + 0.2 * t), col[2] * (0.86 + 0.2 * t)))
    # two leaves + panels
    mx = x0 + w // 2
    img.rect(mx - 1, y0, mx + 1, y0 + h, (30, 26, 22), 0.9)
    for lx in (x0 + 2, mx + 3):
        for py in (y0 + 3, y0 + h // 2 + 2):
            img.rect(lx, py, lx + (w // 2 - 5), py + h // 4 - 3, (0, 0, 0), 0.22)
            img.rect(lx + 1, py + 1, lx + (w // 2 - 6), py + h // 4 - 4, (col[0] * 1.12, col[1] * 1.12, col[2] * 1.12), 0.5)
    img.rect(mx - 5, y0 + h // 2, mx - 3, y0 + h // 2 + 4, (200, 190, 120))   # handle

def draw_balcony(img, x0, y0, w, h, seed=4):
    rn = random.Random(seed)
    # slab
    img.rect(x0, y0 + h - 5, x0 + w, y0 + h, (150, 148, 142))
    img.rect(x0, y0 + h, x0 + w, y0 + h + 4, (25, 25, 25), 0.5)
    # railing bars
    for x in range(x0 + 2, x0 + w - 1, 4):
        img.rect(x, y0, x + 2, y0 + h - 4, (58, 60, 62))
    img.rect(x0, y0, x0 + w, y0 + 3, (70, 72, 74))
    for _ in range(3):
        sx = x0 + rn.randint(0, max(1, w - 2))
        img.rect(sx, y0 + 3, sx + 1, y0 + h - 5, (90, 60, 40), 0.25)   # rust streak

def _storey_body(img, wall_fn, x0, y0, x1, y1, ncols, sw, sh, win_w, win_h, seed, lit_prob,
                 with_balcony=False, dirty=0.0, door_cols=()):
    """Paint one storey band: wall + evenly spaced windows (+ optional balconies)."""
    rn = random.Random(seed)
    for x in range(x0, x1):
        for y in range(y0, y1):
            c = wall_fn(x, y)
            i = (y * img.w + x) * 4
            img.px[i:i+3] = bytes(c)
            img.px[i+3] = 255
    span = x1 - x0
    col_w = span / float(ncols)
    for c in range(ncols):
        wcx = x0 + int(col_w * (c + 0.5))
        wx = wcx - win_w // 2
        wy = y0 + (sh - win_h) // 2
        lit = rn.random() < lit_prob
        if c in door_cols:
            dc = door_cols[c] if isinstance(door_cols, dict) and isinstance(door_cols.get(c), tuple) else (74, 52, 36)
            draw_door(img, wx, y1 - 44, win_w + 4, 44, col=dc, seed=seed + c)
        else:
            blinds = rn.random() < 0.35
            draw_window(img, wx, wy, win_w, win_h, seed=seed * 31 + c, lit=lit, blinds=blinds, dirty=dirty)
            if with_balcony and rn.random() < 0.5:
                draw_balcony(img, wx - 6, wy + win_h - 6, win_w + 12, 18, seed=seed + c)

def _grime(img, seed, top=0.0, bottom=0.25, vertical=0.2, period=6):
    """Atmosphere: soot near the ground, rain streaks under ledges."""
    w, h = img.w, img.h
    for y in range(h):
        v = y / h
        if v > 1.0 - bottom:
            k = 1.0 - 0.42 * ((v - (1.0 - bottom)) / bottom)
            for x in range(w): img.mul(x, y, k)
        if top > 0 and v < top:
            k = 1.0 - 0.30 * (1.0 - v / top)
            for x in range(w): img.mul(x, y, k)
    rn = random.Random(seed)
    for _ in range(int(vertical * w / 4)):
        x = rn.randrange(w)
        ln = rn.randint(int(h * 0.06), int(h * 0.35))
        y0 = rn.randrange(h)
        strength = rn.uniform(0.05, 0.16)
        for y in range(y0, min(h, y0 + ln)):
            img.mul(x, y, 1.0 - strength)
            if rn.random() < 0.4: img.mul((x + 1) % w, y, 1.0 - strength * 0.5)
    # uniform damp patches
    for y in range(h):
        for x in range(w):
            n = pfbm(x / w, y / h, period, seed + 5, 3)
            img.mul(x, y, 0.88 + 0.24 * n)

# ------------------------------------------------------------------ facade generators
def tex_facade_soviet(size=512):
    """5 storeys of weathered brick with big windows, balconies, grime."""
    img = Img(size, size)
    stores = 5
    sh = size // stores
    period = 16
    def wall_fn(x, y):
        v = (y % sh) / sh
        b = 1.0
        # brick bands: 8 px courses, 16 px bricks, offset every other row
        course = y % 8
        row = y // 8
        off = 8 if row % 2 else 0
        bx = (x + off) % 16
        mortar = (course == 0) or (bx == 0)
        if mortar:
            return (118, 106, 96)
        # per-brick tone
        tone = _hash2((x + off) // 16, row, 71)
        r = 132 + 34 * tone; g = 64 + 14 * tone; b = 51 + 12 * tone
        shade = 0.88 + 0.24 * _hash2(x, y, 5)
        return (int(r * shade), int(g * shade), int(b * shade))
    rn = random.Random(9)
    for s in range(stores):
        y0 = s * sh; y1 = y0 + sh
        is_ground = (s == stores - 1)
        ncols = 6
        door_cols = {1: (74, 52, 36), 4: (58, 62, 66)} if is_ground else ()
        _storey_body(img, wall_fn, 0, y0, size, y1, ncols, 0, sh,
                     win_w=44, win_h=50 if not is_ground else 58, seed=100 + s,
                     lit_prob=0.10, with_balcony=(not is_ground), dirty=0.8,
                     door_cols=door_cols)
        # string course between storeys + parapet shadow
        img.rect(0, y0, size, y0 + 5, (156, 150, 138))
        img.rect(0, y0 + 5, size, y0 + 9, (24, 22, 20), 0.42)
        img.rect(0, y1 - 3, size, y1, (70, 62, 56), 0.6)
    # plinth at the bottom
    img.rect(0, size - 14, size, size, (96, 92, 88))
    img.rect(0, size - 14, size, size - 11, (150, 146, 138), 0.7)
    _grime(img, 21, bottom=0.12, vertical=0.5)
    add_grain(img, 9, period=48, seed=4)
    return img

def tex_facade_panel(size=512):
    """Precast concrete panel block: 4 storeys, panel joints, window bands, seams."""
    img = Img(size, size)
    stores = 4
    sh = size // stores
    # concrete base with panel seams and stains
    for y in range(size):
        for x in range(size):
            n = pfbm(x / size, y / size, 10, 17, 4)
            b = 150 + 40 * n
            img.put(x, y, b, b + 1, b - 2)
    # horizontal panel joints and storey bands
    for s in range(stores + 1):
        y = s * sh
        img.rect(0, y - 2, size, y + 2, (92, 92, 86))
        img.rect(0, y + 2, size, y + 5, (190, 188, 178), 0.55)
    # vertical joints every quarter
    for i in range(4):
        x = i * size // 4
        img.rect(x - 1, 0, x + 1, size, (92, 92, 86), 0.9)
        img.rect(x + 1, 0, x + 2, size, (184, 182, 172), 0.4)
    rn = random.Random(33)
    # windows in wide strips (two per panel bay)
    for s in range(stores):
        y0 = s * sh
        for bay in range(4):
            bx = bay * size // 4
            for k in range(2):
                wx = bx + 10 + k * 54
                lit = rn.random() < 0.08
                blinds = rn.random() < 0.3
                if s == stores - 1 and bay == 1 and k == 0:
                    draw_door(img, wx, y0 + sh - 46, 46, 46, seed=700)
                else:
                    draw_window(img, wx, y0 + 16, 46, 50, seed=s * 50 + bay * 2 + k, lit=lit,
                                blinds=blinds, frame=(168, 168, 160), dirty=0.6)
            # wall drain pipes
            if bay in (0, 3):
                px = bx + 62
                img.rect(px, y0 + 2, px + 4, y0 + sh, (74, 76, 78))
                img.rect(px + 4, y0 + 2, px + 5, y0 + sh, (20, 20, 20), 0.5)
                for cy in range(y0 + 10, y0 + sh, 24):
                    img.rect(px - 2, cy, px + 6, cy + 3, (60, 62, 64))
    img.rect(0, size - 12, size, size, (108, 106, 100))
    _grime(img, 44, bottom=0.14, vertical=0.7, period=5)
    add_grain(img, 8, period=40, seed=8)
    return img

def tex_plaster(size=512):
    """Weathered plaster with cracks, patches and damp stains (no windows)."""
    img = Img(size, size, (196, 186, 164, 255))
    for y in range(size):
        for x in range(size):
            n = pfbm(x / size, y / size, 6, 91, 5)
            n2 = pfbm(x / size, y / size, 24, 13, 3)
            k = 0.80 + 0.34 * n + 0.08 * (n2 - 0.5)
            # warm/cool drift
            img.put(x, y, 204 * k, 190 * k - 4, 164 * k - 10)
    rn = random.Random(77)
    # exposed brick patch (plaster flaked off)
    for _ in range(3):
        px = rn.randrange(size); py = rn.randrange(size)
        pw = rn.randint(26, 60); ph = rn.randint(20, 44)
        for y in range(py, py + ph):
            for x in range(px, px + pw):
                # irregular blob
                dx = (x - px) / pw * 2 - 1; dy = (y - py) / ph * 2 - 1
                if dx * dx + dy * dy > 0.8: continue
                bx = (x + (y // 8 % 2) * 8) % 16
                if y % 8 == 0 or bx == 0:
                    img.put(x % size, y % size, 138, 122, 108)
                else:
                    tone = _hash2(x // 16, y // 8, 3)
                    img.put(x % size, y % size, 148 + 22 * tone, 70 + 10 * tone, 56 + 8 * tone)
        # edge shadow around the patch
        for x in range(px - 2, px + pw + 2):
            img.mul(x % size, py % size, 0.8); img.mul(x % size, (py + ph) % size, 0.8)
        for y in range(py - 2, py + ph + 2):
            img.mul(px % size, y % size, 0.82); img.mul((px + pw) % size, y % size, 0.82)
    # hairline cracks
    for _ in range(7):
        x = rn.uniform(0, size); y = rn.uniform(0, size)
        ang = rn.uniform(0, math.tau)
        for step in range(rn.randint(40, 130)):
            ang += rn.uniform(-0.4, 0.4)
            x += math.cos(ang) * 1.5; y += math.sin(ang) * 1.5
            img.mul(int(x) % size, int(y) % size, 0.72)
    # damp streaks from the top
    rn2 = random.Random(5)
    for _ in range(22):
        x = rn2.randrange(size)
        ln = rn2.randint(30, size // 2)
        s0 = rn2.uniform(0.04, 0.12)
        for y in range(0, ln):
            img.mul((x + int(math.sin(y * 0.05) * 2)) % size, y, 1.0 - s0)
    _grime(img, 61, bottom=0.10, vertical=0.25)
    add_grain(img, 7, period=36, seed=14)
    return img

def tex_roof_tiles(size=512):
    """Overlapping roof tiles with rows, highlights and moss in the joints."""
    img = Img(size, size, (98, 60, 44, 255))
    rows = 16; cols = 16
    rh = size // rows; cw = size // cols
    for y in range(size):
        r = y // rh
        fy = (y % rh) / rh
        for x in range(size):
            off = (cw // 2) if r % 2 else 0
            c = ((x + off) % size) // cw
            fx = ((x + off) % cw) / cw
            tone = _hash2(c, r, 29)
            # curved tile: brighter in the middle, dark at the lapped edge
            bend = 1.0 - 0.35 * (fx - 0.5) ** 2 * 4
            edge = 0.62 + 0.38 * fy ** 0.6
            k = bend * edge * (0.82 + 0.36 * tone)
            base = (118 + 26 * tone, 66 + 14 * tone, 46 + 10 * tone)
            img.put(x, y, base[0] * k, base[1] * k, base[2] * k)
            if fy > 0.94:
                img.mul(x, y, 0.45)
            if fx < 0.06:
                img.mul(x, y, 0.6)
            # moss patches in the joints
            m = pfbm(x / size, y / size, 8, 177, 3)
            if m > 0.60 and fy > 0.75:
                img.blend(x, y, 70, 92, 48, (m - 0.60) * 2.2)
    add_grain(img, 8, period=32, seed=3)
    return img

def tex_corrugated(size=512):
    """Corrugated galvanised sheet with ribs, rust blooms and bolts."""
    img = Img(size, size, (128, 134, 138, 255))
    ribs = 32
    for y in range(size):
        for x in range(size):
            u = (x + 0.5) / size * ribs
            rib = 0.5 + 0.5 * math.cos(u * math.tau)
            lum = 0.72 + 0.42 * rib
            n = pfbm(x / size, y / size, 8, 51, 4)
            r = 132 * lum * (0.85 + 0.3 * n)
            g = 138 * lum * (0.85 + 0.3 * n)
            b = 142 * lum * (0.85 + 0.3 * n)
            img.put(x, y, r, g, b)
    # rust blooms
    for y in range(size):
        for x in range(size):
            m = pfbm(x / size, y / size, 5, 203, 4)
            if m > 0.60:
                k = min(1.0, (m - 0.60) * 3.2)
                img.blend(x, y, 128, 66, 34, k * 0.75)
    # horizontal sheet seams + bolts
    for sy in range(0, size, size // 4):
        img.rect(0, sy, size, sy + 3, (70, 74, 78), 0.8)
        img.rect(0, sy + 3, size, sy + 5, (190, 196, 200), 0.25)
        for bx in range(8, size, 32):
            img.rect(bx, sy - 3, bx + 4, sy + 1, (58, 60, 64))
            img.rect(bx, sy - 4, bx + 4, sy - 3, (176, 180, 184), 0.7)
    add_grain(img, 6, period=60, seed=19)
    return img

def tex_concrete(size=512):
    """Cast concrete with formwork seams, pores, stains and a chipped edge."""
    img = Img(size, size)
    for y in range(size):
        for x in range(size):
            n = pfbm(x / size, y / size, 8, 77, 5)
            n2 = pfbm(x / size, y / size, 40, 9, 2)
            k = 0.80 + 0.30 * n + 0.10 * (n2 - 0.5)
            v = 152 * k
            img.put(x, y, v, v + 2, v + 4)
    # formwork panel joints (2x2) + tie holes
    for i in (0, size // 2):
        img.rect(0, i, size, i + 3, (88, 90, 92), 0.8)
        img.rect(0, i + 3, size, i + 5, (206, 208, 208), 0.35)
        img.rect(i, 0, i + 3, size, (88, 90, 92), 0.8)
        img.rect(i + 3, 0, i + 5, size, (206, 208, 208), 0.35)
    for qy in (size // 4, 3 * size // 4):
        for qx in (size // 4, 3 * size // 4):
            for dy in range(-4, 5):
                for dx in range(-4, 5):
                    d = math.hypot(dx, dy)
                    if d < 3.6:
                        img.mul(qx + dx, qy + dy, 0.55 + 0.35 * (d / 3.6))
    _grime(img, 52, top=0.10, bottom=0.12, vertical=0.4)
    add_grain(img, 7, period=44, seed=2)
    return img

def tex_asphalt(size=512, lanes=True, puddles=True):
    """Road surface: aggregate, cracks, patched seams, optional lane markings/puddles."""
    img = Img(size, size, (74, 76, 80, 255))
    for y in range(size):
        for x in range(size):
            n = pfbm(x / size, y / size, 14, 23, 4)
            g = _hash2(x, y, 55)
            v = 62 + 22 * n + 26 * g
            img.put(x, y, v, v + 1, v + 4)
    # repaired seam band (darker, smoother)
    for y in range(int(size * 0.44), int(size * 0.50)):
        for x in range(size):
            img.mul(x, y, 0.86)
    img.rect(0, int(size * 0.44), size, int(size * 0.44) + 2, (30, 30, 32), 0.7)
    # cracks
    rnd = random.Random(12)
    for _ in range(8):
        x = rnd.uniform(0, size); y = rnd.uniform(0, size)
        ang = rnd.uniform(0, math.tau)
        for _ in range(rnd.randint(60, 200)):
            ang += rnd.uniform(-0.35, 0.35)
            x += math.cos(ang) * 1.6; y += math.sin(ang) * 1.6
            img.mul(int(x) % size, int(y) % size, 0.60)
            img.mul(int(x + 1) % size, int(y) % size, 0.82)
    if lanes:
        # dashed centre line along X (so a road quad along Z shows the dashes across)
        y0 = int(size * 0.24)
        for d in range(0, size, size // 4):
            img.rect(d + 8, y0, d + size // 8, y0 + 10, (208, 204, 188), 0.78)
        # solid edge lines
        img.rect(0, int(size * 0.88), size, int(size * 0.88) + 6, (196, 192, 178), 0.62)
    if puddles:
        for y in range(size):
            for x in range(size):
                n = pfbm(x / size, y / size, 5, 311, 4)
                if n > 0.66:
                    k = min(1.0, (n - 0.66) * 4.5)
                    img.blend(x, y, 40, 52, 66, k * 0.6)   # wet asphalt sheen
    add_grain(img, 5, period=80, seed=31)
    return img

def tex_asphalt_plain(size=512):
    return tex_asphalt(size, lanes=False, puddles=False)

# ------------------------------------------------------------------ foliage cards (RGBA)
def _leaf_cluster(rnd, cx, cy, radius, hue=(70, 110, 44), spread=18):
    """Returns list of (x, y, r, g, b, a) leaf blobs around (cx, cy)."""
    out = []
    for _ in range(int(radius * radius * 0.16) + 6):
        ang = rnd.uniform(0, math.tau)
        d = radius * (rnd.random() ** 0.6)
        x = cx + math.cos(ang) * d
        y = cy + math.sin(ang) * d * 0.85
        sz = rnd.uniform(2.2, 5.6)
        tone = rnd.uniform(-spread, spread)
        out.append((x, y, sz, hue[0] + tone * 0.8, hue[1] + tone, hue[2] + tone * 0.5, 235))
    return out

def tex_foliage(size=256, kind='conifer', seed=5):
    """Alpha foliage card: a cluster of needles/leaves on transparent ground."""
    img = Img(size, size, (0, 0, 0, 0))
    rn = random.Random(seed)
    if kind == 'conifer':
        # a downward-fanning branch: several sprays of needles from the top-centre
        for spray in range(7):
            ang = rn.uniform(-1.15, 1.15) * 0.5 + (spray - 3) * 0.30
            ln = size * rn.uniform(0.48, 0.78)
            x0 = size * 0.5 + rn.uniform(-8, 8); y0 = size * 0.92 - spray * size * 0.045
            steps = int(ln / 2.2)
            for s in range(steps):
                t = s / steps
                x = x0 + math.sin(ang) * ln * t
                y = y0 - math.cos(ang) * ln * t * 0.92
                # needles on both sides of the twig
                for side in (-1, 1):
                    na = ang + side * rn.uniform(0.65, 1.15)
                    nl = rn.uniform(5, 16) * (0.55 + 0.6 * t)
                    for k in range(int(nl)):
                        xx = x + math.cos(na - math.pi / 2) * k * 0.9
                        yy = y + math.sin(na - math.pi / 2) * k * 0.9
                        g = rn.randint(64, 128); r = rn.randint(24, 58); b = rn.randint(22, 52)
                        shade = 0.65 + 0.55 * (1 - t) + rn.uniform(-0.12, 0.12)
                        img.blend(int(xx), int(yy), r * shade, g * shade, b * shade, 0.92)
                if s % 4 == 0:
                    img.blend(int(x), int(y), 70, 52, 34, 0.85)   # twig
    else:
        # broadleaf: overlapping round leaf clusters on a branch skeleton
        clusters = []
        for _ in range(26):
            ang = rn.uniform(0, math.tau)
            d = rn.uniform(0.08, 0.42) * size
            clusters.append((size * 0.5 + math.cos(ang) * d, size * 0.48 + math.sin(ang) * d * 0.92,
                             rn.uniform(0.055, 0.13) * size))
        # branches first (under the leaves)
        for (cx, cy, rad) in clusters:
            x0, y0 = size * 0.5 + rn.uniform(-10, 10), size * 0.78
            for s in range(14):
                t = s / 14.0
                img.blend(int(x0 + (cx - x0) * t), int(y0 + (cy - y0) * t), 72, 54, 36, 0.8)
        for (cx, cy, rad) in clusters:
            base_hue = (58 + rn.randint(-14, 16), 104 + rn.randint(-18, 22), 42 + rn.randint(-10, 12))
            for (x, y, sz, r, g, b, a) in _leaf_cluster(rn, cx, cy, rad, base_hue):
                # soft round leaf blob
                for dy in range(-int(sz), int(sz) + 1):
                    for dx in range(-int(sz), int(sz) + 1):
                        d2 = dx * dx + dy * dy
                        if d2 > sz * sz: continue
                        aa = a * (1.0 - d2 / (sz * sz)) * 0.55
                        img.blend(int(x + dx), int(y + dy), r, g, b, min(1.0, aa))
    return img

def tex_icon_fence(size=64):
    pass

# ------------------------------------------------------------------ extra materials for models
def tex_bark(size=256):
    """Plated vertical bark: deep furrows, ridges, moss flecks."""
    img = Img(size, size, (74, 58, 42, 255))
    for y in range(size):
        for x in range(size):
            # furrows: periodic ridged noise stretched vertically
            n = pfbm(x / size, y / size * 0.35, 12, 7, 4)
            ridge = 1.0 - abs(pfbm(x / size * 2.0, y / size * 0.4, 10, 23, 3) * 2.0 - 1.0)
            k = 0.55 + 0.55 * ridge + 0.25 * (n - 0.5)
            g = _hash2(x, y, 9)
            k *= 0.88 + 0.24 * g
            img.put(x, y, 96 * k, 74 * k, 52 * k)
    # moss / lichen flecks
    for y in range(size):
        for x in range(size):
            m = pfbm(x / size, y / size, 6, 71, 3)
            if m > 0.62:
                img.blend(x, y, 66, 88, 44, (m - 0.62) * 2.0)
    return img

def tex_foliage_dense(size=256, seed=5, hue=(58, 104, 44)):
    """Opaque packed leaf mass (crown spheres / bush blobs)."""
    img = Img(size, size, (hue[0] // 2, hue[1] // 2, hue[2] // 2, 255))
    rn = random.Random(seed)
    for i in range(1400):
        x = rn.uniform(0, size); y = rn.uniform(0, size)
        r = rn.uniform(3, 9)
        tone = rn.uniform(-16, 18)
        base = (hue[0] + tone, hue[1] + tone * 1.2, hue[2] + tone * 0.6)
        # leaf: small rotated ellipse
        ang = rn.uniform(0, math.pi)
        ca, sa = math.cos(ang), math.sin(ang)
        for dy in range(int(-r), int(r) + 1):
            for dx in range(int(-r), int(r) + 1):
                # ellipse in rotated space
                ux = dx * ca + dy * sa; uy = -dx * sa + dy * ca
                if (ux / (r * 1.5)) ** 2 + (uy / (r * 0.62)) ** 2 <= 1.0:
                    img.put((int(x + dx) % size), (int(y + dy) % size),
                            base[0] * rn.uniform(0.82, 1.15), base[1] * rn.uniform(0.82, 1.15), base[2] * rn.uniform(0.85, 1.15))
    return img

def tex_metal_dark(size=256):
    """Dark parkerised gun steel: brushed streaks, edge wear, faint oil sheen."""
    img = Img(size, size, (46, 48, 52, 255))
    rn = random.Random(3)
    for y in range(size):
        row = 0.82 + 0.36 * pfbm(0.0, y / size, 40, 13, 2)
        for x in range(size):
            n = pfbm(x / size, y / size * 0.12, 24, 5, 3)
            k = row * (0.86 + 0.30 * n)
            img.put(x, y, 50 * k, 52 * k, 57 * k)
    for _ in range(40):
        x = rn.randrange(size); y = rn.randrange(size)
        ln = rn.randint(3, 14)
        for i in range(ln):
            img.blend((x + i) % size, y, 120, 124, 130, 0.25)
    add_grain(img, 4, period=80, seed=2)
    return img

def tex_glass_dark(size=128):
    img = Img(size, size, (26, 34, 44, 255))
    for y in range(size):
        for x in range(size):
            t = y / size
            band = 0.5 + 0.5 * math.sin((x + y * 0.6) / size * math.tau * 1.5)
            k = 0.7 + 0.5 * (1 - t)
            img.put(x, y, 30 * k + 26 * band, 38 * k + 30 * band, 52 * k + 36 * band)
    return img

def tex_rubber(size=128):
    img = Img(size, size, (30, 30, 32, 255))
    add_grain(img, 12, period=32, seed=9)
    for y in range(0, size, 16):
        for x in range(size):
            img.mul(x, y, 0.72); img.mul(x, y + 1, 0.88)
    return img

def tex_car_paint(size=128):
    img = Img(size, size, (150, 152, 156, 255))
    for y in range(size):
        for x in range(size):
            n = pfbm(x / size, y / size, 5, 21, 3)
            k = 0.82 + 0.34 * n
            img.put(x, y, 158 * k, 160 * k, 164 * k)
    add_grain(img, 4, period=48, seed=6)
    return img

def tex_ground_moss(size=512, seed=3):
    """Forest floor: mossy turf, earth patches, sparse leaf litter (calm, tiles well)."""
    img = Img(size, size)
    for y in range(size):
        v = y / size
        for x in range(size):
            u = x / size
            big = pfbm(u, v, 3, 41, 4)             # large patches
            mid = pfbm(u, v, 9, 17, 3)
            fine = pfbm(u, v, 48, 5, 2)
            g = _hash2(x, y, 3)
            # moss vs earth blend: deep desaturated greens with dark loam patches, kept
            # dark so the forest floor reads as woodland soil instead of a bright lawn
            earth = max(0.0, min(1.0, (0.56 - big) * 3.4))
            gr = 40 + 22 * mid + 12 * fine + 7 * g
            gg = 56 + 20 * mid + 11 * fine + 7 * g
            gb = 30 + 13 * mid + 7 * fine + 4 * g
            er = 58 + 16 * mid + 9 * fine
            eg = 48 + 13 * mid + 7 * fine
            eb = 34 + 10 * mid + 5 * fine
            r = gr * (1 - earth) + er * earth
            gch = gg * (1 - earth) + eg * earth
            b = gb * (1 - earth) + eb * earth
            img.put(x, y, r, gch, b)
    # sparse fallen leaves + twigs (small, low contrast)
    rn = random.Random(seed)
    for _ in range(260):
        x = rn.uniform(0, size); y = rn.uniform(0, size)
        r = rn.uniform(1.6, 3.6)
        ang = rn.uniform(0, math.pi)
        tone = rn.uniform(0.55, 0.95)
        for dy in range(-int(r), int(r) + 1):
            for dx in range(-int(r), int(r) + 1):
                ux = dx * math.cos(ang) + dy * math.sin(ang)
                uy = -dx * math.sin(ang) + dy * math.cos(ang)
                if (ux / (r * 1.7)) ** 2 + (uy / (r * 0.7)) ** 2 <= 1.0:
                    img.blend((int(x + dx) % size), (int(y + dy) % size), 96 * tone, 74 * tone, 44 * tone, 0.55)
    for _ in range(50):
        x = rn.uniform(0, size); y = rn.uniform(0, size)
        ln = rn.randint(6, 20); ang = rn.uniform(0, math.tau)
        for i in range(ln):
            img.blend((int(x + math.cos(ang) * i) % size), (int(y + math.sin(ang) * i) % size), 64, 50, 34, 0.5)
    return img

def tex_ground_grass(size=512, seed=8):
    """Meadow turf with clover patches for the proving-ground surrounds."""
    img = Img(size, size)
    for y in range(size):
        v = y / size
        for x in range(size):
            u = x / size
            big = pfbm(u, v, 3, 61, 4)
            mid = pfbm(u, v, 12, 23, 3)
            fine = pfbm(u, v, 64, 7, 2)
            g = _hash2(x, y, 5)
            k = 0.72 + 0.40 * mid + 0.14 * (fine - 0.5) + 0.10 * (g - 0.5)
            dry = max(0.0, min(1.0, (big - 0.58) * 3.0))
            img.put(x, y, (54 + 34 * dry) * k, (78 - 16 * dry) * k, 38 * k)
    return img

def tex_roof_metal(size=512):
    return tex_corrugated(size)

def tex_fence(size=128):
    pass

# ------------------------------------------------------------------ sky panoramas
def tex_sky(kind='day', W=768, H=384, seed=7):
    """Equirectangular sky panorama with layered fbm clouds, horizon haze and a sun glow.

    Upper half = sky dome (v 0..0.5), lower half = ground haze (the renderer fades it into
    the horizon colour, so it only needs to match the horizon tone).
    """
    rn = random.Random(seed)
    palettes = {
        'day':    dict(top=(46, 92, 168), mid=(120, 160, 212), hor=(196, 214, 228), low=(112, 126, 132),
                       cloud_hi=(250, 248, 244), cloud_lo=(150, 162, 178), sun=(255, 244, 214), sun_az=0.72, haze=(210, 222, 230)),
        'dusk':   dict(top=(38, 44, 88), mid=(146, 92, 108), hor=(238, 150, 90), low=(92, 68, 54),
                       cloud_hi=(246, 176, 132), cloud_lo=(86, 66, 96), sun=(255, 196, 120), sun_az=0.30, haze=(226, 156, 104)),
        'winter': dict(top=(120, 156, 200), mid=(170, 198, 226), hor=(224, 234, 242), low=(178, 194, 208),
                       cloud_hi=(250, 252, 254), cloud_lo=(168, 182, 198), sun=(255, 250, 236), sun_az=0.62, haze=(226, 236, 242)),
        'forest': dict(top=(64, 116, 182), mid=(140, 178, 220), hor=(200, 220, 228), low=(84, 106, 84),
                       cloud_hi=(252, 250, 246), cloud_lo=(150, 166, 184), sun=(255, 246, 220), sun_az=0.62, haze=(212, 228, 232)),
        'night':  dict(top=(4, 8, 20), mid=(14, 24, 44), hor=(44, 58, 78), low=(22, 28, 36),
                       cloud_hi=(52, 66, 92), cloud_lo=(14, 20, 34), sun=(170, 186, 214), sun_az=0.72, haze=(40, 54, 72)),
    }
    p = palettes.get(kind, palettes['day'])
    top, mid, hor, low = p['top'], p['mid'], p['hor'], p['low']
    chi, clo, sun, haze = p['cloud_hi'], p['cloud_lo'], p['sun'], p['haze']
    sun_az = p['sun_az']
    clouds = kind != 'night'
    img = Img(W, H)
    for y in range(H):
        v = (y + 0.5) / H
        if v < 0.5:
            t = v / 0.5
            # zenith -> mid -> horizon (quadratic blend near the horizon)
            k1 = t
            r0 = top[0] + (mid[0] - top[0]) * k1
            g0 = top[1] + (mid[1] - top[1]) * k1
            b0 = top[2] + (mid[2] - top[2]) * k1
            k2 = t * t
            r0 = r0 + (hor[0] - r0) * k2
            g0 = g0 + (hor[1] - g0) * k2
            b0 = b0 + (hor[2] - b0) * k2
        else:
            t = (v - 0.5) / 0.5
            r0 = hor[0] + (low[0] - hor[0]) * t
            g0 = hor[1] + (low[1] - hor[1]) * t
            b0 = hor[2] + (low[2] - hor[2]) * t
        # spherical-ish vertical coordinate so clouds compress towards the horizon
        elev = max(0.0, 0.5 - v) * 2.0          # 1 at zenith, 0 at horizon
        vv = 1.0 - elev
        for x in range(W):
            u = (x + 0.5) / W
            r, g, b = r0, g0, b0
            if v < 0.5:
                # --- sun glow (broad halo + tighter core)
                du = abs(u - sun_az); du = min(du, 1.0 - du)
                dv = abs(v - 0.30)
                d = math.hypot(du * 1.6, dv)
                glow = max(0.0, 1.0 - d * 2.1) ** 2.4
                core = max(0.0, 1.0 - d * 6.5) ** 3.0
                if kind == 'night':
                    glow *= 0.35; core *= 0.6
                r += (sun[0] - r) * min(1.0, glow * 0.72 + core * 0.9)
                g += (sun[1] - g) * min(1.0, glow * 0.72 + core * 0.9)
                b += (sun[2] - b) * min(1.0, glow * 0.72 + core * 0.9)
                # --- clouds: two fbm layers mapped onto a curved dome
                if clouds:
                    # project onto a curved coordinate so clouds get smaller near the horizon
                    cu = u * 3.0
                    cv = vv * (0.55 + 0.75 * (1.0 - elev) ** 0.8) * 1.35
                    n1 = pfbm(cu * 0.5, cv * 0.6, 8, seed + 11, 5, 0.55)
                    n2 = pfbm(cu * 1.1 + 0.37, cv * 1.2, 16, seed + 29, 4, 0.5)
                    dens = n1 * 0.72 + n2 * 0.28
                    # threshold falls off near the horizon (thin veil there)
                    thr = 0.50 - 0.05 * (1.0 - elev)
                    if dens > thr:
                        a = min(1.0, (dens - thr) / 0.22)
                        a = a * a * (3 - 2 * a)
                        # shade: thicker core -> darker toward the base
                        shade = min(1.0, (dens - thr) / 0.30)
                        cr = clo[0] + (chi[0] - clo[0]) * (1.0 - shade * 0.82)
                        cg = clo[1] + (chi[1] - clo[1]) * (1.0 - shade * 0.82)
                        cb = clo[2] + (chi[2] - clo[2]) * (1.0 - shade * 0.82)
                        # sun-side rim brightening
                        cr += (sun[0] - cr) * glow * 0.5
                        cg += (sun[1] - cg) * glow * 0.5
                        cb += (sun[2] - cb) * glow * 0.5
                        # fade clouds out at the horizon haze
                        a *= 0.30 + 0.70 * elev
                        r += (cr - r) * a
                        g += (cg - g) * a
                        b += (cb - b) * a
                # horizon haze band
                if v > 0.40:
                    hb = (v - 0.40) / 0.10
                    hb = hb * hb
                    r += (haze[0] - r) * hb * 0.55
                    g += (haze[1] - g) * hb * 0.55
                    b += (haze[2] - b) * hb * 0.55
            img.put(x, y, r, g, b)
    if kind == 'night':
        # stars (deterministic scatter above the horizon)
        for _ in range(700):
            sx = rn.randrange(W); sy = rn.randrange(0, H // 2 - 10)
            v = (sy + 0.5) / H
            elev = max(0.0, 0.5 - v) * 2.0
            br = rn.uniform(70, 240) * (0.35 + 0.65 * elev)
            i = (sy * W + sx) * 4
            img.px[i] = min(255, int(img.px[i] + br))
            img.px[i+1] = min(255, int(img.px[i+1] + br * 0.98))
            img.px[i+2] = min(255, int(img.px[i+2] + br * 0.9))
        # moon disc
        mx, my = int(W * sun_az), int(H * 0.20)
        rad = max(8, W // 40)
        for y in range(my - rad * 2, my + rad * 2):
            for x in range(mx - rad * 2, mx + rad * 2):
                if x < 0 or y < 0 or x >= W or y >= H: continue
                d = math.hypot(x - mx, y - my)
                if d < rad:
                    k = 1.0 - (d / rad) ** 4
                    img.blend(x, y, 224, 230, 242, 0.92 * k)
                elif d < rad * 2.2:
                    k = max(0.0, 1.0 - (d - rad) / (rad * 1.2))
                    img.blend(x, y, 150, 164, 190, 0.16 * k)
    return img

def sky_unused():
    pass


def tex_foliage_needles(size=256, seed=4):
    """Opaque needle mass for conifer tiers (dense dark-green sprays, no alpha)."""
    img = Img(size, size, (26, 40, 24, 255))
    rn = random.Random(seed)
    # many short needle strokes in layered directions
    for layer in range(5):
        ang = (-0.9 + layer * 0.45) + 0.2
        for i in range(2600):
            x = rn.uniform(0, size); y = rn.uniform(0, size)
            ln = rn.uniform(3.5, 8.0)
            shade = rn.uniform(0.55, 1.15) * (0.8 + 0.1 * layer)
            g = int(64 * shade + rn.uniform(0, 18))
            r = int(30 * shade + g * 0.32)
            b = int(26 * shade + g * 0.18)
            ca, sa = math.cos(ang + rn.uniform(-0.5, 0.5)), math.sin(ang + rn.uniform(-0.5, 0.5))
            for k in range(int(ln) + 1):
                px = int(x + ca * k) % size; py = int(y + sa * k) % size
                img.put(px, py, r, g, b)
    return img


# ------------------------------------------------------------------ particle sprites
# The particle system used to draw single radial blobs ("circles"): one soft dot per sprite.
# Real muzzle smoke, fire, dust and blood are fractal and irregular, so each effect gets a
# dedicated sprite set built from periodic fbm noise with wispy filaments, lumps and holes.
# All sprites are 128x128 RGBA with a clean alpha falloff to 0 at the borders (so quads never
# show a square edge) and a bright core / soft body / ragged rim structure.

def _clamp01(v):
    return 0.0 if v < 0.0 else (1.0 if v > 1.0 else v)


def _smoothstep(e0, e1, x):
    if e1 == e0:
        return 0.0 if x < e0 else 1.0
    t = _clamp01((x - e0) / (e1 - e0))
    return t * t * (3.0 - 2.0 * t)


def _radial_mask(u, v, r0=0.86, r1=1.0):
    """Circular falloff used only as a clipping envelope, never as the whole sprite."""
    d = math.sqrt(u * u + v * v)
    return 1.0 - _smoothstep(r0, r1, d)


def tex_smoke(seed=101, size=128, dense=False):
    """Wispy smoke puff: fractal density with filaments, ragged edge and a few holes."""
    img = Img(size, size, (0, 0, 0, 0))
    S = float(size)
    for y in range(size):
        for x in range(size):
            u = (x + 0.5) / S * 2.0 - 1.0
            v = (y + 0.5) / S * 2.0 - 1.0
            # domain warp so the noise curls instead of looking like a blob of value noise
            wx = pfbm(u * 0.5 + 1.3, v * 0.5 + 0.7, 3, seed + 5, 3) - 0.5
            wy = pfbm(u * 0.5 + 4.1, v * 0.5 + 2.9, 3, seed + 9, 3) - 0.5
            uu = u + wx * 0.55
            vv = v + wy * 0.55
            base = pfbm(uu * 0.5 + 0.5, vv * 0.5 + 0.5, 4, seed, 4, 0.55)
            fine = pfbm(uu * 0.5 + 0.5, vv * 0.5 + 0.5, 14, seed + 31, 3, 0.5)
            # billowy lobes + thin filaments
            dens = base * 0.78 + fine * 0.22
            dens = (dens - 0.34) / 0.42
            dens = _clamp01(dens)
            mask = _radial_mask(u * 1.04, v * 1.04, 0.52, 0.99)
            a = _clamp01(dens * 1.35) * mask
            # keep some pinholes in the body: real smoke is never a solid disc
            hole = pfbm(uu * 0.5 + 9.1, vv * 0.5 + 3.3, 7, seed + 71, 2)
            a *= _smoothstep(0.30, 0.42, hole + 0.22 * dens)
            if a <= 0.004:
                continue
            # shading: the top-left of the puff catches light, the core is a bit brighter
            shade = 0.70 + 0.30 * (0.5 + 0.5 * (-v * 0.6 + -u * 0.35)) + 0.12 * (fine - 0.5)
            if dense:
                r, g, b = 62 * shade, 60 * shade, 58 * shade
            else:
                r, g, b = 168 * shade, 168 * shade, 172 * shade
            img.put(x, y, r, g, b, a * 255.0)
    return img


def tex_fire(seed=202, size=128):
    """Flame tongue: hotter core, orange body, torn red edges and vertical streaking."""
    img = Img(size, size, (0, 0, 0, 0))
    S = float(size)
    for y in range(size):
        for x in range(size):
            u = (x + 0.5) / S * 2.0 - 1.0
            v = (y + 0.5) / S * 2.0 - 1.0
            # stretch vertically: flames are longer than they are wide, and the
            # sprite is anchored low so the plume rises out of the muzzle
            uu = u * 1.42
            vv = (v - 0.18) * 0.60
            wx = pfbm(uu * 0.6 + 2.2, vv * 0.6 + 1.1, 3, seed + 3, 3) - 0.5
            base = pfbm(uu * 0.5 + 0.5 + wx * 0.5, vv * 0.5 + 0.5, 4, seed, 4, 0.55)
            tongue = pfbm(uu * 0.5 + 5.0, vv * 0.5 + 5.0, 8, seed + 13, 3, 0.5)
            dens = base * 0.72 + tongue * 0.28
            dens = _clamp01((dens - 0.28) / 0.50)
            mask = _radial_mask(u * 1.06, (v - 0.16) * 1.02, 0.42, 1.0)
            body = dens * mask
            # temperature: white-yellow core -> orange -> deep red rim
            heat = _clamp01(body * 1.65 - 0.25 * (abs(v) ** 1.3))
            if heat <= 0.01:
                continue
            core = _smoothstep(0.45, 0.92, heat)
            r = 255.0
            g = 70.0 + 170.0 * core + 30.0 * dens
            b = 16.0 + 120.0 * _smoothstep(0.72, 1.0, heat)
            # torn outer edge: erode the rim with fine noise
            rim = _smoothstep(0.16, 0.34, body + 0.24 * (tongue - 0.5))
            a = _clamp01(body * 1.9) * rim
            img.put(x, y, r, g, b, a * 255.0)
    return img


def tex_flash(seed=303, size=128):
    """Muzzle flash: a star of rays + a hot core, not a round blob."""
    img = Img(size, size, (0, 0, 0, 0))
    S = float(size)
    rays = []
    rnd = random.Random(seed)
    for i in range(9):
        ang = (i + rnd.uniform(-0.22, 0.22)) / 9.0 * 2.0 * math.pi
        ln = rnd.uniform(0.45, 0.95)
        wd = rnd.uniform(0.06, 0.16)
        rays.append((ang, ln, wd))
    for y in range(size):
        for x in range(size):
            u = (x + 0.5) / S * 2.0 - 1.0
            v = (y + 0.5) / S * 2.0 - 1.0
            r = math.sqrt(u * u + v * v)
            ang = math.atan2(v, u)
            # core: compact gaussian-ish hot spot, slightly irregular
            n = pfbm(u * 0.5 + 0.5, v * 0.5 + 0.5, 6, seed, 3)
            core = max(0.0, 1.0 - r / (0.34 + 0.10 * n))
            core = core ** 1.6
            # rays: lobes that fade with distance
            ray = 0.0
            for (a0, ln, wd) in rays:
                da = abs(((ang - a0 + math.pi) % (2.0 * math.pi)) - math.pi)
                if da < wd * 3.0:
                    k = max(0.0, 1.0 - da / (wd * (1.6 + 0.8 * n)))
                    rr = max(0.0, 1.0 - r / (ln * (0.9 + 0.25 * n)))
                    ray = max(ray, k * k * rr * rr)
            spin = pfbm(u * 0.5 + 3.7, v * 0.5 + 8.1, 10, seed + 17, 3)
            glow = max(0.0, 1.0 - r / (0.72 + 0.16 * spin)) ** 2.2
            a = _clamp01(core * 1.35 + ray * 1.2 + glow * 0.35)
            if a <= 0.004:
                continue
            hot = _clamp01(core * 1.5 + ray)
            r = 255.0
            g = 205.0 + 50.0 * hot
            b = 120.0 + 135.0 * hot
            img.put(x, y, r, g, b, a * 255.0)
    return img


def tex_spark(seed=404, size=64):
    """Hot spark streak: an elongated glowing sliver with a white-hot head."""
    img = Img(size, size, (0, 0, 0, 0))
    S = float(size)
    for y in range(size):
        for x in range(size):
            u = (x + 0.5) / S * 2.0 - 1.0
            v = (y + 0.5) / S * 2.0 - 1.0
            # horizontal capsule: wide at the head (right), tapering into a tail (left)
            t = (u + 1.0) * 0.5                     # 0 tail .. 1 head
            head_r = 0.16 + 0.30 * t ** 2.2
            d = math.sqrt((v * (1.25 + 0.9 * (1.0 - t))) ** 2 + 0.0)
            body = max(0.0, 1.0 - d / max(0.05, head_r))
            n = pfbm(u * 0.5 + 0.5, v * 0.5 + 0.5, 8, seed, 2)
            tail = _smoothstep(0.0, 0.22, t) * _smoothstep(1.0, 0.86, t)
            a = _clamp01(body ** 1.4 * tail * (0.75 + 0.5 * n))
            if a <= 0.01:
                continue
            hot = _clamp01(body * 1.3 * t)
            r = 255.0
            g = 140.0 + 115.0 * hot
            b = 40.0 + 150.0 * hot * hot
            img.put(x, y, r, g, b, a * 255.0)
    return img


def tex_blood(seed=505, size=128):
    """Blood spray: one ragged central splatter with radiating streaks and torn drops
    (no round dots: every droplet is a stretched, noise-eroded blob)."""
    img = Img(size, size, (0, 0, 0, 0))
    rnd = random.Random(seed)
    # (center, direction, length, width) streaks
    streaks = []
    for i in range(14):
        ang = rnd.uniform(0, 2.0 * math.pi)
        r0 = rnd.uniform(0.08, 0.30)
        ln = rnd.uniform(0.28, 0.80)
        wd = rnd.uniform(0.035, 0.085)
        streaks.append((r0, ang, ln, wd))
    # droplets: small stretched blobs at various radii
    drops = []
    for i in range(22):
        ang = rnd.uniform(0, 2.0 * math.pi)
        rad = rnd.uniform(0.30, 0.95) ** 0.9
        drops.append((math.cos(ang) * rad, math.sin(ang) * rad, rnd.uniform(0.03, 0.075), ang))
    S = float(size)
    for y in range(size):
        for x in range(size):
            u = (x + 0.5) / S * 2.0 - 1.0
            v = (y + 0.5) / S * 2.0 - 1.0
            n = pfbm(u * 0.5 + 0.5, v * 0.5 + 0.5, 7, seed, 3)
            fine = pfbm(u * 0.5 + 3.1, v * 0.5 + 1.7, 16, seed + 11, 2)
            a = 0.0
            # central ragged pool
            rc = math.sqrt(u * u + v * v)
            core = max(0.0, 1.0 - rc / (0.26 + 0.22 * n + 0.10 * (fine - 0.5)))
            a = max(a, _clamp01(core ** 1.1) * 1.25)
            # streaks: capsule along the ray, eroded by noise
            for (r0, ang, ln, wd) in streaks:
                dx, dy = math.cos(ang), math.sin(ang)
                t = (u * dx + v * dy) - r0
                if t < 0.0 or t > ln:
                    continue
                perp = abs(-u * dy + v * dx)
                w = wd * (1.0 - 0.75 * t / ln) * (0.7 + 0.6 * n)
                if perp < w:
                    k = (1.0 - perp / w) * (1.0 - t / ln) ** 0.7
                    a = max(a, _clamp01(k * 1.5) * (0.65 + 0.5 * fine))
            # droplets: elongated along the radial direction, jagged edge
            for (dx, dy, rr, ang) in drops:
                ex, ey = math.cos(ang), math.sin(ang)
                px, py = u - dx, v - dy
                tx = px * ex + py * ey
                ty = -px * ey + py * ex
                d = math.sqrt((tx * 0.45) ** 2 + ty * ty)
                rr2 = rr * (0.75 + 0.5 * n)
                if d < rr2:
                    a = max(a, _clamp01((1.0 - d / rr2) ** 0.7) * (0.7 + 0.4 * fine))
            if a <= 0.01:
                continue
            shade = 0.5 + 0.5 * _clamp01(a)
            r = 142.0 * shade
            g = 8.0 * shade
            b = 8.0 * shade
            img.put(x, y, r, g, b, _clamp01(a) * 255.0)
    return img


def tex_dust(seed=606, size=128):
    """Ground dust / concrete powder: a low, wide, grainy cloud with a soft top."""
    img = Img(size, size, (0, 0, 0, 0))
    S = float(size)
    for y in range(size):
        for x in range(size):
            u = (x + 0.5) / S * 2.0 - 1.0
            v = (y + 0.5) / S * 2.0 - 1.0
            wx = pfbm(u * 0.5 + 1.1, v * 0.5 + 3.3, 3, seed + 2, 3) - 0.5
            base = pfbm(u * 0.5 + 0.5 + wx * 0.6, v * 0.5 + 0.5, 5, seed, 4, 0.55)
            fine = pfbm(u * 0.5 + 2.0, v * 0.5 + 7.0, 18, seed + 23, 2)
            dens = _clamp01((base * 0.8 + fine * 0.2 - 0.26) / 0.44)
            # flatten vertically and pull sideways: dust spreads along the surface
            mask = _radial_mask(u * 0.88, (v + 0.10) * 1.7, 0.42, 1.0)
            a = _clamp01(dens * 1.3) * mask
            if a <= 0.004:
                continue
            shade = 0.78 + 0.22 * (fine - 0.5) * 2.0 + 0.14 * (-v)
            r, g, b = 176 * shade, 163 * shade, 140 * shade
            img.put(x, y, r, g, b, a * 235.0)
    return img


def tex_debris(seed=707, size=64):
    """Small angular chip (stone/wood splinter) with a lit top-left face."""
    img = Img(size, size, (0, 0, 0, 0))
    S = float(size)
    rnd = random.Random(seed)
    verts = []
    nv = 5
    for i in range(nv):
        ang = i / float(nv) * 2.0 * math.pi + rnd.uniform(-0.25, 0.25)
        rad = rnd.uniform(0.5, 0.92)
        verts.append((math.cos(ang) * rad, math.sin(ang) * rad * rnd.uniform(0.55, 1.0)))
    for y in range(size):
        for x in range(size):
            u = (x + 0.5) / S * 2.0 - 1.0
            v = (y + 0.5) / S * 2.0 - 1.0
            # point-in-polygon (convex-ish fan)
            inside = True
            n = len(verts)
            for i in range(n):
                ax, ay = verts[i]
                bx, by = verts[(i + 1) % n]
                if (bx - ax) * (v - ay) - (by - ay) * (u - ax) < 0:
                    inside = False
                    break
            if not inside:
                continue
            # bevel shading: lighter towards the top-left
            edge = 1.0
            for i in range(n):
                ax, ay = verts[i]
                bx, by = verts[(i + 1) % n]
                ex, ey = bx - ax, by - ay
                el = math.hypot(ex, ey) or 1.0
                dist = ((u - ax) * ey - (v - ay) * ex) / el
                edge = min(edge, abs(dist) / 0.25)
            edge = _clamp01(edge)
            nz = pfbm(u * 0.5 + 0.5, v * 0.5 + 0.5, 6, seed, 2)
            shade = 0.62 + 0.30 * _clamp01(0.5 - u * 0.35 - v * 0.35) + 0.18 * (nz - 0.5)
            shade *= 0.72 + 0.28 * edge
            img.put(x, y, 128 * shade, 120 * shade, 104 * shade, 255)
    return img


def combine_atlas(cells, size=256):
    """Pack 2x2 sprite variants of (size/2) into one square atlas (alpha preserved)."""
    out = Img(size, size, (0, 0, 0, 0))
    half = size // 2
    k = 0
    for j in range(2):
        for i in range(2):
            if k >= len(cells):
                break
            c = cells[k]
            k += 1
            sx = c.w / float(half)
            sy = c.h / float(half)
            for y in range(half):
                sy_f = (y + 0.5) * sy - 0.5
                y0 = min(c.h - 1, max(0, int(sy_f)))
                for x in range(half):
                    sx_f = (x + 0.5) * sx - 0.5
                    x0 = min(c.w - 1, max(0, int(sx_f)))
                    si = (y0 * c.w + x0) * 4
                    di = ((j * half + y) * size + (i * half + x)) * 4
                    # box filter 2x2 for softness when down-scaled
                    r = g = b = aa = 0.0
                    wt = 0.0
                    for oy in (0, 1):
                        for ox in (0, 1):
                            yy = min(c.h - 1, y0 + oy); xx = min(c.w - 1, x0 + ox)
                            oi = (yy * c.w + xx) * 4
                            wv = (c.px[oi + 3] / 255.0) + 0.001
                            r += c.px[oi] * wv; g += c.px[oi + 1] * wv; b += c.px[oi + 2] * wv; aa += wv
                            wt += wv
                    wt = max(wt, 1e-6)
                    out.px[di] = int(r / wt); out.px[di + 1] = int(g / wt); out.px[di + 2] = int(b / wt)
                    out.px[di + 3] = int(min(255.0, c.px[si + 3] * 1.06)) if c.px[si + 3] > 0 else 0
    return out


def tex_smoke_atlas(size=256, seed=101):
    return combine_atlas([tex_smoke(seed + i * 37, 64, dense=False) for i in range(4)], size)


def tex_fire_atlas(size=256, seed=202):
    return combine_atlas([tex_fire(seed + i * 41, 64) for i in range(4)], size)


def tex_dust_atlas(size=256, seed=606):
    return combine_atlas([tex_dust(seed + i * 29, 64) for i in range(4)], size)


# ---------------------------------------------------------------- firearm / skin textures
def _aniso_steel(img, base, seed=5, streak=0.22):
    """Anisotropic brushed metal streaks along X (tileable)."""
    w, h = img.w, img.h
    for y in range(h):
        row = 0.86 + 0.28 * pfbm(0.0, y / h, 48, seed, 2)
        for x in range(w):
            n = pfbm(x / w * 1.0, y / h * 8.0, 40, seed + 3, 3) - 0.5
            k = row + n * streak
            i = (y * w + x) * 4
            img.px[i] = max(0, min(255, int(base[0] * k)))
            img.px[i+1] = max(0, min(255, int(base[1] * k)))
            img.px[i+2] = max(0, min(255, int(base[2] * k)))


def tex_gun_steel(size=256):
    """Parkerised / phosphate finish: fine grain with oil sheen and edge nicks."""
    img = Img(size, size, (150, 152, 158, 255))
    _aniso_steel(img, (150, 152, 158), seed=7, streak=0.16)
    rn = random.Random(11)
    for _ in range(48):                        # soft oil sheen, sparse
        x = rn.randrange(size); y = rn.randrange(size)
        rx = rn.randint(8, 26); ry = rn.randint(2, 5)
        k = rn.uniform(0.93, 0.985)
        for dy in range(-ry, ry + 1):
            for dx in range(-rx, rx + 1):
                if (dx / rx) ** 2 + (dy / ry) ** 2 <= 1.0:
                    img.mul((x + dx) % size, (y + dy) % size, k)
    for _ in range(70):                        # lighter scuffs
        x = rn.randrange(size); y = rn.randrange(size)
        ln = rn.randint(4, 18)
        for i in range(ln):
            img.blend((x + i) % size, y, 200, 204, 210, 0.35)
    add_grain(img, 5, period=96, seed=13)
    return img


def tex_gun_blued(size=256):
    """Blued steel: deep blue-black with a soft oxide sheen."""
    img = Img(size, size, (74, 82, 104, 255))
    _aniso_steel(img, (74, 82, 104), seed=17, streak=0.20)
    rn = random.Random(23)
    for _ in range(90):
        x = rn.randrange(size); y = rn.randrange(size)
        ln = rn.randint(5, 22)
        for i in range(ln):
            img.blend((x + i) % size, y, 120, 132, 168, 0.28)
    add_grain(img, 4, period=80, seed=19)
    return img


def tex_gun_polymer(size=256):
    """Moulded glass-filled nylon: fine pebble grain, low contrast."""
    img = Img(size, size, (62, 64, 68, 255))
    w, h = img.w, img.h
    for y in range(h):
        for x in range(w):
            n = pfbm(x / w, y / h, 72, 29, 3) - 0.5
            k = 0.92 + n * 0.34
            i = (y * w + x) * 4
            img.px[i] = max(0, min(255, int(62 * k)))
            img.px[i+1] = max(0, min(255, int(64 * k)))
            img.px[i+2] = max(0, min(255, int(68 * k)))
    add_grain(img, 7, period=128, seed=31)
    return img


def tex_gun_polymer_tan(size=256):
    img = tex_gun_polymer(size)
    for i in range(0, size * size * 4, 4):
        img.px[i] = min(255, int(img.px[i] * 2.35))
        img.px[i+1] = min(255, int(img.px[i+1] * 1.95))
        img.px[i+2] = min(255, int(img.px[i+2] * 1.35))
    return img


def tex_gun_wood(size=256):
    """Walnut furniture: long grain lines with pores and a hand-rubbed sheen."""
    img = Img(size, size, (128, 84, 48, 255))
    w, h = img.w, img.h
    for y in range(h):
        for x in range(w):
            # grain runs along X: noise stretched 10x in X, warped
            warp = 0.06 * pfbm(x / w, y / h * 2.0, 6, 37, 2)
            g = pfbm(x / w, (y / h + warp) * 10.0, 26, 41, 3)   # integer spans: tiles in X and Y
            band = 0.5 + 0.5 * math.sin((y / h + warp) * math.tau * 9.0 + g * 5.0)
            k = 0.72 + 0.34 * band + 0.20 * (g - 0.5)
            r = 128 * k + band * 16
            gg = 84 * k + band * 9
            b = 48 * k + band * 5
            i = (y * w + x) * 4
            img.px[i] = max(0, min(255, int(r)))
            img.px[i+1] = max(0, min(255, int(gg)))
            img.px[i+2] = max(0, min(255, int(b)))
    add_grain(img, 5, period=120, seed=43)
    return img


def tex_gun_camo(size=256):
    """Multi-tonal tactical camo (sprayed blotches) for stock/accessory furniture."""
    img = Img(size, size, (86, 94, 68, 255))
    w, h = img.w, img.h
    cols = [(86, 94, 68), (60, 66, 50), (112, 104, 78), (48, 52, 44)]
    for y in range(h):
        for x in range(w):
            u = x / w; v = y / h
            n = pfbm(u, v, 4, 53, 3)
            n2 = pfbm(u, v, 11, 59, 2)
            k = int((n * 0.75 + n2 * 0.25) * 4.0)
            k = max(0, min(3, k))
            c = cols[k]
            shade = 0.86 + 0.28 * pfbm(u, v, 24, 61, 2)
            i = (y * w + x) * 4
            img.px[i] = max(0, min(255, int(c[0] * shade)))
            img.px[i+1] = max(0, min(255, int(c[1] * shade)))
            img.px[i+2] = max(0, min(255, int(c[2] * shade)))
    add_grain(img, 4, period=140, seed=67)
    return img


def tex_skin(size=256):
    """Hand skin for the view-model arms: warm tone, pores, hair follicles, light blotching.
    Tan/olive mid-eastern complexion."""
    img = Img(size, size, (176, 132, 98, 255))
    w, h = img.w, img.h
    for y in range(h):
        for x in range(w):
            u = x / w; v = y / h
            # mottling: 3 octaves of red/green-ish splotches
            n1 = pfbm(u, v, 5, 71, 3) - 0.5
            n2 = pfbm(u, v, 28, 73, 2) - 0.5
            blot = n1 * 0.16 + n2 * 0.10
            # fine pore speckle
            pore = (pfbm(u, v, 120, 79, 1) - 0.5) * 0.08
            r = 176 * (1 + blot + pore)
            g = 132 * (1 + blot * 0.9 + pore)
            b = 98 * (1 + blot * 0.75 + pore)
            # subtle warm/red flush in some patches
            flush = max(0.0, pfbm(u, v, 3, 83, 2) - 0.60) * 0.55
            r += 40 * flush
            g -= 6 * flush
            b -= 8 * flush
            i = (y * w + x) * 4
            img.px[i] = max(0, min(255, int(r)))
            img.px[i+1] = max(0, min(255, int(g)))
            img.px[i+2] = max(0, min(255, int(b)))
    rn = random.Random(89)
    for _ in range(150):                      # dark hair follicles (kept subtle: strong dots
        x = rn.randrange(w); y = rn.randrange(h)   # read as orange speckle on the forearm)
        img.blend(x, y, 132, 96, 68, 0.22)
        if rn.random() < 0.4:
            img.blend((x + 1) % w, y, 142, 106, 78, 0.16)
    for _ in range(26):                       # faint veins / creases
        x = rn.randrange(w); y = rn.randrange(h)
        ang = rn.uniform(0, math.pi)
        length = rn.randint(10, 42)
        for i in range(length):
            px = int(x + math.cos(ang + math.sin(i * 0.35) * 0.4) * i) % w
            py = int(y + math.sin(ang) * i * 0.4) % h
            img.blend(px, py, 150, 106, 84, 0.16)
    add_grain(img, 3, period=180, seed=97)
    return img


def tex_glove_black(size=256):
    """Black tactical glove leather: pebble grain, stitched seams."""
    img = Img(size, size, (40, 41, 44, 255))
    w, h = img.w, img.h
    for y in range(h):
        for x in range(w):
            n = pfbm(x / w, y / h, 60, 101, 3) - 0.5
            k = 0.86 + n * 0.4
            i = (y * w + x) * 4
            img.px[i] = max(0, min(255, int(40 * k)))
            img.px[i+1] = max(0, min(255, int(41 * k)))
            img.px[i+2] = max(0, min(255, int(44 * k)))
    # stitching lines every 32 px
    for y in range(16, h, 64):
        for x in range(w):
            if (x // 4) % 2 == 0:
                img.blend(x, y % h, 86, 86, 90, 0.55)
    add_grain(img, 6, period=140, seed=103)
    return img


def tex_uniform_urban(size=256):
    """Urban camo fabric: grey/blue/slate blotches with a weave."""
    img = Img(size, size, (92, 96, 106, 255))
    w, h = img.w, img.h
    cols = [(92, 96, 106), (58, 62, 72), (132, 134, 140), (42, 46, 56), (160, 160, 164)]
    for y in range(h):
        for x in range(w):
            u = x / w; v = y / h
            n = pfbm(u, v, 3, 107, 3) * 0.72 + pfbm(u, v, 9, 109, 2) * 0.28
            k = max(0, min(len(cols) - 1, int(n * len(cols) * 1.05)))
            c = cols[k]
            # Weave at a 16-px period, not 4 px: the view-model sleeves are sampled
            # point-filtered by the software rasteriser at roughly 1/3 texel per screen
            # pixel, so sub-8-px detail turned into TV static on the forearms.
            weave = 0.96 + 0.08 * (0.5 + 0.5 * math.sin((x + y) * math.tau / 16.0))
            shade = weave * (0.94 + 0.12 * pfbm(u, v, 12, 113, 2))
            i = (y * w + x) * 4
            img.px[i] = max(0, min(255, int(c[0] * shade)))
            img.px[i+1] = max(0, min(255, int(c[1] * shade)))
            img.px[i+2] = max(0, min(255, int(c[2] * shade)))
    add_grain(img, 3, period=64, seed=127)
    return img


def tex_combat_sleeve(size=256):
    """Tactical combat shirt sleeve: solid slate-grey ripstop with a fine weave grid, a
    darker elbow panel and a couple of stitched seam bands. Deliberately NOT a camo blotch
    pattern: the old urban camo turned into grey blobs on the curved forearm and read as
    'camouflage blobs on a hosepipe'. Real sleeves are a single fabric colour with fine
    structure and seams."""
    img = Img(size, size, (68, 74, 56, 255))
    w, h = img.w, img.h
    for y in range(h):
        for x in range(w):
            u = x / w; v = y / h
            # ripstop micro-grid: a 1-px darker check every 8 px
            grid = 0.93 if (x % 8 == 0 or y % 8 == 0) else 1.0
            # soft large-scale shading (wool/poly blend mottling, low contrast)
            mott = 0.94 + 0.10 * pfbm(u, v, 10, 151, 2)
            k = grid * mott
            r = int(70 * k); g = int(76 * k); b = int(58 * k)
            # darker elbow reinforcement band around the middle of the tile
            band = 1.0
            if 0.42 < v < 0.58:
                band = 0.88
            # stitched seam lines
            if abs(v - 0.40) < 0.008 or abs(v - 0.60) < 0.008:
                r, g, b = int(r * 0.72), int(g * 0.72), int(b * 0.74)
            i = (y * w + x) * 4
            img.px[i] = max(0, min(255, int(r * band)))
            img.px[i+1] = max(0, min(255, int(g * band)))
            img.px[i+2] = max(0, min(255, int(b * band)))
    add_grain(img, 3, period=90, seed=157)
    return img


def tex_sweater_green(size=256):
    """Olive drab knit wool: vertical ribbing + fibre fuzz."""
    img = Img(size, size, (74, 96, 52, 255))
    w, h = img.w, img.h
    for y in range(h):
        for x in range(w):
            u = x / w; v = y / h
            rib = 0.86 + 0.24 * (0.5 + 0.5 * math.sin(x / w * math.tau * 16.0))
            fuzz = 0.86 + 0.30 * pfbm(u, v, 80, 131, 3)
            k = rib * fuzz
            r = 70 * k + 6 * fuzz
            g = 94 * k
            b = 50 * k
            i = (y * w + x) * 4
            img.px[i] = max(0, min(255, int(r)))
            img.px[i+1] = max(0, min(255, int(g)))
            img.px[i+2] = max(0, min(255, int(b)))
    add_grain(img, 5, period=150, seed=137)
    return img


def tex_camo_sleeve(size=256):
    """Urban camo sleeve (same palette as tex_uniform_urban, finer scale)."""
    img = tex_uniform_urban(size)
    return img
