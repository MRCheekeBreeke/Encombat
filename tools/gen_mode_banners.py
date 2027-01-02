#!/usr/bin/env python3
"""Procedural backgrounds for the three banners of the SpecOps mode plate.

Writes data/art/mode_survival.png, data/art/mode_tasks.png and data/art/mode_zombies.png
(1024 x 144, ~7.1:1 — the natural aspect of a banner row on the plate).  The art is
authored offline like the rest of data/art/*.png (external inputs to the asset compiler)
and is drawn in the same flat, painterly key visual style as the loading screens:
a two-stop sky gradient, a sun/moon disc, layered silhouettes of terrain and buildings
with atmospheric haze between the layers, and a little grain so gradients do not band.
"""
import math
import os
import random
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pngutil import write_png

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ART = os.path.join(ROOT, 'data', 'art')

W, H = 1024, 144


def lerp(a, b, t):
    return a + (b - a) * t


def lerp3(c0, c1, t):
    return (lerp(c0[0], c1[0], t), lerp(c0[1], c1[1], t), lerp(c0[2], c1[2], t))


def hash1(i, seed=0):
    n = (i * 374761393 + seed * 668265263) & 0xffffffff
    n = (n ^ (n >> 13)) * 1274126177 & 0xffffffff
    return ((n ^ (n >> 16)) & 0xffff) / 65535.0


def smooth_noise(x, seed=0, step=16.0):
    i = int(math.floor(x / step))
    f = x / step - i
    f = f * f * (3 - 2 * f)
    return lerp(hash1(i, seed), hash1(i + 1, seed), f)


class Canvas:
    def __init__(self, w, h):
        self.w, self.h = w, h
        self.px = bytearray(w * h * 4)
        for i in range(w * h):
            self.px[i * 4 + 3] = 255

    def set(self, x, y, c, a=1.0):
        if x < 0 or y < 0 or x >= self.w or y >= self.h:
            return
        o = (y * self.w + x) * 4
        if a >= 1.0:
            self.px[o] = int(max(0, min(255, c[0] * 255)))
            self.px[o + 1] = int(max(0, min(255, c[1] * 255)))
            self.px[o + 2] = int(max(0, min(255, c[2] * 255)))
        else:
            for k in range(3):
                v = self.px[o + k] / 255.0
                self.px[o + k] = int(max(0, min(255, (v * (1 - a) + c[k] * a) * 255)))

    def fill(self, c):
        for y in range(self.h):
            for x in range(self.w):
                self.set(x, y, c)

    def vgrad(self, top, bottom, y0=0, y1=None):
        if y1 is None:
            y1 = self.h
        for y in range(y0, y1):
            t = (y - y0) / max(1.0, (y1 - y0 - 1))
            c = lerp3(top, bottom, t)
            for x in range(self.w):
                self.set(x, y, c)

    def disc(self, cx, cy, r, c, alpha=1.0, glow=0.0):
        r2 = r * r
        R = r * (1.0 + glow) + 2.0
        for y in range(int(cy - R), int(cy + R) + 1):
            for x in range(int(cx - R), int(cx + R) + 1):
                d2 = (x - cx) ** 2 + (y - cy) ** 2
                if d2 <= r2:
                    self.set(x, y, c, alpha)
                elif glow > 0.0:
                    d = math.sqrt(d2)
                    if d <= r * (1 + glow):
                        k = 1.0 - (d - r) / (r * glow)
                        k = k * k * (3 - 2 * k)          # smooth radial falloff, no square edge
                        self.set(x, y, c, alpha * k * 0.42)

    def rect(self, x0, y0, x1, y1, c, alpha=1.0):
        for y in range(int(y0), int(y1)):
            for x in range(int(x0), int(x1)):
                self.set(x, y, c, alpha)

    def grain(self, amount=0.035, seed=7):
        for y in range(self.h):
            for x in range(self.w):
                n = ((x * 73856093) ^ (y * 19349663) ^ (seed * 83492791)) & 0xff
                d = (n / 255.0 - 0.5) * 2.0 * amount
                o = (y * self.w + x) * 4
                for k in range(3):
                    self.px[o + k] = int(max(0, min(255, self.px[o + k] + d * 255)))

    def save(self, path):
        write_png(path, self.w, self.h, self.px)


