#!/usr/bin/env python3
"""Generates the Encombat application icon (Call-of-Duty style tactical emblem):
an olive/green plate with a compass ring and a prominent orange north arrow
(the minimap's highlighted north uses the same orange). Outputs:
  data/art/icon.png      - 256x256 RGBA PNG loaded at runtime for the window/taskbar icon
  data/art/encombat.ico  - Windows icon resource with 16/32/48/64/128/256 px images
  data/art/icon_16.png, icon_32.png (optional small previews)
"""
import os, sys, struct, math, zlib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pngutil import write_png

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ART = os.path.join(ROOT, 'data', 'art')


def clamp(v, a=0.0, b=1.0):
    return a if v < a else (b if v > b else v)


def smoothstep(e0, e1, x):
    t = clamp((x - e0) / (e1 - e0)) if e1 != e0 else (1.0 if x >= e1 else 0.0)
    return t * t * (3 - 2 * t)


def mix(a, b, t):
    return tuple(a[i] + (b[i] - a[i]) * t for i in range(len(a)))


def sd_rounded_box(px, py, hx, hy, r):
    qx = abs(px) - (hx - r)
    qy = abs(py) - (hy - r)
    ox = max(qx, 0.0)
    oy = max(qy, 0.0)
    return math.hypot(ox, oy) + min(max(qx, qy), 0.0) - r


def sd_segment(px, py, ax, ay, bx, by):
    vx, vy = bx - ax, by - ay
    wx, wy = px - ax, py - ay
    t = clamp((wx * vx + wy * vy) / (vx * vx + vy * vy))
    cx, cy = ax + vx * t, ay + vy * t
    return math.hypot(px - cx, py - cy)


def sample(u, v):
    """u, v in [-1, 1], v up. Returns RGBA 0..255."""
    # Palette: deep olive plate, tactical green, flame orange north arrow, dark outline.
    bg_dark = (14, 26, 16)
    bg_mid = (32, 54, 30)
    green = (126, 190, 70)
    green_hi = (176, 226, 104)
    green_lo = (66, 116, 40)
    orange = (255, 138, 28)
    orange_hi = (255, 188, 84)

    # Rounded plate with soft vertical gradient + bevel
    d = sd_rounded_box(u, v, 0.94, 0.94, 0.30)
    if d > 0.0:
        return (0, 0, 0, 0)
    edge = smoothstep(0.0, -0.05, d)  # 1 inside
    grad = clamp((v + 1.0) * 0.5)
    col = mix(bg_dark, bg_mid, grad ** 0.8)
    # Inner tactical green border line
    inner = abs(d + 0.085)
    border = smoothstep(0.022, 0.0, inner)
    col = mix(col, green_lo, border * 0.85)
    # Subtle diagonal camouflage stripes
    stripe = math.sin((u + v) * 7.5) * 0.5 + 0.5
    col = mix(col, (40, 66, 34), stripe * 0.16)

    # Compass ring
    r = math.hypot(u, v)
    ring = smoothstep(0.030, 0.012, abs(r - 0.58))
    col = mix(col, green_lo, ring * 0.9)
    ring2 = smoothstep(0.014, 0.004, abs(r - 0.58))
    col = mix(col, green, ring2 * 0.55)
    # Tick marks at N/E/S/W and diagonals
    ang = math.atan2(u, v)  # 0 = up (north), clockwise
    for k in range(8):
        a = k * math.pi / 4.0
        da = abs(math.atan2(math.sin(ang - a), math.cos(ang - a)))
        if da < 0.05 and 0.66 < r < 0.80:
            col = mix(col, green_hi if k == 0 else green, 0.9)

    # North arrow: a tall diamond/kite pointing up, orange, with a lighter facet on the right
    # half (classic CoD compass diamond), plus a small orange "N" tick above the ring.
    def kite(px, py, top=(0.0, 0.52), midy=0.10, half=0.24, bot=(0.0, -0.16)):
        # Two triangles: upper (apex, left-mid, right-mid) and lower (left-mid, right-mid, bot)
        return None
    # Big north dart: apex at v=0.50, shoulders at v=0.06 |u|=0.23, tail notch at v=-0.14
    apex = (0.0, 0.50)
    sh_l = (-0.23, 0.04)
    sh_r = (0.23, 0.04)
    notch = (0.0, -0.16)

    def in_tri(p, a, b, c):
        def sgn(p1, p2, p3):
            return (p1[0] - p3[0]) * (p2[1] - p3[1]) - (p2[0] - p3[0]) * (p1[1] - p3[1])
        d1 = sgn(p, a, b)
        d2 = sgn(p, b, c)
        d3 = sgn(p, c, a)
        neg = (d1 < 0) or (d2 < 0) or (d3 < 0)
        pos = (d1 > 0) or (d2 > 0) or (d3 > 0)
        return not (neg and pos)

    pt = (u, v)
    left_half = in_tri(pt, apex, sh_l, notch)
    right_half = in_tri(pt, apex, sh_r, notch)
    # Soft edge via distance to the kite outline segments
    dl = min(sd_segment(u, v, *apex, *sh_l), sd_segment(u, v, *sh_l, *notch))
    dr = min(sd_segment(u, v, *apex, *sh_r), sd_segment(u, v, *sh_r, *notch))
    outline = smoothstep(0.035, 0.0, min(dl, dr)) if not (left_half or right_half) else 0.7
    if left_half or right_half:
        base = orange if left_half else orange_hi
        # drop shadow / dark seam at the centre
        seam = smoothstep(0.05, 0.0, abs(u))
        col = mix(col, (70, 34, 8), seam * 0.55)
        col = mix(col, base, 0.96)
    elif outline > 0.05:
        col = mix(col, (255, 170, 60), outline * 0.35)

    # North "N" bar above the ring (orange, the highlighted north)
    nb = sd_rounded_box(u, v - 0.80, 0.085, 0.055, 0.02)
    if nb < 0.035:
        col = mix(col, orange if nb > 0 else (30, 18, 6), smoothstep(0.035, 0.0, abs(nb)) * 0.95)

    # Subtle highlight sheen top-left
    sheen = smoothstep(0.0, 1.2, 0.8 - (u * -0.7 + v * 0.7)) if False else 0.0
    alpha = edge * 255.0
    return (int(clamp(col[0], 0, 255)), int(clamp(col[1], 0, 255)), int(clamp(col[2], 0, 255)), int(alpha))


def render(n):
    rgba = bytearray(n * n * 4)
    for y in range(n):
        v = 1.0 - 2.0 * (y + 0.5) / n
        for x in range(n):
            u = 2.0 * (x + 0.5) / n - 1.0
            # 2x2 supersampling for clean edges at small sizes
            acc = [0.0, 0.0, 0.0, 0.0]
            for sy in (-0.25, 0.25):
                for sx in (-0.25, 0.25):
                    uu = u + sx * (2.0 / n)
                    vv = v - sy * (2.0 / n)
                    c = sample(uu, vv)
                    wa = c[3] / 255.0
                    acc[0] += c[0] * wa
                    acc[1] += c[1] * wa
                    acc[2] += c[2] * wa
                    acc[3] += wa
            wa = acc[3] / 4.0
            if wa > 0.001:
                r = acc[0] / acc[3]
                g = acc[1] / acc[3]
                b = acc[2] / acc[3]
            else:
                r = g = b = 0
            i = (y * n + x) * 4
            rgba[i] = int(clamp(r, 0, 255))
            rgba[i + 1] = int(clamp(g, 0, 255))
            rgba[i + 2] = int(clamp(b, 0, 255))
            rgba[i + 3] = int(clamp(wa * 255.0, 0, 255))
    return bytes(rgba)


def write_ico(path, images):
    """images: list of (size, rgba bytes). Writes a multi-size PNG-compressed ICO."""
    n = len(images)
    header = struct.pack('<HHH', 0, 1, n)
    entries = bytearray()
    blobs = []
    offset = 6 + 16 * n
    for size, rgba in images:
        png = png_bytes(size, size, rgba)
        w = 0 if size >= 256 else size
        h = 0 if size >= 256 else size
        entries += struct.pack('<BBBBHHII', w, h, 0, 0, 1, 32, len(png), offset)
        blobs.append(png)
        offset += len(png)
    with open(path, 'wb') as f:
        f.write(header)
        f.write(entries)
        for b in blobs:
            f.write(b)


def png_bytes(w, h, rgba):
    def chunk(t, b):
        return struct.pack('>I', len(b)) + t + b + struct.pack('>I', zlib.crc32(t + b) & 0xffffffff)
    raw = bytearray()
    for y in range(h):
        raw.append(0)
        raw += rgba[y * w * 4:(y + 1) * w * 4]
    png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0))
    png += chunk(b'IDAT', zlib.compress(bytes(raw), 9)) + chunk(b'IEND', b'')
    return png


def main():
    os.makedirs(ART, exist_ok=True)
    big = render(256)
    write_png(os.path.join(ART, 'icon.png'), 256, 256, big)
    sizes = [16, 24, 32, 48, 64, 128, 256]
    imgs = [(256, big)]
    for s in sizes[:-1]:
        imgs.append((s, render(s)))
    imgs.sort(key=lambda t: t[0])
    write_ico(os.path.join(ART, 'encombat.ico'), imgs)
    print('wrote', os.path.join(ART, 'icon.png'), 'and encombat.ico with', len(imgs), 'sizes')


if __name__ == '__main__':
    main()