def skyline(cv, base_y, height, color, seed, alpha=1.0, step=9, lit=None, lit_chance=0.0, haze=0.0):
    """A row of boxy buildings from a hash per column; optional window lights."""
    rnd = random.Random(seed)
    x = 0
    while x < cv.w:
        bw = rnd.randint(step, step * 3)
        bh = rnd.randint(int(height * 0.35), int(height))
        top = base_y - bh
        cv.rect(x, top, x + bw, base_y, color, alpha)
        # a few roof details
        if rnd.random() < 0.35 and bw > 12:
            cv.rect(x + bw // 3, top - 2, x + bw // 3 + 2, top, color, alpha)
        if lit is not None and rnd.random() < lit_chance:
            nx = max(1, bw // 7)
            ny = max(1, bh // 9)
            for j in range(ny):
                for i in range(nx):
                    if rnd.random() < 0.35:
                        wx = x + 2 + i * 6
                        wy = top + 4 + j * 8
                        cv.rect(wx, wy, wx + 2, wy + 3, lit, 0.75)
        x += bw + rnd.randint(-2, 5)


def dunes(cv, base_y, amp, color, seed, alpha=1.0, step=26.0):
    for x in range(cv.w):
        h = amp * (smooth_noise(x, seed, step) * 0.7 + smooth_noise(x, seed + 11, step * 0.37) * 0.3)
        top = int(base_y - h)
        for y in range(top, cv.h):
            cv.set(x, y, color, alpha)


def palms(cv, base_y, count, color, seed, alpha=1.0, hmin=14, hmax=24):
    rnd = random.Random(seed)
    for _ in range(count):
        x = rnd.randint(10, cv.w - 10)
        h = rnd.randint(hmin, hmax)
        cv.rect(x, base_y - h, x + 1, base_y, color, alpha)
        for k in range(5):
            a = -2.6 + k * 0.55 + rnd.random() * 0.1
            for t in range(2, 8):
                fx = x + math.cos(a) * t * 1.5
                fy = base_y - h - 1 + math.sin(a) * t * 0.7 + t * 0.22
                cv.set(int(fx), int(fy), color, alpha)
                cv.set(int(fx), int(fy) + 1, color, alpha)


def vignette(cv, strength=0.30):
    for y in range(cv.h):
        dy = abs((y - cv.h * 0.5) / (cv.h * 0.5))
        for x in range(cv.w):
            dx = abs((x - cv.w * 0.5) / (cv.w * 0.5))
            d = max(dx, dy * 1.4)
            k = max(0.0, (d - 0.55) / 0.45) * strength
            if k <= 0.0:
                continue
            o = (y * cv.w + x) * 4
            for c in range(3):
                cv.px[o + c] = int(cv.px[o + c] * (1.0 - k))


def banner_survival():
    """Warm desert dusk over an old town: sun, dunes, flat roofs, domes, palms."""
    cv = Canvas(W, H)
    cv.vgrad((0.20, 0.30, 0.46), (0.93, 0.68, 0.40))
    cv.disc(790, 62, 22, (1.0, 0.90, 0.62), 0.95, glow=0.9)
    # thin evening cloud streaks
    for (cy, seed, w_a, col) in ((30, 13, 0.20, (0.42, 0.40, 0.50)), (48, 17, 0.26, (0.98, 0.76, 0.55)),
                                  (64, 19, 0.20, (0.86, 0.62, 0.44))):
        for x in range(W):
            n = smooth_noise(x, seed, 120.0)
            yy = cy + (n - 0.5) * 10.0
            th = 2.0 + n * 3.0
            for y in range(int(yy - th), int(yy + th) + 1):
                a = w_a * max(0.0, 1.0 - abs(y - yy) / max(0.5, th))
                cv.set(x, y, col, a)
    # far mesa / dune line
    dunes(cv, 96, 22, (0.62, 0.44, 0.30), 3)
    # distant town silhouette
    base = 118
    rnd = random.Random(21)
    x = 0
    col_far = (0.50, 0.35, 0.25)
    while x < W:
        bw = rnd.randint(24, 64)
        bh = rnd.randint(10, 28)
        cv.rect(x, base - bh, x + bw, base, col_far)
        # dome on some roofs
        if rnd.random() < 0.35:
            cx = x + bw * 0.5
            cy = base - bh
            for yy in range(-9, 2):
                half = int(math.sqrt(max(0.0, 81 - yy * yy)))
                cv.rect(cx - half, cy + yy, cx + half, cy + yy + 1, col_far)
        x += bw + rnd.randint(0, 6)
    # a minaret
    cv.rect(150, base - 46, 156, base, col_far)
    cv.rect(148, base - 52, 158, base - 46, col_far)
    cv.rect(151, base - 62, 155, base - 52, col_far)
    # near courtyard wall and roofs
    dunes(cv, 132, 8, (0.30, 0.21, 0.16), 9)
    # palms up front
    palms(cv, 138, 5, (0.12, 0.09, 0.08), 5, hmin=18, hmax=30)
    # haze band near the horizon
    for y in range(70, 104):
        k = 1.0 - abs(y - 88) / 18.0
        if k > 0:
            for x in range(W):
                cv.set(x, y, (0.95, 0.72, 0.45), k * 0.10)
    vignette(cv, 0.34)
    cv.grain(0.030, 1)
    return cv


def banner_tasks():
    """Cold night operation: dark blue sky, moon, searchlights, tense skyline."""
    cv = Canvas(W, H)
    cv.vgrad((0.03, 0.05, 0.10), (0.14, 0.20, 0.28))
    cv.disc(210, 40, 12, (0.85, 0.90, 0.98), 0.9, glow=1.1)
    # stars
    rnd = random.Random(4)
    for _ in range(160):
        x, y = rnd.randint(0, W - 1), rnd.randint(0, 78)
        cv.set(x, y, (0.75, 0.82, 0.95), rnd.random() * 0.7 + 0.2)
    # searchlight beams
    for (sx, ang, width) in ((420, -1.05, 0.05), (640, -1.30, 0.045), (840, -0.90, 0.04)):
        for t in range(140):
            cx = sx + math.cos(ang) * t
            cy = 130 + math.sin(ang) * t * 1.2
            w = t * width
            for dx in range(int(-w), int(w) + 1):
                a = (1.0 - abs(dx) / max(1.0, w)) * 0.10 * (1.0 - t / 150.0)
                if a > 0.004:
                    cv.set(int(cx + dx), int(cy), (0.62, 0.74, 0.92), a)
    # a faint dirty-orange horizon glow (city light pollution) behind the buildings
    for y in range(84, 132):
        k = math.sin(min(1.0, (y - 84) / 48.0) * math.pi)
        for x in range(W):
            cv.set(x, y, (0.55, 0.38, 0.28), 0.10 * k)
    # mid skyline
    skyline(cv, 128, 62, (0.08, 0.11, 0.16), 31, step=14)
    # near skyline with lit windows
    skyline(cv, 144, 40, (0.03, 0.045, 0.07), 47, step=11,
            lit=(0.95, 0.80, 0.40), lit_chance=0.5)
    # wet ground reflection strip
    for y in range(134, H):
        t = (y - 134) / max(1.0, H - 134)
        for x in range(W):
            cv.set(x, y, (0.04, 0.07, 0.10), 0.55 + 0.25 * t)
    # red beacon accents
    for bx in (300, 520, 730, 905):
        cv.disc(bx, 118, 1.2, (1.0, 0.25, 0.2), 0.9, glow=2.5)
    vignette(cv, 0.40)
    cv.grain(0.030, 2)
    return cv


def banner_zombies():
    """Contaminated zone: sickly green fog, dead forest, heaps of ruins, hazard strip."""
    cv = Canvas(W, H)
    cv.vgrad((0.08, 0.12, 0.10), (0.30, 0.38, 0.26))
    # sickly sun/moon through smog
    cv.disc(700, 48, 20, (0.78, 0.88, 0.52), 0.55, glow=1.0)
    # smog clouds
    for i in range(6):
        cy = 34 + i * 12
        for x in range(W):
            n = smooth_noise(x + i * 40, 50 + i, 70.0)
            for y in range(int(cy - 8 + n * 6), int(cy + 8 + n * 6)):
                cv.set(x, y, (0.34, 0.42, 0.28), 0.10)
    # ruined skyline (broken tops)
    rnd = random.Random(88)
    x = 0
    col = (0.10, 0.14, 0.10)
    while x < W:
        bw = rnd.randint(22, 54)
        bh = rnd.randint(18, 56)
        top = 124 - bh
        cv.rect(x, top, x + bw, 124, col)
        # crude jagged break at the top
        for k in range(0, bw, 3):
            off = int(rnd.random() * 6)
            cv.rect(x + k, top, x + k + 3, top + off, (0.30, 0.38, 0.26), 0.9)
        # dark window holes
        for wy in range(top + 8, 120, 9):
            for wx in range(x + 4, x + bw - 4, 7):
                r = rnd.random()
                if r < 0.55:
                    cv.rect(wx, wy, wx + 3, wy + 4, (0.03, 0.05, 0.03))
                elif r > 0.93:
                    cv.rect(wx, wy, wx + 3, wy + 4, (0.78, 0.58, 0.22), 0.6)
        x += bw + rnd.randint(0, 5)
    # dead trees in front
    rnd = random.Random(12)
    for _ in range(9):
        tx = rnd.randint(20, W - 20)
        th = rnd.randint(20, 40)
        ty = 130
        cv.rect(tx, ty - th, tx + 1, ty, (0.05, 0.07, 0.05))
        for b in range(3):
            by = ty - th + b * 6
            d = 1 if b % 2 == 0 else -1
            for t in range(1, 7):
                cv.set(tx + d * t, by - t, (0.05, 0.07, 0.05))
    # fog bank along the ground
    for y in range(108, H):
        k = math.sin(min(1.0, (y - 108) / (H - 108)) * math.pi) * 0.35
        for x in range(W):
            n = 0.6 + 0.4 * smooth_noise(x * 2.0 + y * 9.0, 71, 40.0)
            cv.set(x, y, (0.42, 0.52, 0.34), k * n)
    # biohazard-yellow accent line at the bottom (painted tape)
    for x in range(W):
        k = ((x // 14) % 2)
        if k == 0:
            for y in range(H - 6, H - 2):
                cv.set(x, y, (0.85, 0.75, 0.18), 0.55)
    vignette(cv, 0.42)
    cv.grain(0.035, 3)
    return cv


def main():
    os.makedirs(ART, exist_ok=True)
    out = [('mode_survival.png', banner_survival()),
           ('mode_tasks.png', banner_tasks()),
           ('mode_zombies.png', banner_zombies())]
    for name, cv in out:
        path = os.path.join(ART, name)
        cv.save(path)
        print('wrote', path, os.path.getsize(path), 'bytes')


if __name__ == '__main__':
    main()
