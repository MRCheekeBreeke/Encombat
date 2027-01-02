#!/usr/bin/env python3
"""Encombat offline asset compiler.

Produces non-procedural-at-runtime resources:
  data/scripts/*.lua       weapon/attachment definitions and mod hooks
  data/maps/*.elvl         binary level files (one file per level)
  data/assets.epk          compressed archive of .etx/.emd/.ews/.elvl resources
Fonts (data/fonts/*.ttf) and AI-generated art (data/art/*.png) are external inputs.
"""
import os, sys, math, zlib, struct, json, random
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pngutil import read_png, resize_rgba, write_png
import meshgen as mg
import gunmodels as gm
import gen_tex

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATA = os.path.join(ROOT, 'data')

def crc32(b): return zlib.crc32(b) & 0xffffffff

# ------------------------------------------------------------------ .etx
def make_etx(w, h, rgba):
    comp = zlib.compress(bytes(rgba), 9)
    return b'ENCETX1' + struct.pack('<HHBB', w, h, 4, 1) + struct.pack('<I', len(comp))[:3] + comp

def make_etx_from_png(path, size=256):
    w, h, rgba = read_png(path)
    return make_etx(size, size, resize_rgba(w, h, rgba, size, size))

# ------------------------------------------------------------------ .ews
def make_ews(samples, rate=44100):
    pcm = bytearray()
    for s in samples:
        pcm += struct.pack('<h', max(-32767, min(32767, int(s))))
    comp = zlib.compress(bytes(pcm), 9)
    return (b'ENCEWS1' + struct.pack('<IHHII', rate, 1, 16, len(samples), 1) + comp)

# ------------------------------------------------------------------ DSP toolkit (offline, pure Python)
# A small synthesiser used by the offline asset compiler: every sound is built from several
# stages (transient, blast, body, mechanics, tail, Schroeder reverb) instead of one oscillator.
import random, math
SR = 44100

def _white(n, rnd):
    u = rnd.uniform
    return [u(-1.0, 1.0) for _ in range(n)]

def _pink(n, rnd):
    """Approximate 1/f noise (Paul Kellet's economy filter)."""
    w = _white(n, rnd)
    out = [0.0] * n
    b0 = b1 = b2 = 0.0
    for i in range(n):
        x = w[i]
        b0 = 0.99765 * b0 + x * 0.0990460
        b1 = 0.96300 * b1 + x * 0.2965164
        b2 = 0.57000 * b2 + x * 1.0526913
        out[i] = (b0 + b1 + b2 + x * 0.1848) * 0.22
    return out

def _brown(n, rnd):
    s = 0.0
    out = [0.0] * n
    for i in range(n):
        s = s * 0.997 + rnd.uniform(-1.0, 1.0) * 0.03
        out[i] = s * 6.0
    return out

def _lp(x, fc, sr=SR):
    """One-pole lowpass; fc may be a scalar or a per-sample list (sweeping cutoff)."""
    n = len(x)
    out = [0.0] * n
    s = 0.0
    if isinstance(fc, list):
        for i in range(n):
            a = 1.0 - math.exp(-2.0 * math.pi * fc[i] / sr)
            s += a * (x[i] - s)
            out[i] = s
    else:
        a = 1.0 - math.exp(-2.0 * math.pi * fc / sr)
        for i in range(n):
            s += a * (x[i] - s)
            out[i] = s
    return out

def _hp(x, fc, sr=SR):
    a = 1.0 - math.exp(-2.0 * math.pi * fc / sr)
    out = [0.0] * len(x)
    s = 0.0
    for i in range(len(x)):
        s += a * (x[i] - s)
        out[i] = x[i] - s
    return out

def _bp(x, f0, q=1.0, f1=None, sr=SR):
    """Resonant bandpass (Chamberlin state-variable filter) with an optional freq sweep."""
    n = len(x)
    out = [0.0] * n
    low = 0.0
    band = 0.0
    damp = 1.0 / max(0.05, q)
    if f1 is None:
        f1 = f0
    pi2 = math.pi
    for i in range(n):
        fc = f0 + (f1 - f0) * (i / float(max(1, n - 1)))
        f = 2.0 * math.sin(pi2 * min(fc, sr * 0.16) / sr)
        low += f * band
        high = x[i] - low - damp * band
        band += f * high
        out[i] = band
    return out

def _sine(freq, n, phase=0.0, sr=SR):
    out = [0.0] * n
    ph = phase
    if isinstance(freq, (tuple, list)):
        f0, f1 = freq
        for i in range(n):
            f = f0 + (f1 - f0) * (i / float(max(1, n - 1)))
            ph += 2.0 * math.pi * f / sr
            out[i] = math.sin(ph)
    else:
        w = 2.0 * math.pi * freq / sr
        for i in range(n):
            ph += w
            out[i] = math.sin(ph)
    return out

def _env(n, attack=0.001, decay=0.2, sr=SR, hold=0.0):
    """Linear attack, optional hold, then exponential decay with time constant `decay`."""
    na = max(1, int(attack * sr))
    nh = int(hold * sr)
    out = [0.0] * n
    k = math.exp(-1.0 / max(1.0, decay * sr))
    e = 1.0
    for i in range(n):
        if i < na:
            out[i] = i / float(na)
        elif i < na + nh:
            out[i] = 1.0
        else:
            out[i] = e
            e *= k
    return out

def _mix(dst, src, gain=1.0, offset=0):
    n = len(dst)
    off = int(offset)
    lim = min(len(src), n - off)
    for i in range(lim):
        dst[off + i] += src[i] * gain
    return dst

def _mul(a, b):
    return [x * y for x, y in zip(a, b)]

def _saturate(x, drive=3.0):
    """tanh soft clipping (models the overload of a muzzle blast / explosion)."""
    out = [0.0] * len(x)
    for i in range(len(x)):
        out[i] = math.tanh(x[i] * drive)
    return out

def _comb(x, delay, fb):
    n = len(x)
    out = [0.0] * n
    buf = [0.0] * delay
    idx = 0
    for i in range(n):
        y = buf[idx]
        out[i] = x[i] + y * fb
        buf[idx] = out[i]
        idx += 1
        if idx >= delay:
            idx = 0
    return out

def _allpass(x, delay, g):
    n = len(x)
    out = [0.0] * n
    buf = [0.0] * delay
    idx = 0
    for i in range(n):
        d = buf[idx]
        y = -g * x[i] + d
        buf[idx] = x[i] + g * y
        out[i] = y
        idx += 1
        if idx >= delay:
            idx = 0
    return out

def _reverb(x, size=1.0, decay=0.72, wet=0.25, tail=0.0, sr=SR, damp=3200.0):
    """Schroeder reverb: 4 parallel damped comb filters into 2 series allpasses."""
    n = len(x) + int(tail * sr)
    dry = x + [0.0] * (n - len(x))
    sc = sr / 44100.0 * size
    acc = [0.0] * n
    for j, d in enumerate((1116, 1188, 1277, 1356)):
        w = _comb(dry, max(8, int(d * sc)), decay)
        w = _lp(w, max(300.0, damp - j * 420.0))
        for i in range(n):
            acc[i] += w[i] * 0.25
    for d in (225, 556):
        acc = _allpass(acc, max(8, int(d * sc)), 0.5)
    g = wet
    return [dry[i] * (1.0 - g * 0.45) + acc[i] * g for i in range(n)]

def _finalize(x, peak=0.92, fade=0.012, sr=SR):
    """Peak-normalise, soft-limit, fade the tail to zero (no clicks) and convert to int16."""
    if not x:
        return []
    m = 0.0
    for v in x:
        a = v if v >= 0 else -v
        if a > m:
            m = a
    if m < 1e-9:
        return [0.0] * len(x)
    k = peak / m
    out = [0.0] * len(x)
    for i in range(len(x)):
        v = x[i] * k
        if v > 1.0:
            v = 1.0
        elif v < -1.0:
            v = -1.0
        out[i] = v
    nf = min(len(out), int(fade * sr))
    for i in range(nf):
        out[len(out) - 1 - i] *= i / float(max(1, nf))
    nf2 = min(len(out), int(0.0015 * sr))
    for i in range(nf2):
        out[i] *= i / float(max(1, nf2))
    return [v * 32767.0 for v in out]

# ---- stage builders -------------------------------------------------------
def _crack(rnd, dur=0.012, hp=1800.0, tau=0.0018):
    m = int(dur * SR)
    c = _hp(_white(m, rnd), hp)
    return _mul(c, _env(m, 0.00015, tau))

def _blast(rnd, dur, f_hi, f_lo, q=0.8, tau=0.04, drive=3.0):
    m = int(dur * SR)
    b = _bp(_white(m, rnd), f_hi, q, f_lo)
    b = _saturate(b, drive)
    return _mul(b, _env(m, 0.0004, tau))

def _thump(f0, f1, dur, tau, attack=0.0008):
    m = int(dur * SR)
    return _mul(_sine((f0, f1), m), _env(m, attack, tau))

def _click(rnd, f0, q, dur=0.03, tau=0.006, hp=600.0, gain=1.0):
    m = int(dur * SR)
    c = _bp(_white(m, rnd), f0 * 0.6, q, f0)
    c = _hp(c, hp)
    return _mul(c, [v * gain for v in _env(m, 0.0004, tau)])

def _ring(freqs, dur, taus, gain=1.0):
    """Inharmonic metallic ring (shell casing, suppressor tube, steel plate)."""
    m = int(dur * SR)
    out = [0.0] * m
    for f, t, g in zip(freqs, taus, [1.0 / (1 + i * 0.6) for i in range(len(freqs))]):
        _mix(out, _mul(_sine(f, m), _env(m, 0.0006, t)), gain * g)
    return out

def _grains(rnd, n, count, dur_ms=6.0, f0=900.0, f1=2600.0, gain=0.6):
    """Scatter of short filtered noise grains (debris, gravel, snow crunch)."""
    out = [0.0] * n
    for _ in range(count):
        m = int(dur_ms * 0.001 * SR * rnd.uniform(0.6, 1.4))
        g = _bp(_white(m, rnd), rnd.uniform(f0, f1), 1.2)
        g = _mul(g, _env(m, 0.0003, 0.0025))
        off = rnd.randrange(0, max(1, n - m))
        _mix(out, g, gain * rnd.uniform(0.4, 1.0), off)
    return out

def _fade_edges(x, sr=SR, a=0.002, r=0.02):
    n = len(x)
    na = min(n, int(a * sr)); nr = min(n, int(r * sr))
    for i in range(na):
        x[i] *= i / float(max(1, na))
    for i in range(nr):
        x[n - 1 - i] *= i / float(max(1, nr))
    return x

# ---- weapons --------------------------------------------------------------
def _gun_report(seed, body=(150, 70), tail=0.6, crack=0.9, mech=0.35, sub=0.55,
                bright=3600.0, blast_tau=0.045, slap=0.045, dur=None, mech_off=0.042):
    rnd = random.Random(seed)
    dur = dur if dur else (0.30 + tail)
    n = int(dur * SR)
    out = [0.0] * n
    if crack > 0:
        _mix(out, _crack(rnd, 0.014, 1600.0, 0.0020), crack * 1.6)
    if blast_tau > 0:
        _mix(out, _blast(rnd, min(dur, 0.34), bright, body[0] * 2.2, 0.8, blast_tau, 3.2), 1.0)
    _mix(out, _thump(body[0], body[1], min(dur, 0.26), 0.062, 0.0009), sub)
    if mech > 0:
        _mix(out, _click(rnd, 1900.0, 2.6, 0.035, 0.007, 700.0), mech * 0.42, mech_off)
        _mix(out, _click(rnd, 2900.0, 3.0, 0.030, 0.005, 900.0), mech * 0.28, mech_off + 0.048)
        _mix(out, _ring((2350.0, 3720.0, 5100.0), 0.10, (0.020, 0.013, 0.009)), mech * 0.10, mech_off + 0.004)
    if tail > 0:
        m = int(tail * SR)
        tl = _mul(_lp(_pink(m, rnd), 1300.0), _env(m, 0.012, tail * 0.32))
        _mix(out, tl, 0.60, int(0.010 * SR))
        _mix(out, _lp(tl, 800.0), 0.30, int(slap * SR))
    out = _reverb(out, size=1.25, decay=0.70, wet=0.20, damp=2600.0)
    return _finalize(out)

def _suppressed_report(seed, caliber='9'):
    rnd = random.Random(seed)
    dur = 0.42
    n = int(dur * SR)
    out = [0.0] * n
    body = {'9': (190, 105), '45': (150, 80), '556': (230, 110), '762': (170, 85)}[caliber]
    # mechanical: striker + slide cycling dominates
    _mix(out, _click(rnd, 1500.0, 2.2, 0.045, 0.010, 400.0), 0.55)
    _mix(out, _click(rnd, 2500.0, 2.8, 0.040, 0.007, 600.0), 0.35, 0.055)
    _mix(out, _ring((1850.0, 2900.0, 4300.0), 0.12, (0.022, 0.014, 0.010)), 0.16, 0.004)
    # gas hiss puff
    m = int(0.16 * SR)
    hiss = _mul(_bp(_white(m, rnd), 1400.0, 0.9, 3200.0), _env(m, 0.004, 0.030))
    _mix(out, hiss, 0.42, 0.006)
    # low thump
    _mix(out, _thump(body[0], body[1], 0.16, 0.038, 0.0015), 0.5)
    # tiny crack
    _mix(out, _crack(rnd, 0.008, 2600.0, 0.0012), 0.18)
    # short tail
    m = int(0.25 * SR)
    tl = _mul(_lp(_pink(m, rnd), 900.0), _env(m, 0.010, 0.070))
    _mix(out, tl, 0.18, 0.008)
    out = _reverb(out, size=0.9, decay=0.55, wet=0.10, damp=2200.0)
    return _finalize(out, peak=0.80)

# ---- explosions -----------------------------------------------------------
def _explosion(seed, dur, sub=(95, 32), sub_tau=0.28, roar_tau=0.22, crack=1.0,
               debris=1.0, tail=1.0, sub_gain=0.9, tail_lp=900.0, slap=0.11):
    rnd = random.Random(seed)
    n = int(dur * SR)
    out = [0.0] * n
    # 1) detonation transient
    _mix(out, _crack(rnd, 0.020, 1200.0, 0.0045), crack * 1.4)
    _mix(out, _blast(rnd, 0.22, 2600.0, 320.0, 0.7, 0.050, 4.0), 0.9 * crack)
    # 2) sub-bass boom with pitch drop
    _mix(out, _thump(sub[0], sub[1], min(dur, 0.9), sub_tau, 0.002), sub_gain)
    # 3) roaring body: brown noise + lp sweep + heavy saturation
    m = int(min(dur, 1.2) * SR)
    r = _saturate(_bp(_brown(m, rnd), 420.0, 0.7, 90.0), 2.6)
    _mix(out, _mul(r, _env(m, 0.004, roar_tau)), 1.0)
    # 4) crackle / debris
    if debris > 0:
        m = int(dur * SR)
        _mix(out, _grains(rnd, m, int(60 * dur), 9.0, 700.0, 3200.0, 0.35 * debris), 0.5, 0.03)
    # 5) rolling tail + echoes
    if tail > 0:
        m = int(min(dur, 1.8) * SR)
        tl = _mul(_lp(_pink(m, rnd), tail_lp), _env(m, 0.05, dur * 0.34))
        _mix(out, tl, 0.7 * tail, int(0.04 * SR))
        _mix(out, _lp(tl, tail_lp * 0.5), 0.28 * tail, int(slap * SR))
    out = _reverb(out, size=2.1, decay=0.78, wet=0.30, damp=2000.0)
    return _finalize(out)

# ---- steps / impacts ------------------------------------------------------
def _footstep(seed, kind='concrete'):
    rnd = random.Random(seed)
    n = int(0.30 * SR)
    out = [0.0] * n
    if kind == 'concrete':
        _mix(out, _mul(_bp(_white(int(0.10 * SR), rnd), 420.0, 1.1, 1500.0), _env(int(0.10 * SR), 0.002, 0.016)), 1.0)
        _mix(out, _mul(_bp(_white(int(0.05 * SR), rnd), 2400.0, 1.6), _env(int(0.05 * SR), 0.001, 0.008)), 0.45, 0.004)
        _mix(out, _thump(150, 70, 0.08, 0.020, 0.003), 0.5)
        _mix(out, _grains(rnd, int(0.20 * SR), 5, 5.0, 1500.0, 4200.0, 0.25), 0.3, 0.01)
    elif kind == 'metal':
        _mix(out, _mul(_bp(_white(int(0.10 * SR), rnd), 620.0, 1.4, 2000.0), _env(int(0.10 * SR), 0.001, 0.014)), 1.0)
        _mix(out, _ring((1180.0, 1960.0, 3050.0), 0.22, (0.035, 0.024, 0.014)), 0.35, 0.003)
        _mix(out, _thump(170, 90, 0.08, 0.018, 0.002), 0.4)
    elif kind == 'wood':
        _mix(out, _mul(_bp(_white(int(0.12 * SR), rnd), 260.0, 1.6, 900.0), _env(int(0.12 * SR), 0.002, 0.020)), 1.0)
        _mix(out, _ring((430.0, 760.0, 1180.0), 0.18, (0.030, 0.020, 0.012)), 0.3, 0.002)
        _mix(out, _thump(120, 62, 0.09, 0.022, 0.003), 0.55)
    elif kind == 'grass':
        _mix(out, _mul(_bp(_white(int(0.16 * SR), rnd), 1800.0, 0.7, 5200.0), _env(int(0.16 * SR), 0.006, 0.030)), 0.75)
        _mix(out, _grains(rnd, int(0.20 * SR), 9, 8.0, 2200.0, 6000.0, 0.4), 0.5, 0.004)
        _mix(out, _thump(120, 62, 0.10, 0.026, 0.006), 0.45)
    elif kind == 'snow':
        _mix(out, _mul(_bp(_white(int(0.18 * SR), rnd), 900.0, 0.6, 2600.0), _env(int(0.18 * SR), 0.010, 0.045)), 0.7)
        _mix(out, _grains(rnd, int(0.24 * SR), 26, 4.0, 1400.0, 4200.0, 0.35), 0.55, 0.002)
        _mix(out, _thump(110, 55, 0.10, 0.028, 0.008), 0.35)
    else:  # gravel / dirt
        _mix(out, _mul(_bp(_white(int(0.14 * SR), rnd), 1100.0, 0.8, 3000.0), _env(int(0.14 * SR), 0.003, 0.026)), 0.7)
        _mix(out, _grains(rnd, int(0.26 * SR), 22, 5.0, 1200.0, 3800.0, 0.5), 0.6, 0.003)
        _mix(out, _thump(130, 66, 0.09, 0.024, 0.004), 0.5)
    out = _reverb(out, size=0.6, decay=0.35, wet=0.06, damp=2400.0)
    return _finalize(_fade_edges(out, SR, 0.001, 0.03), peak=0.55)

def _impact(seed, kind='concrete'):
    rnd = random.Random(seed)
    n = int(0.42 * SR)
    out = [0.0] * n
    if kind == 'concrete':
        _mix(out, _crack(rnd, 0.010, 2200.0, 0.0022), 1.3)
        _mix(out, _mul(_bp(_white(int(0.11 * SR), rnd), 1300.0, 0.9, 2600.0), _env(int(0.11 * SR), 0.0006, 0.018)), 0.8)
        _mix(out, _thump(210, 90, 0.09, 0.022, 0.001), 0.45)
        _mix(out, _grains(rnd, int(0.32 * SR), 16, 7.0, 1400.0, 4600.0, 0.35), 0.4, 0.01)
    elif kind == 'metal':
        _mix(out, _crack(rnd, 0.008, 2600.0, 0.0016), 1.0)
        _mix(out, _ring((1420.0, 2180.0, 3370.0, 4720.0), 0.38, (0.075, 0.050, 0.034, 0.020)), 0.75, 0.001)
        _mix(out, _mul(_bp(_white(int(0.08 * SR), rnd), 2000.0, 1.4), _env(int(0.08 * SR), 0.0005, 0.012)), 0.6)
    elif kind == 'wood':
        _mix(out, _crack(rnd, 0.012, 1200.0, 0.003), 0.9)
        _mix(out, _mul(_bp(_white(int(0.14 * SR), rnd), 380.0, 1.5, 1100.0), _env(int(0.14 * SR), 0.0008, 0.024)), 0.9)
        _mix(out, _ring((300.0, 520.0, 870.0), 0.20, (0.035, 0.022, 0.014)), 0.3)
        _mix(out, _grains(rnd, int(0.28 * SR), 10, 6.0, 900.0, 3400.0, 0.3), 0.3, 0.008)
    else:  # flesh / soft body
        _mix(out, _mul(_bp(_white(int(0.12 * SR), rnd), 300.0, 1.0, 700.0), _env(int(0.12 * SR), 0.0012, 0.020)), 1.0)
        _mix(out, _thump(190, 80, 0.10, 0.024, 0.0012), 0.7)
        _mix(out, _mul(_bp(_white(int(0.08 * SR), rnd), 1500.0, 0.8), _env(int(0.08 * SR), 0.002, 0.016)), 0.25)
    out = _reverb(out, size=0.9, decay=0.5, wet=0.10, damp=2600.0)
    return _finalize(out, peak=0.75)

# ---- mechanics ------------------------------------------------------------
def _mech(seed, parts):
    """parts: list of (kind, offset_s, gain, params...)."""
    rnd = random.Random(seed)
    n = int(0.75 * SR)
    out = [0.0] * n
    for p in parts:
        kind, off, g = p[0], p[1], p[2]
        if kind == 'click':
            _mix(out, _click(rnd, p[3], p[4], p[5], p[6], p[7]), g, off)
        elif kind == 'ring':
            _mix(out, _ring(p[3], p[4], p[5]), g, off)
        elif kind == 'slide':
            m = int(p[3] * SR)
            s = _mul(_bp(_white(m, rnd), p[4], 1.1, p[5]), _env(m, p[6], p[7]))
            _mix(out, s, g, off)
        elif kind == 'thud':
            _mix(out, _thump(p[3], p[4], p[5], p[6], p[7]), g, off)
        elif kind == 'grain':
            _mix(out, _grains(rnd, int(p[3] * SR), p[4], p[5], p[6], p[7], p[8]), g, off)
    out = _reverb(out, size=0.5, decay=0.4, wet=0.08, damp=2800.0)
    return _finalize(out, peak=0.62)

# ---- catalog --------------------------------------------------------------
def _catalog():
    """Returns {name: zero-arg callable -> list of int16 samples}."""
    c = {}
    # --- gun reports per calibre/class
    c['rifle_556'] = lambda: _gun_report(11, body=(168, 74), tail=0.62, crack=1.0, mech=0.42, sub=0.55, bright=4200.0)
    c['rifle_545'] = lambda: _gun_report(12, body=(182, 82), tail=0.58, crack=0.95, mech=0.42, sub=0.5, bright=3900.0)
    c['rifle_762'] = lambda: _gun_report(13, body=(132, 58), tail=0.70, crack=1.0, mech=0.38, sub=0.72, bright=3400.0)
    c['rifle_58']  = lambda: _gun_report(14, body=(150, 66), tail=0.62, crack=0.95, mech=0.40, sub=0.6, bright=3700.0)
    c['pdw']       = lambda: _gun_report(21, body=(215, 96), tail=0.42, crack=0.85, mech=0.55, sub=0.40, bright=4600.0, blast_tau=0.032)
    c['lmg']       = lambda: _gun_report(31, body=(126, 54), tail=0.78, crack=0.95, mech=0.34, sub=0.80, bright=3100.0, blast_tau=0.052)
    c['shotgun']   = lambda: _gun_report(41, body=(104, 44), tail=0.55, crack=0.55, mech=0.20, sub=1.0, bright=2100.0, blast_tau=0.060, mech_off=0.11)
    c['sniper_762'] = lambda: _gun_report(51, body=(140, 60), tail=0.95, crack=1.1, mech=0.30, sub=0.72, bright=3200.0, slap=0.075)
    c['sniper_50']  = lambda: _gun_report(52, body=(96, 40), tail=1.15, crack=1.2, mech=0.32, sub=1.05, bright=2600.0, blast_tau=0.060, slap=0.09)
    c['pistol_9']  = lambda: _gun_report(61, body=(210, 92), tail=0.34, crack=0.9, mech=0.55, sub=0.40, bright=3800.0, blast_tau=0.030, mech_off=0.038)
    c['pistol_45'] = lambda: _gun_report(62, body=(160, 70), tail=0.42, crack=0.85, mech=0.50, sub=0.62, bright=3100.0, blast_tau=0.038, mech_off=0.045)
    c['pistol_57'] = lambda: _gun_report(63, body=(240, 108), tail=0.30, crack=1.05, mech=0.60, sub=0.32, bright=4800.0, blast_tau=0.026, mech_off=0.034)
    c['pistol_magnum'] = lambda: _gun_report(64, body=(126, 56), tail=0.55, crack=1.1, mech=0.45, sub=0.85, bright=2900.0, blast_tau=0.050, mech_off=0.05)
    # --- suppressed shots
    c['suppressed'] = lambda: _suppressed_report(71, '9')
    c['suppressed_45'] = lambda: _suppressed_report(72, '45')
    c['suppressed_556'] = lambda: _suppressed_report(73, '556')
    # --- launcher ignition / rockets
    c['gl_fire'] = lambda: _gun_report(81, body=(240, 120), tail=0.22, crack=0.35, mech=0.25, sub=0.85, bright=1500.0, blast_tau=0.045, mech_off=0.03)
    c['rocket_launch'] = lambda: _rocket(91)
    c['rocket_loop'] = lambda: _rocket_loop(92)
    # --- explosions
    c['explosion_frag'] = lambda: _explosion(101, 1.5, sub=(100, 34), sub_tau=0.30, roar_tau=0.24, tail=1.0)
    c['explosion_40mm'] = lambda: _explosion(102, 1.2, sub=(118, 42), sub_tau=0.22, roar_tau=0.17, tail=0.8, tail_lp=1000.0)
    c['explosion_rpg'] = lambda: _explosion(103, 1.9, sub=(88, 28), sub_tau=0.40, roar_tau=0.32, tail=1.25, sub_gain=1.0, tail_lp=820.0)
    c['explosion_flash'] = lambda: _flashbang(104)
    c['explosion_small'] = lambda: _explosion(105, 0.9, sub=(140, 50), sub_tau=0.16, roar_tau=0.12, tail=0.55, debris=0.5, tail_lp=1200.0)
    c['flashbang'] = lambda: _flashbang(106)
    # --- impacts
    c['impact_concrete'] = lambda: _impact(111, 'concrete')
    c['impact_metal'] = lambda: _impact(112, 'metal')
    c['impact_wood'] = lambda: _impact(113, 'wood')
    c['impact_flesh'] = lambda: _impact(114, 'flesh')
    c['ricochet'] = lambda: _ricochet(121)
    # --- footsteps (4 variants each, seeded)
    for i in range(4):
        c['step_concrete%d' % (i + 1)] = lambda i=i: _footstep(130 + i, 'concrete')
        c['step_metal%d' % (i + 1)] = lambda i=i: _footstep(140 + i, 'metal')
        c['step_wood%d' % (i + 1)] = lambda i=i: _footstep(150 + i, 'wood')
        c['step_gravel%d' % (i + 1)] = lambda i=i: _footstep(160 + i, 'gravel')
    for i in range(3):
        c['step_grass%d' % (i + 1)] = lambda i=i: _footstep(170 + i, 'grass')
        c['step_snow%d' % (i + 1)] = lambda i=i: _footstep(180 + i, 'snow')
    # --- weapon mechanics
    c['mag_out'] = lambda: _mech(201, [('click', 0.00, 0.8, 1450.0, 2.4, 0.030, 0.006, 500.0),
                                        ('slide', 0.01, 0.7, 0.11, 900.0, 2600.0, 0.010, 0.030),
                                        ('click', 0.11, 0.5, 900.0, 2.0, 0.030, 0.009, 300.0)])
    c['mag_in'] = lambda: _mech(202, [('slide', 0.00, 0.6, 0.07, 700.0, 1900.0, 0.008, 0.020),
                                       ('thud', 0.07, 0.8, 260.0, 120.0, 0.09, 0.020, 0.002),
                                       ('click', 0.09, 0.95, 1850.0, 2.8, 0.030, 0.005, 700.0),
                                       ('ring', 0.10, 0.12, (2100.0, 3300.0), 0.10, (0.018, 0.010))])
    c['bolt_rack'] = lambda: _mech(203, [('slide', 0.00, 0.8, 0.06, 1100.0, 3200.0, 0.006, 0.016),
                                          ('click', 0.055, 0.9, 2100.0, 3.0, 0.035, 0.006, 800.0),
                                          ('slide', 0.075, 0.7, 0.06, 1300.0, 3600.0, 0.006, 0.015),
                                          ('click', 0.13, 1.0, 2550.0, 3.4, 0.040, 0.007, 900.0),
                                          ('ring', 0.135, 0.18, (2400.0, 3900.0, 5600.0), 0.14, (0.022, 0.014, 0.008))])
    c['pump'] = lambda: _mech(204, [('slide', 0.00, 0.85, 0.09, 800.0, 2400.0, 0.006, 0.020),
                                     ('click', 0.10, 0.8, 1300.0, 2.2, 0.040, 0.008, 400.0),
                                     ('slide', 0.19, 0.8, 0.08, 950.0, 2800.0, 0.006, 0.018),
                                     ('click', 0.27, 0.9, 1500.0, 2.6, 0.040, 0.007, 500.0)])
    c['shell_insert'] = lambda: _mech(205, [('slide', 0.00, 0.5, 0.05, 800.0, 2200.0, 0.006, 0.014),
                                             ('click', 0.05, 0.85, 1200.0, 2.0, 0.030, 0.007, 400.0),
                                             ('thud', 0.06, 0.4, 200.0, 110.0, 0.06, 0.015, 0.002)])
    c['dry_fire'] = lambda: _mech(206, [('click', 0.00, 1.0, 2400.0, 4.0, 0.020, 0.0035, 1200.0),
                                         ('click', 0.012, 0.45, 1100.0, 2.0, 0.020, 0.006, 400.0)])
    c['weapon_switch'] = lambda: _mech(207, [('slide', 0.00, 0.45, 0.14, 500.0, 1800.0, 0.020, 0.050),
                                              ('click', 0.10, 0.6, 1600.0, 2.2, 0.030, 0.007, 500.0),
                                              ('click', 0.16, 0.75, 1300.0, 2.4, 0.030, 0.008, 450.0)])
    c['pin_pull'] = lambda: _mech(208, [('ring', 0.00, 0.35, (3100.0, 4700.0, 6300.0), 0.20, (0.030, 0.018, 0.010)),
                                         ('slide', 0.01, 0.55, 0.05, 2200.0, 5200.0, 0.004, 0.012)])
    c['weapon_drop'] = lambda: _mech(211, [('thud', 0.00, 0.9, 150.0, 70.0, 0.10, 0.030, 0.004),
                                           ('ring', 0.01, 0.28, (1500.0, 2400.0, 3600.0), 0.20, (0.040, 0.024, 0.014)),
                                           ('click', 0.055, 0.5, 1300.0, 3.0, 0.050, 0.010, 400.0)])
    c['pickup'] = lambda: _mech(210, [('ring', 0.00, 0.30, (1750.0, 2650.0, 3900.0), 0.18, (0.030, 0.020, 0.012)),
                                       ('slide', 0.01, 0.5, 0.10, 700.0, 2200.0, 0.012, 0.035),
                                       ('click', 0.09, 0.7, 1500.0, 2.4, 0.030, 0.007, 500.0),
                                       ('thud', 0.10, 0.45, 180.0, 90.0, 0.08, 0.020, 0.003)])
    c['pickup_ammo'] = lambda: _mech(211, [('grain', 0.00, 0.5, 0.18, 9, 5.0, 1800.0, 4200.0, 0.5),
                                            ('click', 0.10, 0.4, 1900.0, 2.6, 0.025, 0.005, 700.0)])
    c['grenade_bounce'] = lambda: _mech(212, [('thud', 0.00, 0.8, 220.0, 130.0, 0.10, 0.022, 0.0015),
                                               ('ring', 0.00, 0.22, (640.0, 1080.0, 1720.0), 0.14, (0.028, 0.018, 0.010)),
                                               ('click', 0.005, 0.3, 2000.0, 2.0, 0.020, 0.004, 900.0)])
    c['melee'] = lambda: _melee_swing(221)
    c['melee_hit'] = lambda: _melee_hit(222)
    c['flamer'] = lambda: _flamer(231)
    c['amb_flamer'] = lambda: _flamer_loop(232)
    # --- player / world
    c['land'] = lambda: _footstep(241, 'concrete')  # overwritten below by _land
    c['land_hard'] = lambda: _land(242, 1.0)
    c['jump'] = lambda: _jump(243)
    c['breath'] = lambda: _breath(244)
    c['breath_hard'] = lambda: _breath(245, heavy=True)
    c['hitmarker'] = lambda: _hitmarker(246)
    c['amb_wind'] = lambda: _amb_wind(251)
    c['amb_city'] = lambda: _amb_city(252)
    c['amb_forest'] = lambda: _amb_forest(253)
    c['amb_crickets'] = lambda: _amb_forest(254)
    c['amb_plane'] = lambda: _amb_forest(255)
    c['amb_desert'] = lambda: _amb_desert(256)
    c['body_fall'] = lambda: _mech(254, [('thud', 0.00, 0.9, 110.0, 55.0, 0.30, 0.060, 0.004),
                                          ('grain', 0.02, 0.4, 0.30, 12, 7.0, 500.0, 2200.0, 0.4),
                                          ('slide', 0.00, 0.4, 0.22, 400.0, 1400.0, 0.030, 0.080)])
    return c

def _rocket(seed):
    """Rocket launch: ignition pop + sustained whoosh + tail."""
    rnd = random.Random(seed)
    n = int(1.3 * SR)
    out = [0.0] * n
    _mix(out, _crack(rnd, 0.02, 700.0, 0.006), 0.9)
    _mix(out, _thump(150, 45, 0.45, 0.12, 0.004), 1.0)
    m = int(1.2 * SR)
    # whoosh: band noise with falling cutoff + amplitude swell
    w = _bp(_white(m, rnd), 2600.0, 0.6, 420.0)
    e = [0.0] * m
    for i in range(m):
        t = i / float(m)
        e[i] = (min(1.0, t * 22.0)) * math.exp(-t * 3.2)
    _mix(out, _saturate(_mul(w, e), 1.8), 0.85, 0.02)
    # exhaust hiss
    h = _mul(_hp(_white(m, rnd), 3200.0), [min(1.0, i / (0.02 * SR)) * math.exp(-i / (0.25 * SR)) for i in range(m)])
    _mix(out, h, 0.25, 0.01)
    # backblast crack + dusty tail
    _mix(out, _blast(rnd, 0.30, 1800.0, 220.0, 0.7, 0.070, 3.4), 0.75)
    m2 = int(1.1 * SR)
    tl = _mul(_lp(_pink(m2, rnd), 1100.0), _env(m2, 0.04, 0.30))
    _mix(out, tl, 0.45, int(0.05 * SR))
    out = _reverb(out, size=2.0, decay=0.76, wet=0.26, damp=2100.0)
    return _finalize(out, peak=0.90)

def _rocket_loop(seed):
    rnd = random.Random(seed)
    m = int(0.9 * SR)
    w = _bp(_white(m, rnd), 1800.0, 0.7, 600.0)
    e = [math.sin(math.pi * i / float(m)) ** 0.6 for i in range(m)]
    out = _mul(w, e)
    return _finalize(_fade_edges(out, SR, 0.05, 0.08), peak=0.5)

def _flashbang(seed):
    rnd = random.Random(seed)
    n = int(1.7 * SR)
    out = [0.0] * n
    _mix(out, _crack(rnd, 0.02, 900.0, 0.004), 1.5)
    _mix(out, _blast(rnd, 0.25, 3000.0, 400.0, 0.7, 0.06, 4.5), 1.0)
    _mix(out, _thump(110, 45, 0.5, 0.14, 0.002), 0.8)
    # ear ringing: a few detuned high tones beating against each other
    m = int(1.4 * SR)
    ring = [0.0] * m
    for f, g in ((3150.0, 1.0), (3195.0, 0.7), (6300.0, 0.25), (4720.0, 0.4)):
        _mix(ring, _mul(_sine(f, m), _env(m, 0.03, 0.55)), g)
    _mix(out, ring, 0.22, 0.02)
    out = _reverb(out, size=2.0, decay=0.76, wet=0.28, damp=2600.0)
    return _finalize(out, peak=0.95)

def _ricochet(seed):
    rnd = random.Random(seed)
    n = int(0.55 * SR)
    out = [0.0] * n
    # a whining tone sweeping down as the round tumbles away
    m = int(0.5 * SR)
    wh = _sine((3200.0, 900.0), m)
    wob = [_sine(38.0, m)[i] * 0.5 + 0.5 for i in range(m)]
    env = _env(m, 0.01, 0.14)
    _mix(out, [wh[i] * wob[i] * env[i] for i in range(m)], 0.55, 0.01)
    _mix(out, _crack(rnd, 0.008, 2800.0, 0.0015), 0.7)
    _mix(out, _ring((4100.0, 5600.0), 0.2, (0.04, 0.03)), 0.18, 0.02)
    out = _reverb(out, size=1.2, decay=0.6, wet=0.18, damp=3000.0)
    return _finalize(out, peak=0.6)

def _melee_swing(seed):
    rnd = random.Random(seed)
    n = int(0.34 * SR)
    out = [0.0] * n
    m = int(0.28 * SR)
    w = _bp(_white(m, rnd), 380.0, 0.8, 1800.0)
    e = [0.0] * m
    for i in range(m):
        t = i / float(m)
        e[i] = math.sin(math.pi * min(1.0, t * 2.6)) ** 1.4 * (1.0 - 0.4 * t)
    _mix(out, _mul(w, e), 1.0, 0.01)
    _mix(out, _thump(120, 70, 0.08, 0.022, 0.02), 0.2, 0.03)
    return _finalize(_fade_edges(out, SR, 0.004, 0.04), peak=0.55)

def _melee_hit(seed):
    rnd = random.Random(seed)
    n = int(0.4 * SR)
    out = [0.0] * n
    _mix(out, _thump(150, 62, 0.16, 0.040, 0.0012), 1.0)
    _mix(out, _mul(_bp(_white(int(0.10 * SR), rnd), 420.0, 1.2, 900.0), _env(int(0.10 * SR), 0.001, 0.018)), 0.75)
    _mix(out, _grains(rnd, int(0.20 * SR), 8, 6.0, 700.0, 2600.0, 0.35), 0.3, 0.01)
    out = _reverb(out, size=0.7, decay=0.4, wet=0.08, damp=2200.0)
    return _finalize(out, peak=0.8)

def _flamer(seed):
    rnd = random.Random(seed)
    n = int(0.7 * SR)
    out = [0.0] * n
    m = int(0.66 * SR)
    roar = _bp(_white(m, rnd), 900.0, 0.7, 260.0)
    e = [min(1.0, i / (0.015 * SR)) * (0.72 + 0.28 * math.sin(i * 0.0021)) * math.exp(-max(0, i - 0.35 * SR) / (0.28 * SR)) for i in range(m)]
    _mix(out, _saturate(_mul(roar, e), 2.2), 1.0, 0.0)
    _mix(out, _mul(_hp(_white(m, rnd), 4200.0), e), 0.22, 0.0)
    _mix(out, _thump(95, 60, 0.4, 0.12, 0.03), 0.5, 0.0)
    return _finalize(_fade_edges(out, SR, 0.004, 0.06), peak=0.8)

def _flamer_loop(seed):
    rnd = random.Random(seed)
    n = int(1.2 * SR)
    roar = _bp(_white(n, rnd), 760.0, 0.6, 340.0)
    e = [0.85 + 0.15 * math.sin(2 * math.pi * i / (0.6 * SR)) for i in range(n)]
    out = _saturate(_mul(roar, e), 2.0)
    _mix(out, _mul(_hp(_white(n, rnd), 3800.0), e), 0.18)
    return _finalize(_fade_edges(out, SR, 0.03, 0.03), peak=0.45)

def _land(seed, hard=1.0):
    rnd = random.Random(seed)
    n = int(0.45 * SR)
    out = [0.0] * n
    _mix(out, _thump(120, 48, 0.26, 0.060, 0.0015), 1.0 * hard)
    _mix(out, _mul(_bp(_white(int(0.12 * SR), rnd), 320.0, 1.0, 900.0), _env(int(0.12 * SR), 0.0015, 0.022)), 0.7)
    _mix(out, _grains(rnd, int(0.22 * SR), 9, 6.0, 1200.0, 3800.0, 0.3), 0.35, 0.01)
    _mix(out, _ring((1200.0, 1900.0), 0.12, (0.02, 0.012)), 0.12 * hard, 0.004)   # kit rattle
    out = _reverb(out, size=0.8, decay=0.45, wet=0.08, damp=2400.0)
    return _finalize(out, peak=0.72)

def _jump(seed):
    rnd = random.Random(seed)
    n = int(0.22 * SR)
    w = _bp(_white(n, rnd), 500.0, 0.8, 1500.0)
    e = _env(n, 0.02, 0.045)
    out = _mul(w, e)
    _mix(out, _thump(120, 70, 0.10, 0.025, 0.01), 0.35)
    return _finalize(_fade_edges(out, SR, 0.004, 0.03), peak=0.35)

def _breath(seed, heavy=False):
    rnd = random.Random(seed)
    dur = 0.55 if heavy else 0.45
    n = int(dur * SR)
    out = [0.0] * n
    m = n
    # inhale: formant-ish band noise rising, exhale: falling
    for (f0, f1, q, off, g, tau) in ((520.0, 900.0, 1.6, 0.0, 0.5, dur * 0.35),
                                     (950.0, 420.0, 1.4, dur * 0.45, 0.75 if heavy else 0.6, dur * 0.4)):
        mm = int((dur - off) * SR * 0.95)
        w = _bp(_white(mm, rnd), f0, q, f1)
        e = _env(mm, 0.05, tau)
        _mix(out, _mul(w, e), g * (1.0 if heavy else 0.6), int(off * SR))
    out = _lp(out, 3600.0)
    return _finalize(_fade_edges(out, SR, 0.01, 0.05), peak=0.42 if heavy else 0.3)

def _hitmarker(seed):
    rnd = random.Random(seed)
    n = int(0.12 * SR)
    out = [0.0] * n
    _mix(out, _click(rnd, 2800.0, 3.5, 0.03, 0.004, 900.0), 0.9)
    _mix(out, _ring((3200.0, 4600.0), 0.09, (0.012, 0.008)), 0.35, 0.001)
    return _finalize(out, peak=0.5)

def _amb_wind(seed):
    rnd = random.Random(seed)
    n = int(3.0 * SR)
    out = [0.0] * n
    # layered filtered noise with slow modulation: base wind + gusts + whistle
    w = _bp(_white(n, rnd), 320.0, 0.7, 900.0)
    mod = [0.55 + 0.25 * math.sin(2 * math.pi * i / (2.1 * SR)) + 0.2 * math.sin(2 * math.pi * i / (0.73 * SR) + 1.1) for i in range(n)]
    _mix(out, _mul(w, mod), 1.0)
    g = _bp(_white(n, rnd), 1400.0, 1.1, 2600.0)
    gm = [max(0.0, math.sin(2 * math.pi * i / (1.7 * SR) + 0.4)) ** 2 for i in range(n)]
    _mix(out, _mul(g, gm), 0.5)
    hi = _hp(_white(n, rnd), 2800.0)
    hm = [0.3 + 0.2 * math.sin(2 * math.pi * i / (0.41 * SR)) for i in range(n)]
    _mix(out, _mul(_lp(hi, 6500.0), hm), 0.22)
    low = _lp(_pink(n, rnd), 200.0)
    _mix(out, low, 0.45)
    return _finalize(_fade_edges(out, SR, 0.25, 0.25), peak=0.4)

def _amb_city(seed):
    rnd = random.Random(seed)
    n = int(3.0 * SR)
    out = [0.0] * n
    hum = _mul(_lp(_pink(n, rnd), 260.0), [0.8 + 0.2 * math.sin(2 * math.pi * i / (3.0 * SR)) for i in range(n)])
    _mix(out, hum, 0.55)
    # distant traffic wash
    tr = _bp(_white(n, rnd), 700.0, 0.6, 380.0)
    mod = [0.4 + 0.3 * math.sin(2 * math.pi * i / (1.3 * SR)) + 0.3 * math.sin(2 * math.pi * i / (2.4 * SR) + 2.0) for i in range(n)]
    _mix(out, _mul(tr, mod), 0.75)
    # a little air / hiss on top so the bed reads as an outdoor city, not a sub rumble
    _mix(out, _mul(_lp(_white(n, rnd), 5000.0), [0.5 + 0.2 * math.sin(2 * math.pi * i / (0.9 * SR)) for i in range(n)]), 0.3)
    # occasional far siren-ish tone bursts
    for k in range(2):
        m = int(0.5 * SR)
        s = _sine((620.0 + 60 * k, 780.0 + 60 * k), m)
        e = _env(m, 0.06, 0.22)
        _mix(out, _mul(s, e), 0.05, int((0.4 + k * 1.1) * SR))
    return _finalize(_fade_edges(out, SR, 0.25, 0.25), peak=0.35)

def _amb_forest(seed):
    rnd = random.Random(seed)
    n = int(3.0 * SR)
    out = [0.0] * n
    leaves = _bp(_white(n, rnd), 1600.0, 0.8, 3400.0)
    mod = [0.35 + 0.3 * math.sin(2 * math.pi * i / (1.9 * SR)) + 0.25 * math.sin(2 * math.pi * i / (0.61 * SR) + 0.7) for i in range(n)]
    _mix(out, _mul(leaves, mod), 0.8)
    _mix(out, _mul(_hp(_white(n, rnd), 4200.0), mod), 0.18)
    _mix(out, _lp(_pink(n, rnd), 240.0), 0.35)
    # bird chirps: fast FM sweeps scattered through the loop
    for k in range(7):
        m = int(0.09 * SR)
        f0 = rnd.uniform(2200.0, 3600.0)
        s = _sine((f0, f0 * rnd.uniform(0.7, 1.5)), m)
        e = _env(m, 0.004, 0.02)
        _mix(out, _mul(s, e), rnd.uniform(0.05, 0.12), int(rnd.uniform(0.2, 2.7) * SR))
    return _finalize(_fade_edges(out, SR, 0.25, 0.25), peak=0.35)

def _amb_desert(seed):
    """Hot desert town bed: dry breeze, a long dusty gust, thin far-off murmur."""
    rnd = random.Random(seed)
    n = int(3.0 * SR)
    out = [0.0] * n
    # dry low wind
    w = _bp(_white(n, rnd), 260.0, 0.65, 760.0)
    mod = [0.50 + 0.28 * math.sin(2 * math.pi * i / (2.6 * SR)) + 0.18 * math.sin(2 * math.pi * i / (0.83 * SR) + 0.9) for i in range(n)]
    _mix(out, _mul(w, mod), 0.85)
    # dusty gust: a band-limited swell sweeping through the loop
    g = _bp(_white(n, rnd), 1200.0, 1.3, 2100.0)
    gm = [max(0.0, math.sin(2 * math.pi * (i / (3.0 * SR)) - 0.4)) ** 3 for i in range(n)]
    _mix(out, _mul(g, gm), 0.42)
    # thin high air
    _mix(out, _mul(_lp(_hp(_white(n, rnd), 2600.0), 6000.0), [0.25 + 0.12 * math.sin(2 * math.pi * i / (0.61 * SR)) for i in range(n)]), 0.20)
    # distant town murmur: low, slow, almost no rhythm (no traffic wash like the city bed)
    _mix(out, _lp(_pink(n, rnd), 180.0), 0.30)
    # two far calls (goat/bird-ish chirps) so the bed is not purely noise
    for k in range(2):
        m = int(0.11 * SR)
        f0 = rnd.uniform(900.0, 1500.0)
        s = _sine((f0, f0 * rnd.uniform(0.75, 1.25)), m)
        e = _env(m, 0.01, 0.03)
        _mix(out, _mul(s, e), 0.05, int(rnd.uniform(0.3, 2.4) * SR))
    return _finalize(_fade_edges(out, SR, 0.30, 0.30), peak=0.34)

_CATALOG_CACHE = {}

def synth_sound(kind, seed=1):
    """Legacy entry point: builds the named sound from the multi-stage catalogue."""
    _finalize_dummy = None
    cat = _catalog()
    legacy = {
        'gunshot': 'rifle_556', 'suppressed': 'suppressed', 'explosion': 'explosion_frag',
        'flashbang': 'flashbang', 'pickup': 'pickup', 'melee': 'melee', 'flamer': 'flamer',
    }
    name = legacy.get(kind, kind)
    if name in cat:
        return make_ews(cat[name]())
    rnd = random.Random(seed)
    n = int(0.1 * SR)
    return make_ews(_finalize([rnd.uniform(-1, 1) * math.exp(-i / (n * 0.03)) for i in range(n)], peak=0.5))

def sound_catalog_names():
    return sorted(_catalog().keys())

# ------------------------------------------------------------------ .emd
def make_emd(submeshes, rig=None):
    """submeshes: list of (verts, texName) or (verts, texName, boneIdx) where
    verts = [v0,v1,...], v=(p,n,uv,c), boneIdx = per-vertex bone index (or None).
    `rig` (optional): dict(bones=[(name, parent, restPos, restRot)], anims=[dict(name, dur,
    loop, tracks=[(bone, [(t, pos, rot), ...])])]) - written as the v2 "BONE"/"ANIM" blocks
    read by src/core/model.cpp."""
    out = bytearray(b'ENCEMD1')
    out += struct.pack('<I', len(submeshes))
    # Deduplicate identical vertices within a submesh and write a real index buffer: the
    # part library emits flat triangles, so shared vertices between adjacent faces (and
    # between coplanar box faces of the same part) cut the file roughly in half.
    dedup = []
    for sm in submeshes:
        verts, tex = sm[0], sm[1]
        bones = sm[2] if len(sm) > 2 and sm[2] is not None else None
        key = {}
        uniq = []
        ubon = []
        idx = []
        for k, (p, n, uv, c) in enumerate(verts):
            b = bones[k] if bones is not None else 0
            kk = (round(p[0], 5), round(p[1], 5), round(p[2], 5),
                  round(n[0], 3), round(n[1], 3), round(n[2], 3),
                  round(uv[0], 4), round(uv[1], 4), b)
            j = key.get(kk)
            if j is None:
                j = len(uniq)
                key[kk] = j
                uniq.append((p, n, uv, c))
                ubon.append(b)
            idx.append(j)
        # dedupe only when it actually shrinks the vertex block (39 B/vert vs 4 B/index)
        if len(uniq) < len(verts) and (len(verts) - len(uniq)) * 11 > len(verts) - len(uniq) + 8:
            dedup.append((uniq, tex, idx, ubon))
        else:
            dedup.append((verts, tex, None, bones))
    for verts, tex, idx, bones in dedup:
        texb = tex.encode()
        out += struct.pack('<III', len(verts), len(idx) if idx is not None else len(verts), len(texb))
        out += texb
        for p, n, uv, c in verts:
            out += struct.pack('<11f', p[0],p[1],p[2], n[0],n[1],n[2], uv[0],uv[1], c[0],c[1],c[2])
        for i in (idx if idx is not None else range(len(verts))):
            out += struct.pack('<I', i)
    if rig:
        bones = rig.get('bones') or []
        out += b'BONE' + struct.pack('<I', len(bones))
        for name, parent, restp, restr in bones:
            nb = name.encode()
            out += struct.pack('<I', len(nb)) + nb
            out += struct.pack('<i', parent)
            out += struct.pack('<7f', restp[0], restp[1], restp[2],
                               restr[0], restr[1], restr[2], restr[3])
        # version-2 skinning block: every submesh carries a per-vertex uint16 bone index
        # table (0 = unskinned / no skinning block present in the file).
        if rig.get('skin'):
            out += b'SKIN' + struct.pack('<I', len(submeshes))
            for si in range(len(submeshes)):
                # bone index per WRITTEN vertex (deduped layout carries its own bone table)
                dverts, _dtex, _didx, dbon = dedup[si]
                out += struct.pack('<I', len(dverts))
                for i in range(len(dverts)):
                    out += struct.pack('<H', 0 if not dbon else int(dbon[i]))
        anims = rig.get('anims') or []
        out += b'ANIM' + struct.pack('<I', len(anims))
        for an in anims:
            nm = an['name'].encode()
            out += struct.pack('<I', len(nm)) + nm
            out += struct.pack('<f', float(an.get('dur', 0.0)))
            out += struct.pack('<i', 1 if an.get('loop') else 0)
            tracks = an.get('tracks') or []
            out += struct.pack('<I', len(tracks))
            for bone, keys in tracks:
                out += struct.pack('<iI', int(bone), len(keys))
                for t, pos, rot in keys:
                    out += struct.pack('<8f', float(t), pos[0], pos[1], pos[2],
                                       rot[0], rot[1], rot[2], rot[3])
    return bytes(out)

def box_tris(center, size, color=(1,1,1), uvscale=1.0):
    cx,cy,cz = center; hx,hy,hz = [s*0.5 for s in size]
    faces = [
        ((0,0,-1), [(-hx,-hy,-hz),(hx,-hy,-hz),(hx,hy,-hz),(-hx,hy,-hz)], (size[0],size[1])),
        ((0,0, 1), [(-hx,-hy, hz),(hx,-hy, hz),(hx,hy, hz),(-hx,hy, hz)], (size[0],size[1])),
        ((0,-1,0), [(-hx,-hy,-hz),(hx,-hy,-hz),(hx,-hy,hz),(-hx,-hy,hz)], (size[0],size[2])),
        ((0, 1,0), [(-hx, hy,-hz),(hx, hy,-hz),(hx, hy,hz),(-hx, hy,hz)], (size[0],size[2])),
        ((-1,0,0), [(-hx,-hy,-hz),(-hx, hy,-hz),(-hx, hy,hz),(-hx,-hy,hz)], (size[2],size[1])),
        (( 1,0,0), [( hx,-hy,-hz),( hx, hy,-hz),( hx, hy,hz),( hx,-hy,hz)], (size[2],size[1])),
    ]
    tris = []
    for n, corners, uvdim in faces:
        pts = [(cx+p[0], cy+p[1], cz+p[2]) for p in corners]
        uvs = [(0,0),(uvdim[0]*uvscale,0),(uvdim[0]*uvscale,uvdim[1]*uvscale),(0,uvdim[1]*uvscale)]
        ids = [0,1,2, 0,2,3]
        for i in ids:
            tris.append((pts[i], n, uvs[i], color))
    return tris

def weapon_model(cls):
    """Weapon view model: receiver, handguard, barrel, sights rail, stock, grip and
    magazine built from chamfered boxes and cylinders, split across two submeshes
    (polymer body + steel parts) so the gun reads as a proper firearm, not a wedge."""
    # Vertex colours multiply the view-model tint (Player::renderViewModel draws the gun
    # at 1.42..1.48), so steel sits bright, polymer mid and hardware near-black.
    steel = (0.74, 0.78, 0.82)
    dark = (0.26, 0.27, 0.30)
    poly = (0.42, 0.43, 0.45)
    wood = (0.80, 0.56, 0.34)
    body = []      # 'tex/metal.etx' (steel + polymer tones via per-vertex colour)
    parts = []     # 'tex/metal_dark.etx' (small hardware)
    def add(c, s_, color=steel, bevel=0.012, taper=0.0, lst=None):
        (lst if lst is not None else body).extend(mg.bevel_box(c, s_, bevel, color, 2.2, taper))
    def rod(p0, p1, r0, r1=None, color=dark, segs=10, lst=None):
        (lst if lst is not None else parts).extend(mg.cyl(p0, p1, r0, r1 if r1 is not None else r0, segs, color, 2.2))

    if cls == 'pistol':
        add((0, 0.01, 0), (0.048, 0.062, 0.24), steel, 0.008)             # slide
        add((0, -0.002, 0.0), (0.044, 0.030, 0.23), dark, 0.006)          # frame
        add((0, -0.06, 0.075), (0.040, 0.115, 0.055), poly, 0.008, taper=0.10)  # grip
        rod((0, 0.006, -0.12), (0, 0.006, -0.185), 0.011, 0.010, dark)    # barrel tip
        add((0, 0.046, 0.10), (0.020, 0.014, 0.05), dark, 0.004)          # rear sight
        add((0, 0.046, -0.105), (0.012, 0.016, 0.014), dark, 0.003)       # front post
        add((0, -0.045, -0.075), (0.03, 0.05, 0.06), dark, 0.006)         # trigger guard block
    elif cls == 'machine_pistol':
        add((0, 0.01, 0), (0.050, 0.064, 0.30), steel, 0.008)
        add((0, -0.004, 0.0), (0.046, 0.034, 0.29), dark, 0.006)
        add((0, -0.065, 0.10), (0.040, 0.125, 0.055), poly, 0.008, taper=0.10)
        add((0, -0.085, 0.005), (0.030, 0.13, 0.05), dark, 0.006)         # extended mag
        rod((0, 0.006, -0.15), (0, 0.006, -0.24), 0.011, 0.010, dark)
        add((0, 0.048, 0.12), (0.020, 0.014, 0.05), dark, 0.004)
        add((0, 0.048, -0.14), (0.012, 0.016, 0.014), dark, 0.003)
    elif cls == 'pdw':
        add((0, 0.012, -0.02), (0.052, 0.072, 0.34), steel, 0.008)
        add((0, -0.004, 0.02), (0.048, 0.030, 0.30), dark, 0.006)
        add((0, -0.07, 0.10), (0.040, 0.12, 0.055), poly, 0.008, taper=0.10)
        add((0, -0.075, -0.045), (0.036, 0.15, 0.06), dark, 0.006)        # mag
        add((0, 0.060, 0.02), (0.030, 0.030, 0.20), dark, 0.006)          # top rail
        rod((0, 0.012, -0.19), (0, 0.012, -0.33), 0.013, 0.011, dark)     # barrel
        add((0, 0.012, -0.20), (0.046, 0.050, 0.16), poly, 0.008)         # foregrip housing
        add((0, 0.058, 0.14), (0.024, 0.016, 0.06), dark, 0.004)          # rear sight
        add((0, 0.058, -0.26), (0.014, 0.018, 0.014), dark, 0.003)        # front post
        add((0, -0.02, 0.22), (0.040, 0.085, 0.10), poly, 0.008, taper=0.12)  # stock
    elif cls == 'assault_rifle':
        add((0, 0.010, 0.0), (0.052, 0.076, 0.44), steel, 0.010)          # receiver
        add((0, -0.006, -0.02), (0.048, 0.034, 0.42), dark, 0.007)        # lower
        add((0, 0.046, 0.0), (0.030, 0.022, 0.36), dark, 0.005)           # top rail
        add((0, 0.012, -0.36), (0.044, 0.058, 0.26), poly, 0.010, taper=0.06)  # handguard
        for k in range(5):                                                # rail slots
            add((0, 0.042, -0.28 - k * 0.04), (0.032, 0.010, 0.02), dark, 0.003)
        rod((0, 0.012, -0.49), (0, 0.012, -0.66), 0.012, 0.010, dark)     # barrel
        rod((0, 0.012, -0.60), (0, 0.012, -0.70), 0.019, 0.019, dark, 10) # muzzle brake
        add((0, -0.078, 0.10), (0.042, 0.14, 0.06), poly, 0.008, taper=0.22)   # pistol grip
        add((0, -0.085, -0.03), (0.040, 0.17, 0.07), dark, 0.008)         # magazine
        add((0, -0.002, 0.30), (0.042, 0.10, 0.22), poly, 0.010, taper=0.10)   # stock body
        add((0, 0.042, 0.40), (0.030, 0.030, 0.06), dark, 0.005)          # cheek riser
        add((0, 0.010, 0.435), (0.046, 0.12, 0.025), dark, 0.005)         # butt plate
        add((0, 0.060, -0.60), (0.012, 0.022, 0.014), dark, 0.003)        # front post
        add((0, 0.060, 0.16), (0.028, 0.018, 0.05), dark, 0.004)          # rear sight block
    elif cls == 'shotgun':
        add((0, 0.014, 0.0), (0.050, 0.070, 0.34), steel, 0.010)
        add((0, 0.040, -0.08), (0.030, 0.024, 0.20), dark, 0.006)
        rod((0, 0.026, -0.18), (0, 0.026, -0.66), 0.015, 0.015, dark, 10)   # barrel (upper)
        rod((0, -0.004, -0.18), (0, -0.004, -0.54), 0.014, 0.014, dark, 10) # tube magazine
        add((0, 0.004, -0.34), (0.046, 0.052, 0.22), wood, 0.010, taper=0.04)  # pump fore-end
        add((0, -0.070, 0.10), (0.040, 0.11, 0.06), wood, 0.008, taper=0.2)
        add((0, -0.002, 0.28), (0.044, 0.10, 0.24), wood, 0.012, taper=0.14)   # stock
        add((0, 0.012, 0.405), (0.048, 0.12, 0.022), dark, 0.005)
        add((0, 0.050, -0.61), (0.014, 0.014, 0.014), dark, 0.003)        # bead
    elif cls == 'sniper':
        add((0, 0.010, 0.0), (0.052, 0.074, 0.50), steel, 0.010)
        add((0, 0.048, -0.02), (0.030, 0.024, 0.42), dark, 0.006)
        add((0, 0.012, -0.40), (0.040, 0.050, 0.26), poly, 0.010, taper=0.05)
        rod((0, 0.014, -0.54), (0, 0.014, -0.86), 0.013, 0.010, dark, 10)   # long barrel
        rod((0, 0.014, -0.82), (0, 0.014, -0.90), 0.020, 0.020, dark, 10)   # brake
        add((0, -0.078, 0.12), (0.040, 0.13, 0.06), poly, 0.008, taper=0.2)
        add((0, -0.080, -0.02), (0.036, 0.14, 0.07), dark, 0.008)          # mag
        add((0, -0.004, 0.32), (0.044, 0.10, 0.26), poly, 0.012, taper=0.14)   # stock
        add((0, 0.046, 0.42), (0.030, 0.036, 0.09), dark, 0.006)           # cheek pad
        add((0, 0.010, 0.455), (0.048, 0.13, 0.022), dark, 0.005)
        # scope body (so the gun reads as a scoped rifle even without an optic attached)
        rod((0, 0.104, -0.10), (0, 0.104, 0.26), 0.026, 0.026, dark, 12)
        rod((0, 0.104, -0.20), (0, 0.104, -0.10), 0.032, 0.026, dark, 12)
        rod((0, 0.104, 0.26), (0, 0.104, 0.34), 0.030, 0.030, dark, 12)
        add((0, 0.078, -0.04), (0.022, 0.030, 0.05), dark, 0.004)          # ring mounts
        add((0, 0.078, 0.16), (0.022, 0.030, 0.05), dark, 0.004)
    elif cls == 'lmg':
        add((0, 0.014, 0.0), (0.070, 0.090, 0.54), steel, 0.012)
        add((0, 0.050, 0.0), (0.034, 0.024, 0.46), dark, 0.006)            # feed cover rail
        add((0, 0.012, -0.44), (0.054, 0.064, 0.28), poly, 0.010)          # heavy handguard
        rod((0, 0.014, -0.58), (0, 0.014, -0.84), 0.016, 0.013, dark, 12)   # barrel
        rod((0, 0.014, -0.78), (0, 0.014, -0.90), 0.022, 0.022, dark, 12)   # flash hider
        add((0, -0.085, 0.10), (0.042, 0.13, 0.06), poly, 0.008, taper=0.2)
        add((-0.052, -0.030, -0.05), (0.06, 0.20, 0.12), dark, 0.010)      # ammo box (left)
        add((0, -0.090, -0.08), (0.05, 0.10, 0.10), dark, 0.008)
        add((0, -0.002, 0.34), (0.050, 0.11, 0.26), poly, 0.012, taper=0.14)   # stock
        add((0, 0.048, 0.44), (0.032, 0.034, 0.08), dark, 0.006)
        add((0, 0.010, 0.475), (0.052, 0.14, 0.022), dark, 0.005)
        # bipod folded under the handguard
        for sd in (-1, 1):
            rod((sd * 0.030, -0.030, -0.52), (sd * 0.040, -0.030, -0.34), 0.007, 0.007, dark, 6)
        add((0, 0.070, -0.66), (0.012, 0.024, 0.014), dark, 0.003)
        add((0, 0.070, 0.18), (0.030, 0.020, 0.06), dark, 0.004)
    elif cls == 'launcher':
        add((0, 0.014, 0.0), (0.120, 0.120, 0.70), (0.28, 0.33, 0.24), 0.026)       # launch tube
        add((0, 0.014, -0.44), (0.140, 0.140, 0.14), dark, 0.024)                   # muzzle ring
        add((0, 0.014, 0.40), (0.140, 0.140, 0.12), dark, 0.024)                    # exhaust ring
        add((0, 0.084, 0.0), (0.030, 0.024, 0.34), dark, 0.006)                     # top rail
        add((0, -0.070, 0.14), (0.044, 0.13, 0.06), poly, 0.008, taper=0.2)         # pistol grip
        add((0, -0.066, -0.16), (0.044, 0.12, 0.06), poly, 0.008, taper=0.2)        # fore grip
        add((0, 0.096, -0.18), (0.020, 0.026, 0.06), dark, 0.004)                   # front sight
        add((0, 0.096, 0.16), (0.024, 0.024, 0.05), dark, 0.004)                    # rear sight
        add((0, -0.004, 0.36), (0.060, 0.10, 0.12), dark, 0.010)                    # butt pad
    return make_emd([(body, 'tex/metal.etx'), (parts, 'tex/metal.etx')])

WEAPON_ROWS = [
        # 12 pistols
        ('MK-9 Sidewinder','pistol',9,420,3.8,12,0.009,0.002,0.018,480,False),
        ('Kestrel .45','pistol',11.4,260,5.4,8,0.011,0.003,0.022,430,False),
        ('Viper-11','pistol',9,380,4.0,15,0.010,0.002,0.019,460,False),
        ('Kobra 9','pistol',9,360,4.1,17,0.009,0.002,0.017,450,False),
        ('Falcon 1911','pistol',11.4,280,5.2,7,0.010,0.003,0.024,420,False),
        ('Lynx .357','pistol',9.1,440,6.5,6,0.012,0.002,0.032,400,False),
        ('Mantis-7','pistol',7.65,340,3.2,13,0.008,0.002,0.015,470,False),
        ('Wraith 9','pistol',9,400,3.9,16,0.009,0.002,0.018,480,False),
        ('Scorpion-X','pistol',10,350,4.5,11,0.011,0.003,0.020,440,False),
        ('Raven .40','pistol',10.2,300,4.8,10,0.010,0.003,0.021,430,False),
        ('Nemesis-5','pistol',5.7,520,2.1,20,0.007,0.0015,0.013,550,False),
        ('Apex .50','pistol',12.7,250,8.0,7,0.013,0.003,0.035,380,False),
        # 8 machine pistols
        ('FJ P96','machine_pistol',5.7,700,2.3,50,0.011,0.003,0.022,1000,True),
        ('Skorpion-82','machine_pistol',7.65,550,3.0,20,0.013,0.004,0.025,850,True),
        ('MP-9K','machine_pistol',9,600,3.6,30,0.014,0.004,0.026,900,True),
        ('Viper SM','machine_pistol',9,650,3.4,25,0.013,0.004,0.024,920,True),
        ('Vektor-45','machine_pistol',11.4,500,4.7,19,0.015,0.004,0.027,780,True),
        ('Raptor-2','machine_pistol',9,720,3.2,32,0.012,0.0035,0.023,950,True),
        ('Kriss-V','machine_pistol',11.4,640,4.3,28,0.014,0.004,0.025,860,True),
        ('Husk-30','machine_pistol',10,680,3.5,30,0.013,0.0035,0.023,900,True),
        # 10 PDW
        ('PDR-9','pdw',9,650,3.5,30,0.011,0.003,0.020,950,True),
        ('MP7-V2','pdw',4.6,750,2.0,40,0.009,0.0025,0.016,1050,True),
        ('VMF-45','pdw',11.4,550,4.6,25,0.012,0.003,0.021,880,True),
        ('Vechtor-9','pdw',9,900,3.3,30,0.011,0.003,0.018,980,True),
        ('AUG-PD','pdw',5.56,720,3.0,30,0.009,0.0025,0.017,1000,True),
        ('Kompakt-5','pdw',9,700,3.5,30,0.012,0.003,0.020,940,True),
        ('ERO-9','pdw',9,800,3.2,35,0.010,0.0025,0.018,970,True),
        ('Tavr-PD','pdw',5.56,780,2.9,30,0.010,0.0025,0.017,1010,True),
        ('Rugged-9','pdw',9,680,3.6,32,0.011,0.003,0.019,930,True),
        ('PDW-2082','pdw',6.8,820,2.6,36,0.009,0.0022,0.016,1060,True),
        # 14 assault rifles
        ('AK-M82','assault_rifle',5.45,850,3.6,30,0.008,0.002,0.023,720,True),
        ('M4-V3','assault_rifle',5.56,900,4.0,30,0.0065,0.0018,0.018,780,True),
        ('SCAR-K','assault_rifle',7.62,780,5.2,20,0.0075,0.002,0.022,700,True),
        ('FN FL-82','assault_rifle',7.62,820,5.0,20,0.008,0.002,0.024,690,True),
        ('HK G36V','assault_rifle',5.56,920,3.8,30,0.0065,0.0018,0.017,790,True),
        ('Tavr-21','assault_rifle',5.56,880,4.0,30,0.007,0.002,0.019,760,True),
        ('AUG-A3','assault_rifle',5.56,900,3.9,30,0.0068,0.0018,0.018,780,True),
        ('Styr ACR','assault_rifle',5.56,910,3.7,30,0.0065,0.0018,0.017,790,True),
        ('AR-17','assault_rifle',5.56,880,4.0,30,0.007,0.002,0.018,770,True),
        ('Typ-95','assault_rifle',5.8,930,3.9,30,0.0068,0.0018,0.018,800,True),
        ('Galil-V','assault_rifle',5.56,890,4.1,35,0.0072,0.002,0.020,760,True),
        ('Brt ARX-160','assault_rifle',5.56,900,3.8,30,0.0066,0.0018,0.018,780,True),
        ('CZ-815','assault_rifle',5.56,860,4.0,30,0.007,0.002,0.019,770,True),
        ('QBZ-83','assault_rifle',5.8,900,3.8,30,0.0068,0.0018,0.018,790,True),
        # 8 shotguns
        ('M870-B','shotgun',12,400,9.0,8,0.032,0.022,0.055,320,False),
        ('AA-12V','shotgun',12,380,8.0,20,0.035,0.024,0.052,300,True),
        ('SPAS-17','shotgun',12,390,8.5,8,0.032,0.022,0.052,320,False),
        ('Bnli M4','shotgun',12,410,8.8,7,0.030,0.020,0.050,330,False),
        ('Siga-12','shotgun',12,400,8.2,10,0.034,0.022,0.053,310,True),
        ('KS-23M','shotgun',23,330,18.0,4,0.045,0.030,0.075,260,False),
        ('Msy 500','shotgun',12,390,8.5,6,0.032,0.022,0.052,320,False),
        ('USAS-12X','shotgun',12,370,8.4,12,0.036,0.024,0.055,300,True),
        # 8 sniper rifles
        ('M24-V2','sniper',7.62,850,9.5,5,0.006,0.0004,0.045,650,False),
        ('Brtt M82X','sniper',12.7,950,42.0,10,0.005,0.0003,0.080,500,False),
        ('Chy M200','sniper',10.4,980,32.0,7,0.0045,0.0003,0.070,550,False),
        ('M110-SV','sniper',7.62,860,9.8,10,0.0055,0.0004,0.040,680,True),
        ('SVDM-82','sniper',7.62,830,9.2,10,0.006,0.0005,0.042,640,True),
        ('AWM-V','sniper',8.6,920,15.0,5,0.005,0.0003,0.060,600,False),
        ('PSG-82','sniper',7.62,880,9.6,5,0.0055,0.0004,0.038,680,False),
        ('L96-V1','sniper',7.62,900,10.0,5,0.005,0.0003,0.042,660,False),
        # 8 LMG
        ('M249-SV','lmg',5.56,920,4.1,100,0.009,0.0025,0.026,750,True),
        ('PKM-82','lmg',7.62,820,5.5,100,0.010,0.0028,0.030,700,True),
        ('M60-V4','lmg',7.62,810,5.8,100,0.011,0.003,0.032,690,True),
        ('MG-42V','lmg',7.62,900,5.2,100,0.010,0.0028,0.028,730,True),
        ('RPD-74','lmg',5.45,850,3.9,100,0.009,0.0025,0.025,760,True),
        ('Ngev-7','lmg',5.56,900,4.0,120,0.010,0.0028,0.027,750,True),
        ('L86-V2','lmg',5.56,900,4.0,30,0.008,0.002,0.023,770,True),
        ('Ameli-9','lmg',5.56,850,4.1,100,0.010,0.0028,0.027,740,True),
        # 8 launchers
        ('RPG-8V','launcher',40,120,0,1,0.004,0.001,0.010,0,False,True,4.5),
        ('AT5-CS','launcher',84,220,0,1,0.003,0.001,0.010,0,False,True,5.0),
        ('M203-40','launcher',40,95,0,1,0.004,0.001,0.010,0,False,True,4.0),
        ('M136-V','launcher',84,210,0,1,0.003,0.001,0.010,0,False,True,5.0),
        ('Javelin-J2','launcher',127,180,0,1,0.003,0.001,0.012,0,False,True,6.0),
        ('CG-84V','launcher',84,240,0,1,0.003,0.001,0.010,0,False,True,5.5),
        ('SPG-9M','launcher',73,250,0,1,0.003,0.001,0.012,0,False,True,5.0),
        ('XM-25V','launcher',25,180,0,6,0.004,0.001,0.012,0,False,True,3.5),
]

def crate_model():
    """Wooden supply crate: planked body, steel corner straps, a lid seam and stencil."""
    tris = mg.bevel_box((0, 0, 0), (1.0, 1.0, 1.0), 0.035, (0.92, 0.88, 0.80), 1.0)
    tris += mg.bevel_box((0, 0.46, 0), (1.02, 0.10, 1.02), 0.02, (0.80, 0.78, 0.70), 1.0)   # lid rim
    for sx in (-1, 1):
        for sz in (-1, 1):
            tris += mg.bevel_box((sx * 0.42, 0, sz * 0.42), (0.10, 1.0, 0.10), 0.015, (0.42, 0.44, 0.46), 1.0)
    return make_emd([(tris, 'tex/crate.etx')])

def barrel_model():
    """Steel drum: cylinder body with two rolling hoops, lid rim and bung."""
    tris = []
    tris += mg.cyl((0, -0.5, 0), (0, 0.5, 0), 0.305, 0.305, 16, (0.86, 0.86, 0.86), 1.0, caps=False)
    for y in (-0.200, 0.200):
        tris += mg.cyl((0, y - 0.030, 0), (0, y + 0.030, 0), 0.322, 0.322, 16, (0.92, 0.92, 0.92), 1.0, caps=False)
    tris += mg.cyl((0, 0.5, 0), (0, 0.535, 0), 0.31, 0.31, 16, (0.80, 0.80, 0.80), 1.0, caps=True)
    tris += mg.cyl((0, 0.535, 0), (0, 0.56, 0), 0.07, 0.07, 8, (0.55, 0.55, 0.55), 1.0, caps=True)
    tris += mg.cyl((0, -0.5, 0), (0, -0.455, 0), 0.31, 0.31, 16, (0.70, 0.70, 0.70), 1.0, caps=True)
    return make_emd([(tris, 'tex/metal.etx')])

def soldier_model():
    """Soldier silhouette: helmet, torso with plate carrier, limbs, boots, rifle block."""
    tris = []
    tris += mg.sphere((0, 1.66, 0), (0.15, 0.16, 0.15), 5, 10, (0.42, 0.44, 0.34))        # helmet
    tris += mg.sphere((0, 1.55, 0.01), (0.085, 0.10, 0.09), 4, 8, (0.55, 0.47, 0.40))   # face
    tris += mg.bevel_box((0, 1.22, 0), (0.44, 0.56, 0.26), 0.05, (0.36, 0.40, 0.30))   # torso
    tris += mg.bevel_box((0, 1.26, -0.145), (0.32, 0.36, 0.08), 0.03, (0.22, 0.25, 0.19))  # plate carrier
    tris += mg.bevel_box((-0.30, 1.22, 0), (0.13, 0.50, 0.16), 0.04, (0.34, 0.38, 0.28))  # arms
    tris += mg.bevel_box((0.30, 1.22, 0), (0.13, 0.50, 0.16), 0.04, (0.34, 0.38, 0.28))
    tris += mg.cyl((-0.12, 0.94, 0), (-0.11, 0.10, 0), 0.085, 0.075, 8, (0.30, 0.33, 0.25))   # legs
    tris += mg.cyl((0.12, 0.94, 0), (0.11, 0.10, 0), 0.085, 0.075, 8, (0.30, 0.33, 0.25))
    tris += mg.bevel_box((-0.11, 0.045, 0.03), (0.12, 0.09, 0.24), 0.02, (0.12, 0.12, 0.12))   # boots
    tris += mg.bevel_box((0.11, 0.045, 0.03), (0.12, 0.09, 0.24), 0.02, (0.12, 0.12, 0.12))
    tris += mg.bevel_box((0.20, 1.20, -0.26), (0.06, 0.10, 0.62), 0.015, (0.20, 0.21, 0.23))   # rifle
    return make_emd([(tris, 'tex/metal.etx')])

# ------------------------------------------------------------------ arab town kit (models)
def palm_model(seed=1, height=7.2, lean=0.10):
    """Date palm: banded curved trunk, a crown of alpha frond cards and a fruit cluster."""
    rn = random.Random(seed)
    trunk = []      # tex/palm_trunk.etx
    fronds = []     # tex/foliage_palm.etx (alpha cards)
    heart = []      # tex/foliage_palm.etx + solid shading (opaque core so the crown is dense)
    segs = 7
    px, pz = 0.0, 0.0
    # the trunk leans along +X so a row of palms does not look stamped
    dirx, dirz = math.cos(rn.uniform(0, 0.9)), math.sin(rn.uniform(0, 0.9)) * 0.4
    pts = []
    for i in range(segs + 1):
        t = i / float(segs)
        y = height * t
        bend = lean * height * (t ** 1.7)
        pts.append((px + dirx * bend, y, pz + dirz * bend))
    for i in range(segs):
        r0 = 0.30 - 0.15 * (i / float(segs))
        r1 = 0.30 - 0.15 * ((i + 1) / float(segs))
        trunk += mg.cyl(pts[i], pts[i + 1], r0, r1, 9, (1, 1, 1), 1.0, caps=(i == segs - 1))
    # root flare
    trunk += mg.cyl((pts[0][0], 0.0, pts[0][2]), (pts[0][0], 0.55, pts[0][2]), 0.44, 0.30, 9, (1, 1, 1), 1.0, caps=False)
    top = pts[-1]
    # crown: 9 fronds around the tip, each a card pitched out and drooping
    nfr = 9
    for k in range(nfr):
        a = k / float(nfr) * math.tau + rn.uniform(-0.18, 0.18)
        pitch = rn.uniform(0.55, 1.15)        # 0 = vertical card, higher = flatter
        fl = rn.uniform(2.3, 3.0)
        fh = rn.uniform(2.5, 3.3)
        cx = top[0] + math.cos(a) * fl * 0.42
        cy = top[1] + 0.30 + rn.uniform(-0.1, 0.5)
        cz = top[2] + math.sin(a) * fl * 0.42
        # a card is vertical in its local plane; pitch lays it outward along the frond
        fronds += mg.card((cx, cy, cz), fl, fh, (0.94, 0.98, 0.86), yaw=math.pi * 0.5 - a, pitch=pitch)
    # core: short upright fronds / crown heart so there is no hole over the trunk
    for k in range(4):
        a = k / 4.0 * math.tau + 0.4
        heart += mg.card((top[0] + math.cos(a) * 0.22, top[1] + 0.95, top[2] + math.sin(a) * 0.22),
                         1.7, 2.2, (0.80, 0.90, 0.72), yaw=math.pi * 0.5 - a, pitch=0.22)
    # date cluster: a small lumpy sphere under the crown
    heart_tex = mg.sphere((top[0] + dirx * 0.18, top[1] - 0.18, top[2] + dirz * 0.18), (0.30, 0.38, 0.30), 4, 7,
                          (0.72, 0.44, 0.22), 1.0, jitter=0.14, seed=seed + 5)
    return make_emd([(trunk, 'tex/palm_trunk.etx'),
                     (heart_tex, 'tex/palm_trunk.etx'),
                     (fronds, 'tex/foliage_palm.etx'),
                     (heart, 'tex/foliage_palm_core.etx')])


def dome_model(radius=4.4, height=3.4, drum=1.8, pinch=0.16, finial=True):
    """Glazed zellige dome on a plastered drum: the mosque roof landmark."""
    drum_tris = []
    if drum > 0.0:
        drum_tris += mg.cyl((0, 0, 0), (0, drum, 0), radius * 1.0, radius * 0.98, 22, (1, 1, 1), 1.0, caps=False)
        # cornice ring + a small band of blind arcade slots
        drum_tris += mg.cyl((0, drum - 0.20, 0), (0, drum + 0.04, 0), radius * 1.07, radius * 1.05, 22, (0.92, 0.92, 0.9), 1.0, caps=False)
        drum_tris += mg.cyl((0, 0.0, 0), (0, 0.30, 0), radius * 1.05, radius * 1.03, 22, (0.88, 0.88, 0.86), 1.0, caps=False)
    tri_dome = mg.dome((0, drum, 0), radius, height, segs=22, rings=9, color=(1, 1, 1), uvscale=1.0,
                       pinch=pinch, mat=((0.30, 0.56, 0.70), 0.10))
    parts = [(tri_dome, 'tex/zellige_dome.etx')]
    if drum > 0.0:
        parts.append((drum_tris, 'tex/stucco_white.etx'))
    if finial:
        gold = []
        gold += mg.cyl((0, drum + height - 0.05, 0), (0, drum + height + 0.85, 0), 0.075, 0.03, 8, (1.0, 0.86, 0.42), 1.0)
        gold += mg.sphere((0, drum + height + 0.30, 0), (0.20, 0.20, 0.20), 4, 8, (1.0, 0.88, 0.46))
        gold += mg.sphere((0, drum + height + 0.98, 0), (0.13, 0.16, 0.13), 4, 8, (1.0, 0.90, 0.50))
        parts.append((gold, 'tex/metal.etx'))
    return make_emd(parts)


def minaret_model(height=15.0, shaft_r=1.05, seed=5):
    """Square-to-round minaret: plinth, banded shaft, balcony ring, lantern and a tiled cap."""
    shaft = []
    shaft += mg.bevel_box((0, 0.9, 0), (shaft_r * 2.6, 1.8, shaft_r * 2.6), 0.10, (0.94, 0.92, 0.88), 1.0)
    # square shaft, then two round stages with string courses between them
    shaft += mg.bevel_box((0, 1.8 + (height * 0.42) * 0.5, 0), (shaft_r * 2.0, height * 0.42, shaft_r * 2.0),
                          0.08, (1, 1, 1), 1.0)
    y1 = 1.8 + height * 0.42
    for yy in (y1, y1 + height * 0.22, y1 + height * 0.44):
        shaft += mg.cyl((0, yy - 0.10, 0), (0, yy + 0.10, 0), shaft_r * 1.12, shaft_r * 1.12, 14, (0.94, 0.94, 0.92), 1.0)
    shaft += mg.cyl((0, y1, 0), (0, y1 + height * 0.22, 0), shaft_r * 0.92, shaft_r * 0.88, 14, (1, 1, 1), 1.0, caps=False)
    shaft += mg.cyl((0, y1 + height * 0.22, 0), (0, y1 + height * 0.44, 0), shaft_r * 0.84, shaft_r * 0.80, 14, (1, 1, 1), 1.0, caps=False)
    # balcony: corbelled ring with a rail of posts
    yb = y1 + height * 0.44
    shaft += mg.cyl((0, yb, 0), (0, yb + 0.22, 0), shaft_r * 1.55, shaft_r * 1.50, 16, (0.90, 0.88, 0.84), 1.0)
    for k in range(12):
        a = k / 12.0 * math.tau
        bx = math.cos(a) * shaft_r * 1.42
        bz = math.sin(a) * shaft_r * 1.42
        shaft += mg.cyl((bx, yb + 0.22, bz), (bx, yb + 0.95, bz), 0.055, 0.05, 5, (0.92, 0.90, 0.86), 1.0)
    shaft += mg.cyl((0, yb + 0.95, 0), (0, yb + 1.06, 0), shaft_r * 1.50, shaft_r * 1.50, 16, (0.92, 0.90, 0.86), 1.0)
    # lantern stage above the balcony
    yl = yb + 1.06
    shaft += mg.cyl((0, yl, 0), (0, yl + height * 0.16, 0), shaft_r * 0.78, shaft_r * 0.72, 14, (0.96, 0.94, 0.90), 1.0, caps=False)
    shaft += mg.cyl((0, yl + height * 0.16, 0), (0, yl + height * 0.16 + 0.16, 0), shaft_r * 0.92, shaft_r * 0.92, 14, (0.90, 0.88, 0.84), 1.0)
    cap_y = yl + height * 0.16 + 0.16
    cap = mg.dome((0, cap_y, 0), shaft_r * 0.80, shaft_r * 1.30, segs=14, rings=7, color=(1, 1, 1), uvscale=1.0, pinch=0.30)
    fin = mg.cyl((0, cap_y + shaft_r * 1.30 - 0.05, 0), (0, cap_y + shaft_r * 1.30 + 1.1, 0), 0.06, 0.025, 6, (1.0, 0.86, 0.44), 1.0)
    fin += mg.sphere((0, cap_y + shaft_r * 1.30 + 0.55, 0), (0.17, 0.17, 0.17), 4, 7, (1.0, 0.88, 0.46))
    return make_emd([(shaft, 'tex/stucco_white.etx'), (cap, 'tex/zellige_dome.etx'), (fin, 'tex/metal.etx')])


def arch_model(span=4.2, height=4.4, depth=0.8, wall_h=2.2, tex='tex/stucco_sand.etx'):
    """Freestanding gateway arch: two piers, a round-topped arch ring and a stepped keystone.

    Built from solid boxes and wedge blocks around the arc (no concave extrusion cap), so
    the arch is watertight from both sides and collides as real geometry.
    """
    hw = span * 0.5
    inner = hw * 0.62
    pier_w = hw - inner
    tris = []
    for sx in (-1, 1):
        tris += mg.bevel_box((sx * (inner + pier_w * 0.5), wall_h * 0.5, 0), (pier_w, wall_h, depth),
                             0.05, (1, 1, 1), 1.0)
    # arch ring: wedge blocks around the semicircle from the right springing to the left
    n = 9
    radius = inner
    cy = wall_h
    for k in range(n):
        a = math.pi * (k + 0.5) / n
        bx = math.cos(a) * radius
        by = cy + math.sin(a) * radius
        seg_len = (math.pi * radius / n) * 1.08
        blk = mg.bevel_box((0, 0, 0), (seg_len, radius * 0.36, depth), 0.04, (1, 1, 1), 1.0)
        tris += mg.transform(blk, translate=(bx, by, 0), rot_z=a - math.pi * 0.5)
    # spandrel fill above the arch ring shoulders (two blocks up to `height`)
    sh_top = wall_h + radius * 0.36 + radius * 0.36
    if height > sh_top:
        for sx in (-1, 1):
            fill_h = height - (sh_top - 0.4)
            tris += mg.bevel_box((sx * (inner * 0.94), sh_top - 0.4 + fill_h * 0.5, 0),
                                 (pier_w * 1.25, fill_h, depth * 0.98), 0.04, (0.98, 0.98, 0.96), 1.0)
    # stepped architrave, base plinth and keystone
    trim = []
    trim += mg.bevel_box((0, wall_h + radius + radius * 0.18, 0), (span * 0.90, 0.26, depth * 1.14), 0.05, (0.94, 0.93, 0.90), 1.0)
    trim += mg.bevel_box((0, 0.06, 0), (span * 1.04, 0.12, depth * 1.18), 0.03, (0.86, 0.84, 0.80), 1.0)
    for sx in (-1, 1):
        trim += mg.bevel_box((sx * (hw - 0.09), wall_h * 0.5, 0), (0.20, wall_h, depth * 1.10), 0.04, (0.95, 0.94, 0.91), 1.0)
    trim += mg.bevel_box((0, wall_h + radius + radius * 0.06, 0), (0.36, 0.56, depth * 1.16), 0.05, (0.97, 0.96, 0.92), 1.0)
    return make_emd([(tris, tex), (trim, 'tex/stucco_white.etx')])


def satellite_dish_model(radius=0.62):
    """Rooftop satellite dish on a short mast: concave bowl, LNB arm, mount bracket."""
    bowl = []
    # dish: a shallow dome facing up-and-forward (tilted 35 degrees), built in local Z then rotated
    prof_pts = []
    rings = 5
    for k in range(rings + 1):
        t = k / float(rings)
        r = radius * t
        z = -radius * 0.34 * (t ** 1.8)
        prof_pts.append((r, z))
    dish = []
    segs = 14
    # revolve around Z using cyl rings between consecutive profile points (thin shell)
    for k in range(rings):
        r0, z0 = prof_pts[k]; r1, z1 = prof_pts[k + 1]
        dish += mg.cyl((0, 0, z0), (0, 0, z1), r0 if r0 > 1e-4 else 0.005, r1, segs, (0.96, 0.96, 0.94), 1.0, caps=False)
        # back side (slightly lighter/beige) so the dish reads from behind too
        dish += mg.cyl((0, 0, z1 - 0.03), (0, 0, z0 - 0.03), r1, r0 if r0 > 1e-4 else 0.005, segs, (0.74, 0.72, 0.66), 1.0, caps=False)
    dish += mg.cyl((0, 0, prof_pts[-1][1]), (0, 0, prof_pts[-1][1] + 0.05), radius, radius, segs, (0.90, 0.90, 0.88), 1.0, caps=True)
    bowl += mg.transform(dish, translate=(0, radius * 0.95, 0.10), rot_x=math.radians(52.0))
    # feed arm and LNB
    bowl += mg.cyl((0, radius * 1.0, 0.05), (0, radius * 1.55, radius * 0.30), 0.035, 0.028, 6, (0.72, 0.72, 0.72), 1.0)
    bowl += mg.cyl((0, radius * 1.55, radius * 0.30), (0, radius * 1.62, radius * 0.42), 0.09, 0.07, 8, (0.55, 0.56, 0.58), 1.0)
    # mast + wall bracket
    mast = mg.cyl((0, 0, 0), (0, radius * 0.95, 0), 0.055, 0.045, 8, (0.62, 0.63, 0.64), 1.0)
    mast += mg.bevel_box((0, 0.06, 0), (0.34, 0.10, 0.26), 0.02, (0.56, 0.57, 0.58), 1.0)
    mast += mg.bevel_box((0, radius * 0.55, 0.02), (0.10, 0.30, 0.22), 0.02, (0.58, 0.59, 0.60), 1.0)
    return make_emd([(bowl, 'tex/light_metal.etx'), (mast, 'tex/metal.etx')])


def antenna_mast_model(height=4.2):
    """Roof TV aerial: slim mast with a yagi boom and four cross elements."""
    metal = mg.cyl((0, 0, 0), (0, height, 0), 0.045, 0.030, 8, (0.60, 0.61, 0.62), 1.0)
    metal += mg.bevel_box((0, 0.05, 0), (0.26, 0.08, 0.20), 0.02, (0.55, 0.56, 0.57), 1.0)
    # yagi boom near the top
    by = height - 0.55
    metal += mg.cyl((0.0, by, -0.75), (0.0, by, 0.85), 0.022, 0.022, 6, (0.64, 0.65, 0.66), 1.0)
    for k in range(5):
        zz = -0.70 + k * 0.36
        ln = 0.80 - k * 0.07
        metal += mg.cyl((-ln * 0.5, by, zz), (ln * 0.5, by, zz), 0.014, 0.014, 5, (0.68, 0.69, 0.70), 1.0)
    # guy stub / second dipole
    metal += mg.cyl((0, height, 0), (0, height + 0.9, 0), 0.014, 0.010, 5, (0.66, 0.67, 0.68), 1.0)
    return make_emd([(metal, 'tex/light_metal.etx')])


def utility_pole_model(height=8.4):
    """Wooden/concrete utility pole with two crossarms, insulators and a sagging cable span."""
    wood = mg.cyl((0, 0, 0), (0, height, 0), 0.17, 0.11, 9, (1, 1, 1), 1.0)
    wood += mg.cyl((0, 0, 0), (0, 0.45, 0), 0.22, 0.17, 9, (1, 1, 1), 1.0, caps=False)
    for yy, w in ((height - 0.55, 1.9), (height - 1.35, 1.5)):
        wood += mg.bevel_box((0, height - (height - yy), 0), (w, 0.11, 0.11), 0.02, (0.86, 0.84, 0.80), 1.0)
    # cable: a catenary between the insulators of this pole and the next one (5 m span along X)
    cable = []
    for sx in (-0.85, -0.45, 0.45, 0.85):
        y0 = height - 0.50
        prev = (sx, y0 + 0.20, 0.0)
        for k in range(1, 9):
            t = k / 8.0
            x = sx + 5.2 * t
            sag = 0.85 * (4.0 * t * (1.0 - t))
            cur = (x, y0 + 0.20 - sag, 0.0)
            cable += mg.cyl(prev, cur, 0.018, 0.018, 4, (0.10, 0.10, 0.11), 1.0, caps=False)
            prev = cur
    ins = []
    for sx in (-0.85, -0.45, 0.45, 0.85):
        ins += mg.cyl((sx, height - 0.49, 0), (sx, height - 0.30, 0), 0.055, 0.045, 6, (0.72, 0.78, 0.74), 1.0)
    return make_emd([(wood, 'tex/wood.etx'), (cable, 'tex/light_metal.etx'), (ins, 'tex/glass_dark.etx')])


def ac_unit_model():
    """Rooftop/wall air-conditioner box with a fan grille and a drip tray."""
    body = mg.bevel_box((0, 0.34, 0), (1.05, 0.66, 0.40), 0.05, (0.90, 0.90, 0.88), 1.0)
    fan = []
    for k in range(4):
        fan += mg.cyl((0.18, 0.34, 0.19), (0.18, 0.34, 0.22), 0.26 - k * 0.05, 0.26 - k * 0.05, 12, (0.30, 0.32, 0.34), 1.0, caps=False)
    fan += mg.cyl((-0.32, 0.16, 0.0), (-0.32, 0.52, 0.0), 0.03, 0.03, 6, (0.5, 0.5, 0.5), 1.0)
    drip = mg.bevel_box((0, 0.03, 0), (1.08, 0.06, 0.44), 0.02, (0.74, 0.74, 0.72), 1.0)
    return make_emd([(body, 'tex/light_metal.etx'), (fan, 'tex/metal.etx'), (drip, 'tex/metal.etx')])


def jeep_model(seed=3):
    """Desert pickup/jeep: sand-lacquered body, canvas top frame, roof rack, spare wheel."""
    body = []
    glass = []
    wheels = []
    dark = []
    # chassis + bonnet + cab
    body += mg.bevel_box((0, 0.78, 0.0), (1.86, 0.62, 4.20), 0.12, (1, 1, 1), 0.6, taper=0.02)
    body += mg.bevel_box((0, 0.98, 1.55), (1.72, 0.34, 1.10), 0.10, (1, 1, 1), 0.6, taper=0.06)     # bonnet
    body += mg.bevel_box((0, 1.44, 0.20), (1.66, 0.78, 1.86), 0.10, (1, 1, 1), 0.6, taper=0.05)     # cab
    body += mg.bevel_box((0, 1.18, -1.42), (1.78, 0.50, 1.30), 0.08, (0.94, 0.94, 0.94), 0.6)       # bed
    body += mg.bevel_box((0, 1.62, -0.52), (1.58, 0.68, 0.08), 0.02, (0.99, 0.94, 0.80), 0.6)       # roll bar hoop
    body += mg.bevel_box((0, 0.42, -2.12), (1.90, 0.24, 0.16), 0.05, (0.40, 0.40, 0.38), 1.0)       # rear bumper
    body += mg.bevel_box((0, 0.42, 2.12), (1.90, 0.24, 0.16), 0.05, (0.40, 0.40, 0.38), 1.0)        # front bumper
    body += mg.bevel_box((0, 0.86, 2.10), (1.40, 0.22, 0.06), 0.03, (0.24, 0.24, 0.24), 1.0)        # grille
    # windows
    glass += mg.bevel_box((0, 1.48, 1.13), (1.48, 0.52, 0.08), 0.02, (0.10, 0.12, 0.14), 1.0)
    glass += mg.bevel_box((0, 1.48, -0.74), (1.44, 0.46, 0.08), 0.02, (0.10, 0.12, 0.14), 1.0)
    for sx in (-1, 1):
        glass += mg.bevel_box((sx * 0.835, 1.48, 0.20), (0.05, 0.46, 1.60), 0.02, (0.10, 0.12, 0.14), 1.0)
    # wheels (knobbly tyres + steel hubs)
    for sx in (-1, 1):
        for wz in (-1.42, 1.38):
            wheels += mg.cyl((sx * 0.72, 0.40, wz), (sx * 1.02, 0.40, wz), 0.40, 0.40, 14, (1, 1, 1), 1.0)
            wheels += mg.cyl((sx * 1.02, 0.40, wz), (sx * 1.05, 0.40, wz), 0.22, 0.22, 10, (0.72, 0.70, 0.62), 1.0)
    # spare wheel on the tailgate
    wheels += mg.cyl((0, 1.10, -2.0), (0, 1.10, -2.20), 0.36, 0.36, 12, (1, 1, 1), 1.0)
    # roof rack + jerry can + sand ladders (dressing that says 'desert')
    dark += mg.bevel_box((0, 1.94, -0.30), (1.50, 0.08, 1.30), 0.03, (0.36, 0.36, 0.34), 1.0)
    for sx in (-1, 1):
        for sz in (-1, 1):
            dark += mg.bevel_box((sx * 0.70, 1.84, -0.30 + sz * 0.60), (0.07, 0.24, 0.07), 0.02, (0.36, 0.36, 0.34), 1.0)
    dark += mg.bevel_box((-0.42, 1.72, -1.42), (0.42, 0.50, 0.30), 0.04, (0.58, 0.48, 0.26), 1.0)    # jerry can
    dark += mg.bevel_box((0.40, 1.42, -1.40), (0.70, 0.08, 1.20), 0.03, (0.66, 0.58, 0.42), 1.0)     # sand ladder
    # lamps
    lamps = []
    for sx in (-1, 1):
        lamps += mg.cyl((sx * 0.62, 0.96, 2.12), (sx * 0.62, 0.96, 2.19), 0.14, 0.14, 10, (1.0, 0.94, 0.76), 1.0)
        lamps += mg.bevel_box((sx * 0.74, 1.02, -2.06), (0.18, 0.20, 0.06), 0.02, (0.78, 0.16, 0.12), 1.0)
    return make_emd([(body, 'tex/car_paint_sand.etx'), (glass, 'tex/glass_dark.etx'),
                     (wheels, 'tex/rubber_dark.etx'), (dark, 'tex/metal.etx'),
                     (lamps, 'tex/metal.etx')])


def pallet_model():
    """Wooden shipping pallet with a strapped crate and a coiled rope on top."""
    wood = []
    for sz in (-0.52, 0.0, 0.52):
        wood += mg.bevel_box((0, 0.07, sz), (1.24, 0.06, 0.14), 0.012, (1, 1, 1), 1.0)
    for sx in (-0.52, 0.0, 0.52):
        wood += mg.bevel_box((sx, 0.10, 0), (0.14, 0.08, 1.10), 0.012, (1, 1, 1), 1.0)
    for sx in (-0.50, -0.17, 0.17, 0.50):
        wood += mg.bevel_box((sx, 0.155, 0), (0.18, 0.035, 1.20), 0.01, (0.94, 0.94, 0.94), 1.0)
    rope = mg.cyl((0.28, 0.21, 0.22), (0.28, 0.30, 0.22), 0.20, 0.16, 12, (0.84, 0.74, 0.50), 1.0)
    rope += mg.cyl((0.28, 0.30, 0.22), (0.28, 0.38, 0.22), 0.15, 0.10, 12, (0.86, 0.76, 0.52), 1.0)
    return make_emd([(wood, 'tex/wood_planks.etx'), (rope, 'tex/canvas.etx')])


def crate_stack_model():
    """Three stacked shipping crates of different sizes with corner irons."""
    tris = []
    tris += mg.bevel_box((0, 0.42, 0), (1.10, 0.84, 1.10), 0.04, (1, 1, 1), 1.0)
    tris += mg.bevel_box((0.06, 1.16, -0.05), (0.92, 0.64, 0.92), 0.04, (0.92, 0.92, 0.92), 1.0)
    tris += mg.bevel_box((-0.12, 1.66, 0.10), (0.66, 0.42, 0.70), 0.03, (0.86, 0.86, 0.86), 1.0)
    for (sx, sy, sz) in ((-0.52, 0.42, 0.52), (0.52, 0.42, -0.52), (-0.42, 1.16, -0.42), (0.42, 1.16, 0.42)):
        tris += mg.bevel_box((sx, sy, sz), (0.10, 0.50, 0.10), 0.02, (0.42, 0.44, 0.46), 1.0)
    return make_emd([(tris, 'tex/crate.etx')])


# ------------------------------------------------------------------ foliage & world prop models
def tree_conifer_model(seed=1, height=6.4):
    """Spruce: tapered trunk + four rimmed needle cone tiers + crossed alpha spray cards."""
    rn = random.Random(seed)
    tris = []          # 'tex/tree_bark.etx'
    needles = []       # 'tex/foliage_needles.etx' (opaque)
    leaf = []          # 'tex/foliage_conifer.etx' (alpha card)
    th = height * 0.42
    tris += mg.cyl((0, 0, 0), (0, th, 0), 0.15, 0.07, 8, (1, 1, 1), 1.0)
    # root flare
    tris += mg.cyl((0, 0.0, 0), (0, 0.30, 0), 0.22, 0.15, 8, (1, 1, 1), 1.0, caps=False)
    tiers = 4
    for k in range(tiers):
        t = k / (tiers - 1.0)
        base_y = th * 0.72 + t * (height - th * 0.72 - 1.1)
        rad = (1.55 - 0.95 * t) * (0.9 + 0.2 * rn.random())
        h = (height - th * 0.72) / tiers * 1.9
        needles += mg.cone((0, base_y, 0), rad, h, 9, (0.90 + 0.12 * t, 1.0, 0.90), 1.0, jag=0.18, seed=seed * 13 + k)
        # a darker under-skirt so the tier reads from below
        needles += mg.cone((0, base_y - 0.18, 0), rad * 0.92, 0.36, 9, (0.62, 0.70, 0.62), 1.0, jag=0.2, seed=seed * 17 + k)
    # crossed foliage cards around the canopy silhouette for a ragged edge
    for k in range(5):
        ang = k / 5.0 * math.pi
        cy = th * 0.60 + (height - th * 0.6) * 0.42
        leaf += mg.card((0, cy, 0), 2.0, height * 0.58, (1, 1, 1), yaw=ang, pitch=0.16)
    return make_emd([(tris, 'tex/tree_bark.etx'), (needles, 'tex/foliage_needles.etx'),
                     (leaf, 'tex/foliage_conifer.etx')])

def tree_broadleaf_model(seed=2, height=6.2):
    """Oak/beech: forked trunk + clustered sphere crown + foliage cards."""
    rn = random.Random(seed)
    tris = []          # bark
    leaf = []          # alpha card cluster
    leafsolid = []     # textured crown blobs (no alpha) behind the cards
    th = height * 0.44
    tris += mg.cyl((0, 0, 0), (0, th, 0), 0.19, 0.11, 8, (1, 1, 1), 1.0)
    tris += mg.cyl((0, 0.0, 0), (0, 0.35, 0), 0.28, 0.19, 8, (1, 1, 1), 1.0, caps=False)
    for (dx, dz, ang) in ((0.5, 0.2, 0.9), (-0.55, -0.15, -0.8), (0.1, 0.6, 1.3)):
        tip = (dx * 0.9, th + 0.9, dz * 0.9)
        tris += mg.cyl((0, th * 0.86, 0), tip, 0.09, 0.055, 6, (1, 1, 1), 1.0, caps=False)
    # crown: five overlapping ellipsoids (dark base colour via submesh colour)
    centers = [(0, th + 1.55, 0, 1.55), (0.85, th + 1.15, 0.35, 1.12), (-0.80, th + 1.20, -0.30, 1.08),
               (0.20, th + 1.10, -0.85, 1.0), (-0.25, th + 1.95, 0.45, 0.95)]
    for (cx, cy, cz, r) in centers:
        leafsolid += mg.sphere((cx, cy, cz), (r, r * 0.82, r), 5, 9, (1, 1, 1), 0.6, jitter=0.12, seed=seed + int(r * 10))
    # alpha cards sticking out of the crown
    for k in range(7):
        a = k / 7.0 * math.tau
        rad = 0.95 + 0.25 * rn.random()
        leaf += mg.card((math.cos(a) * rad * 0.8, th + 1.45 + rn.uniform(-0.3, 0.5), math.sin(a) * rad * 0.8),
                        2.2, 2.2, (1, 1, 1), yaw=a + 0.4, pitch=rn.uniform(-0.25, 0.25))
    return make_emd([(tris, 'tex/tree_bark.etx'),
                     (leafsolid, 'tex/foliage_leaf.etx'),
                     (leaf, 'tex/foliage_broadleaf.etx')])

def bush_model():
    """Low scrub: displaced leaf blobs (opaque) plus alpha leaf cards for a ragged edge."""
    blobs = []
    cards = []
    for (cx, cy, cz, r) in ((0, 0.42, 0, 0.62), (0.42, 0.30, 0.18, 0.44), (-0.36, 0.32, -0.22, 0.40)):
        blobs += mg.sphere((cx, cy, cz), (r, r * 0.72, r), 4, 8, (0.92, 0.96, 0.86), 0.9, jitter=0.16, seed=int(r * 100) + 5)
    for k in range(4):
        a = k / 4.0 * math.pi
        cards += mg.card((0, 0.46, 0), 1.5, 1.1, (1, 1, 1), yaw=a, pitch=0.1)
    return make_emd([(blobs, 'tex/foliage_leaf.etx'), (cards, 'tex/foliage_broadleaf.etx')])

def log_model(seed=3, length=4.0, radius=0.28):
    """Fallen trunk: tapered cylinder lying along X with broken-off ends."""
    tris = mg.cyl((-length * 0.5, 0, 0), (length * 0.5, 0.04, 0), radius, radius * 0.78, 9, (1, 1, 1), 1.0, caps=True,
                  cap_color=(0.72, 0.62, 0.48))
    # a couple of snapped branch stubs
    tris += mg.cyl((length * 0.12, 0.03, 0.02), (length * 0.12 + 0.55, 0.34, 0.30), radius * 0.42, radius * 0.28, 6, (1, 1, 1), 1.0)
    tris += mg.cyl((-length * 0.18, 0.03, -0.03), (-length * 0.18 + 0.35, 0.24, -0.42), radius * 0.36, radius * 0.24, 6, (1, 1, 1), 1.0)
    return make_emd([(tris, 'tex/tree_bark.etx')])

def boulder_model(seed=7, radius=1.2):
    tris = mg.rock((0, radius * 0.45, 0), radius, (1, 1, 1), seed, 1.0, squash=0.78, lumps=0.24)
    return make_emd([(tris, 'tex/cliff_rock.etx')])

def mountain_model(seed=1, radius=60.0, height=46.0, snow=0.0):
    """Distant mountain: jagged radial ridge, rock texture, optional snow cap."""
    tris = mg.ridge((0, 0, 0), radius, radius * 0.82, height, rings=6, segs=14, seed=seed,
                    color=(1, 1, 1), uvscale=0.05, peak_off=(0.05, -0.04), snow_line=snow,
                    snow_color=(0.92, 0.94, 0.97) if snow > 0 else None, jag=0.42)
    # a second, smaller shoulder ridge gives the silhouette a saddle
    tris += mg.ridge((radius * 0.42, 0, radius * 0.18), radius * 0.55, radius * 0.50, height * 0.66,
                     rings=5, segs=12, seed=seed + 17, color=(0.92, 0.92, 0.92), uvscale=0.05,
                     peak_off=(-0.08, 0.06), snow_line=snow, snow_color=(0.92, 0.94, 0.97) if snow > 0 else None,
                     jag=0.40)
    return make_emd([(tris, 'tex/rock.etx')])

def car_model(kind='sedan'):
    """Parked car built from chamfered volumes: body, hood, cabin, wheels, bumpers, lights."""
    body = []
    glass = []
    wheels = []
    lights = []
    if kind == 'van':
        body += mg.bevel_box((0, 0.86, 0), (1.98, 1.28, 4.90), 0.16, (1, 1, 1), 0.6, taper=0.04)
        body += mg.bevel_box((0, 1.52, -0.25), (1.90, 0.62, 3.90), 0.14, (1, 1, 1), 0.6, taper=0.05)
        glass += mg.bevel_box((0, 1.46, 1.86), (1.74, 0.60, 0.10), 0.02, (0.55, 0.62, 0.68), 1.0)
        for sx in (-1, 1):
            glass += mg.bevel_box((sx * 0.955, 1.50, 0.25), (0.05, 0.48, 2.90), 0.02, (0.55, 0.62, 0.68), 1.0)
        top_y, top_z = 1.82, 1.95
    elif kind == 'truck':
        body += mg.bevel_box((0, 0.95, 0.30), (2.05, 1.20, 4.90), 0.16, (1, 1, 1), 0.6, taper=0.03)
        body += mg.bevel_box((0, 1.86, 1.20), (1.95, 1.10, 1.70), 0.14, (1, 1, 1), 0.6, taper=0.06)   # cab
        body += mg.bevel_box((0, 1.35, -1.35), (2.05, 0.70, 2.60), 0.10, (0.86, 0.86, 0.86), 0.6)     # bed
        glass += mg.bevel_box((0, 1.92, 2.00), (1.78, 0.56, 0.08), 0.02, (0.55, 0.62, 0.68), 1.0)
        for sx in (-1, 1):
            glass += mg.bevel_box((sx * 0.955, 1.92, 1.25), (0.05, 0.46, 1.20), 0.02, (0.55, 0.62, 0.68), 1.0)
        top_y, top_z = 2.40, 2.10
    else:  # sedan
        body += mg.bevel_box((0, 0.70, 0), (1.86, 0.78, 4.55), 0.14, (1, 1, 1), 0.6, taper=0.03)
        body += mg.bevel_box((0, 1.16, 0.28), (1.70, 0.62, 2.30), 0.14, (1, 1, 1), 0.6, taper=0.22)   # cabin
        body += mg.bevel_box((0, 0.86, -1.85), (1.80, 0.36, 0.90), 0.10, (1, 1, 1), 0.6, taper=0.08)  # hood
        body += mg.bevel_box((0, 0.86, 1.92), (1.80, 0.40, 0.70), 0.10, (1, 1, 1), 0.6, taper=0.08)   # trunk
        glass += mg.bevel_box((0, 1.18, 1.38), (1.56, 0.50, 0.08), 0.02, (0.55, 0.62, 0.68), 1.0)     # windscreen
        glass += mg.bevel_box((0, 1.18, -0.84), (1.52, 0.46, 0.08), 0.02, (0.55, 0.62, 0.68), 1.0)    # rear glass
        for sx in (-1, 1):
            glass += mg.bevel_box((sx * 0.845, 1.16, 0.28), (0.05, 0.44, 1.90), 0.02, (0.55, 0.62, 0.68), 1.0)
        top_y, top_z = 1.48, 1.45
    # wheels
    for sx in (-1, 1):
        for wz in (-1.45, 1.45):
            w = (sx * 0.86, 0.34, wz)
            wheels += mg.cyl((sx * 0.72, 0.34, wz), (sx * 1.02, 0.34, wz), 0.34, 0.34, 12, (1, 1, 1), 1.0)
            wheels += mg.cyl((sx * 1.02, 0.34, wz), (sx * 1.05, 0.34, wz), 0.20, 0.20, 10, (0.72, 0.72, 0.72), 1.0)
    # bumpers + lights
    body += mg.bevel_box((0, 0.52, -2.30), (1.90, 0.28, 0.18), 0.06, (0.32, 0.33, 0.35), 0.8)
    body += mg.bevel_box((0, 0.52, 2.30), (1.90, 0.28, 0.18), 0.06, (0.32, 0.33, 0.35), 0.8)
    for sx in (-1, 1):
        lights += mg.bevel_box((sx * 0.66, 0.82, -2.26), (0.40, 0.20, 0.08), 0.03, (1.0, 0.94, 0.76), 1.0)
        lights += mg.bevel_box((sx * 0.66, 0.86, 2.26), (0.44, 0.16, 0.08), 0.03, (0.78, 0.16, 0.12), 1.0)
    # roof rack/antenna for vans and trucks
    if kind in ('van', 'truck'):
        body += mg.bevel_box((0, top_y + 0.10, top_z - 0.5), (1.30, 0.10, 1.20), 0.03, (0.40, 0.42, 0.44), 1.0)
    return make_emd([(body, 'tex/car_paint.etx'), (glass, 'tex/glass_dark.etx'),
                     (wheels, 'tex/rubber_dark.etx'), (lights, 'tex/metal.etx')])

def lamp_model(height=6.5):
    """Street light: tapered pole, base plinth, curved arm and a lamp head."""
    tris = []
    tris += mg.bevel_box((0, 0.25, 0), (0.42, 0.50, 0.42), 0.06, (0.62, 0.64, 0.66), 1.2)
    tris += mg.cyl((0, 0.50, 0), (0, height, 0), 0.10, 0.065, 10, (0.70, 0.72, 0.74), 1.0, caps=False)
    # arm bending over the road (-Z side)
    tris += mg.cyl((0, height - 0.15, 0), (0, height + 0.28, -0.55), 0.060, 0.050, 8, (0.70, 0.72, 0.74), 1.0)
    tris += mg.cyl((0, height + 0.28, -0.55), (0, height + 0.30, -1.45), 0.050, 0.045, 8, (0.70, 0.72, 0.74), 1.0)
    tris += mg.bevel_box((0, height + 0.22, -1.55), (0.34, 0.16, 0.62), 0.05, (0.36, 0.38, 0.40), 1.2)
    tris += mg.bevel_box((0, height + 0.13, -1.55), (0.26, 0.04, 0.50), 0.02, (0.92, 0.88, 0.68), 1.2)
    return make_emd([(tris, 'tex/metal.etx')])

def watchtower_model():
    """Timber watchtower: four braced legs, a platform, railing posts and a sloped roof."""
    tris = []
    for sx in (-1, 1):
        for sz in (-1, 1):
            tris += mg.bevel_box((sx * 1.25, 2.4, sz * 1.25), (0.24, 4.8, 0.24), 0.03, (1, 1, 1), 1.0)
            # diagonal braces
            tris += mg.cyl((sx * 1.25, 0.2, sz * 1.25), (sx * 0.5, 2.4, sz * 1.25), 0.06, 0.06, 6, (0.9, 0.9, 0.9), 1.0)
            tris += mg.cyl((sx * 1.25, 2.4, sz * 1.25), (sx * 0.5, 4.4, sz * 1.25), 0.06, 0.06, 6, (0.9, 0.9, 0.9), 1.0)
    tris += mg.bevel_box((0, 4.85, 0), (3.0, 0.20, 3.0), 0.04, (1, 1, 1), 1.0)
    for sx in (-1, 1):
        for sz in (-1, 1):
            tris += mg.bevel_box((sx * 1.42, 5.45, sz * 1.42), (0.12, 1.1, 0.12), 0.02, (1, 1, 1), 1.0)
    for (px, pz, wx, wz) in ((0, -1.42, 2.96, 0.10), (0, 1.42, 2.96, 0.10), (-1.42, 0, 0.10, 2.96), (1.42, 0, 0.10, 2.96)):
        tris += mg.bevel_box((px, 5.55, pz), (wx, 0.10, wz), 0.02, (1, 1, 1), 1.0)
        tris += mg.bevel_box((px, 5.25, pz), (wx, 0.08, wz), 0.02, (1, 1, 1), 1.0)
    # roof: shallow pyramid from a tapered box
    tris += mg.bevel_box((0, 6.35, 0), (3.6, 0.70, 3.6), 0.10, (0.85, 0.85, 0.85), 0.9, taper=0.55)
    tris += mg.cyl((0, 4.8, 0), (0, 4.9, 0), 0.14, 0.14, 6, (1, 1, 1), 1.0)   # ladder stub
    return make_emd([(tris, 'tex/wood_planks.etx')])

# ------------------------------------------------------------------ .elvl
# Version 2 adds: sky panorama texture name, fog start/end, and a per-box flag bit
# "invisible" (bit 1) for solid boundary walls that must never be rendered.
def make_elvl(name, author, desc, sky, fog, flags, boxes, props, weapons, spawns, targets,
              sky_tex='tex/sky_day.etx', fog_start=70.0, fog_end=650.0, bounds=None, terrain=None,
              decos=None, depends=None, scripts=None, enemy_spawns=None, player_spawns=None):
    strings = []
    def sid(s):
        if s not in strings: strings.append(s)
        return strings.index(s)
    body = bytearray()
    body += struct.pack('<III', sid(name), sid(author), sid(desc))
    body += struct.pack('<III', sky, fog, flags)
    body += struct.pack('<I', sid(sky_tex))
    body += struct.pack('<ff', fog_start, fog_end)
    if bounds:
        bmin, bmax = bounds
    elif depends:
        bmin, bmax = (0.0, 0.0, 0.0), (0.0, 0.0, 0.0)   # overlay: inherit the base map's bounds
    else:
        bmin, bmax = (-100.0, -50.0, -100.0), (100.0, 200.0, 100.0)
    body += struct.pack('<6f', *bmin, *bmax)
    # v3: heightfield terrain (optional). 0 = flat level, 1 = terrain follows.
    if terrain:
        body += struct.pack('<I', 1)
        body += struct.pack('<2f', float(terrain['origin'][0]), float(terrain['origin'][1]))
        body += struct.pack('<f', float(terrain['cell']))
        body += struct.pack('<2I', int(terrain['nx']), int(terrain['nz']))
        body += struct.pack('<II', sid(terrain['tex']), sid(terrain.get('tex2', '')))
        body += struct.pack('<f', float(terrain['tile']))
        hs = terrain['heights']
        assert len(hs) == terrain['nx'] * terrain['nz']
        body += struct.pack('<%df' % len(hs), *hs)
    else:
        body += struct.pack('<I', 0)
    body += struct.pack('<I', len(boxes))
    for box in boxes:
        yaw = 0.0
        top = ''
        if len(box) >= 9:
            pos, size, color, tex, mat, solid, visible, yaw, top = box[:9]
        elif len(box) == 8:
            pos, size, color, tex, mat, solid, visible, yaw = box
        elif len(box) == 7:
            pos, size, color, tex, mat, solid, visible = box
        else:
            pos, size, color, tex, mat, solid = box
            visible = True
        body += struct.pack('<9f', *pos, *size, *color)
        body += struct.pack('<II', sid(tex), mat)
        bflags = (1 if solid else 0) | (0 if visible else 2)
        body += struct.pack('<I', bflags)
        body += struct.pack('<f', float(yaw))
        body += struct.pack('<I', sid(top))
    # v5: static decorative models (trees, vehicles, towers, lamps). Purely visual: no
    # collision, no physics body; pos + uniform scale + yaw + model path.
    decos = decos or []
    body += struct.pack('<I', len(decos))
    for pos, scale, model, yaw in decos:
        body += struct.pack('<5f', pos[0], pos[1], pos[2], float(scale), float(yaw))
        body += struct.pack('<I', sid(model))
    body += struct.pack('<I', len(props))
    for pos, size, model, tex, mass, mat, shape in props:
        body += struct.pack('<6f', *pos, *size)
        body += struct.pack('<II', sid(model), sid(tex))
        body += struct.pack('<fII', mass, mat, shape)
    body += struct.pack('<I', len(weapons))
    for pos, wname, atts in weapons:
        body += struct.pack('<3f', *pos)
        body += struct.pack('<II', sid(wname), sid(','.join(atts)))
    body += struct.pack('<I', len(spawns))
    for pos, yaw in spawns:
        body += struct.pack('<4f', *pos, yaw)
    body += struct.pack('<I', len(targets))
    for pos, size, typ in targets:
        body += struct.pack('<6fI', *pos, size[0], size[1], 0.0, typ)
    # v6: overlay dependencies (names of the base maps this level builds on) and embedded
    # Lua scripts (the map's logic lives in the map file, not in the engine).
    depends = depends or []
    scripts = scripts or []          # list of (name, lua source)
    body += struct.pack('<I', len(depends))
    for d in depends:
        body += struct.pack('<I', sid(d))
    body += struct.pack('<I', len(scripts))
    for sname, ssrc in scripts:
        nb = sname.encode(); sb = ssrc.encode()
        body += struct.pack('<I', len(nb)) + nb
        body += struct.pack('<I', len(sb)) + sb
    # v7: spawn sets for the game modes that need them.  Enemy entry points (survival waves
    # arrive from the map edge) and multiplayer player spawns (one per corner), each a plain
    # (eye position, yaw) pair exactly like `spawns`.
    enemy_spawns = enemy_spawns or []
    player_spawns = player_spawns or []
    for sp_list in (enemy_spawns, player_spawns):
        body += struct.pack('<I', len(sp_list))
        for pos, yaw in sp_list:
            body += struct.pack('<4f', *pos, yaw)
    # string table is emitted after all ids have been assigned
    b = bytearray(b'ENCELVL1')
    b += struct.pack('<II', 7, len(strings))   # v7: + spawn sets (enemy / multiplayer)
    for s in strings:
        sb = s.encode(); b += struct.pack('<I', len(sb)) + sb
    b += body
    return bytes(b)

# ------------------------------------------------------------------ Lua definitions
ATTACH_ROWS = [
        # suppressor (8)
        ('sup_tac1','suppressor','Muzzle',0.85,0.95,1.0,0.98,1,1,1,0,''),
        ('sup_tac2','suppressor','Muzzle',0.82,0.92,1.05,0.98,1,1,1,0,''),
        ('sup_long','suppressor','Muzzle',0.78,0.90,1.10,1.01,1,1,1,0,''),
        ('sup_heavy','suppressor','Muzzle',0.80,0.88,1.12,1.00,1,1,1,0,''),
        ('sup_pistol','suppressor','Muzzle',0.88,0.95,1.00,0.99,1,1,1,0,''),
        ('sup_sub','suppressor','Muzzle',0.86,0.93,1.02,0.99,1,1,1,0,''),
        ('sup_silence','suppressor','Muzzle',0.75,0.88,1.15,0.97,1,1,1,0,''),
        ('sup_thermal_wrap','suppressor','Muzzle',0.83,0.91,1.07,0.99,1,1,1,0,''),
        # flash hider (4)
        ('fh_a2','flash_hider','Muzzle',1.0,1.0,1.0,1.0,1,1,1,0,''),
        ('fh_vortex','flash_hider','Muzzle',0.97,1.02,1.0,1.0,1,1,1,0,''),
        ('fh_phantom','flash_hider','Muzzle',0.95,1.0,1.0,1.0,1,1,1,0,''),
        ('fh_titan','flash_hider','Muzzle',0.98,0.98,1.0,1.0,1,1,1,0,''),
        # compensator (4)
        ('comp_flat','compensator','Muzzle',1.02,0.78,1.0,1.0,1,1,1,0,''),
        ('comp_metro','compensator','Muzzle',1.05,0.72,1.0,1.0,1,1,1,0,''),
        ('comp_dark','compensator','Muzzle',1.0,0.75,1.0,1.0,1,1,1,0,''),
        ('comp_2082','compensator','Muzzle',0.96,0.70,1.0,1.02,1,1,1,0,''),
        # reflex/red dot (3)
        ('rd_eotech','red_dot','Optic',1.0,1.0,1.02,1.0,1,1,1,0,''),
        ('rd_aimpoint','red_dot','Optic',1.0,1.0,1.0,1.0,1,1,1,0,''),
        ('rd_micro','red_dot','Optic',0.98,1.0,0.95,1.0,1,1,1,0,''),
        # holo (3)
        ('holo_x','holo','Optic',1.0,1.0,1.08,1.0,1,1,1,0,''),
        ('holo_sight','holo','Optic',1.0,1.0,1.06,1.0,1,1,1,0,''),
        ('holo_2082','holo','Optic',0.99,1.0,1.05,1.0,1,1,1,0,''),
        # prismatic ACOG (3)
        ('prism_4x','prismatic','Optic',0.95,1.0,1.12,1.0,1,1,4,0,''),
        ('prism_6x','prismatic','Optic',0.92,1.0,1.16,1.0,1,1,6,0,''),
        ('prism_ta','prismatic','Optic',0.94,1.0,1.14,1.0,1,1,4,0,''),
        # hybrid (2)
        ('hyb_1x4','hybrid','Optic',0.94,1.0,1.18,1.0,1,1,4,0,''),
        ('hyb_1x6','hybrid','Optic',0.92,1.0,1.22,1.0,1,1,6,0,''),
        # thermal (2)
        ('therm_t1','thermal','Optic',0.95,1.0,1.30,1.0,1,1,3,1,''),
        ('therm_t2','thermal','Optic',0.92,1.0,1.35,1.0,1,1,6,1,''),
        # extended mag (3)
        ('ext_1','ext_mag','Mag',1,1,1.0,1,1.35,1,1,0,''),
        ('ext_2','ext_mag','Mag',1,1,1.0,1,1.6,1,1,0,''),
        ('ext_drum','ext_mag','Mag',1,1,1.10,1,2.0,1,1,0,''),
        # grips (2)
        ('grip_vert','grip','Grip',0.88,0.85,1.0,1,1,1,1,0,''),
        ('grip_horiz','grip','Grip',0.90,0.82,1.0,1,1,1,1,0,''),
        # underbarrel (4)
        ('ub_shotgun','underbarrel','Underbarrel',1,1,1.05,1,1,1,1,0,'shotgun'),
        ('ub_gl40','underbarrel','Underbarrel',1,1,1.10,1,1,1,1,0,'grenade'),
        ('ub_gl20','underbarrel','Underbarrel',1,1,1.08,1,1,1,1,0,'grenade'),
        ('ub_flamer','underbarrel','Underbarrel',1,1,1.10,1,1,1,1,0,'flamethrower'),
]


def write_lua():
    os.makedirs(os.path.join(DATA, 'scripts'), exist_ok=True)
    attach = ATTACH_ROWS

    with open(os.path.join(DATA,'scripts','attachments.lua'),'w') as f:
        f.write('-- Encombat attachment catalog (moddable)\n')
        for name,cat,slot,spread,recoil,ads,vel,mag,zpad,zoomval,supc,ub in attach:
            # Catalog rows pack an extra padding value before the zoom field; optics carry
            # their magnification in the zoom slot, everything else is 1x.
            zoom = zoomval if cat in ('prismatic', 'hybrid', 'thermal', 'red_dot', 'holo') else 1
            suppressed = 1 if cat == 'suppressor' else 0
            thermal = 1 if cat == 'thermal' else 0
            aslug = name.lower().replace(' ', '_').replace('.', '')
            f.write(f'define_attach("{name}", "category={cat};slot={slot};spread={spread};recoil={recoil};ads_time={ads};velocity={vel};mag={mag};zoom={zoom};thermal={thermal};suppressed={suppressed};underbarrel={ub};model=models/attach_{aslug}.emd;texture=tex/metal.etx")\n')

    muzzles = 'sup_tac1,sup_tac2,sup_long,sup_heavy,sup_sub,sup_silence,fh_a2,fh_vortex,fh_phantom,comp_flat,comp_metro,comp_dark'
    optics = 'rd_eotech,rd_aimpoint,rd_micro,holo_x,holo_sight,prism_4x,prism_6x,hyb_1x4,therm_t1,therm_t2'
    mags = 'ext_1,ext_2,ext_drum'
    grips = 'grip_vert,grip_horiz'
    ubs = 'ub_shotgun,ub_gl40,ub_flamer'

    weapons = WEAPON_ROWS
    # Launcher catalogue: ballistic ordnance, not bullets. Each entry drives fire_mode (how
    # the trigger launches the round), the template weapon whose ammo/velocity/mass is used,
    # the warhead radius and the launch sound. `weapon_class` stays launcher for all of them.
    launcher_cfg = {
        'RPG-8V':   dict(mode='rocket', radius=5.2, template='AT5-CS',  sound='snd/rocket_launch.ews', mag=1, rpm=14, reload=4.2),
        'AT5-CS':   dict(mode='rocket', radius=5.6, template='AT5-CS',  sound='snd/rocket_launch.ews', mag=1, rpm=12, reload=4.6),
        'M203-40':  dict(mode='grenade', radius=4.6, template='M203-40', sound='snd/gl_fire.ews',       mag=1, rpm=30, reload=2.6),
        'M136-V':   dict(mode='rocket', radius=5.8, template='M136-V',  sound='snd/rocket_launch.ews', mag=1, rpm=11, reload=4.8),
        'Javelin-J2': dict(mode='rocket', radius=6.8, template='Javelin-J2', sound='snd/rocket_launch.ews', mag=1, rpm=10, reload=5.2),
        'CG-84V':   dict(mode='rocket', radius=6.2, template='CG-84V',  sound='snd/rocket_launch.ews', mag=1, rpm=12, reload=4.8),
        'SPG-9M':   dict(mode='rocket', radius=5.8, template='SPG-9M',  sound='snd/rocket_launch.ews', mag=1, rpm=14, reload=4.4),
        'XM-25V':   dict(mode='grenade', radius=4.8, template='XM-25V', sound='snd/gl_fire.ews',       mag=6, rpm=34, reload=3.4),
    }

    def weapon_sound(cls, name):
        """Pick a calibre/class-appropriate report from the synthesized catalogue."""
        if cls == 'launcher': return launcher_cfg[name]['sound']
        if cls == 'sniper':
            if name in ('Brtt M82X', 'Chy M200', 'AWM-V'): return 'snd/sniper_50.ews'
            return 'snd/sniper_762.ews'
        if cls == 'shotgun': return 'snd/shotgun.ews'
        if cls == 'lmg': return 'snd/lmg.ews'
        if cls == 'pdw': return 'snd/pdw.ews'
        if cls == 'machine_pistol': return 'snd/pdw.ews'
        if cls == 'pistol':
            if name in ('Kestrel .45', 'Falcon 1911', 'Raven .40'): return 'snd/pistol_45.ews'
            if name in ('Lynx .357', 'Apex .50'): return 'snd/pistol_magnum.ews'
            if name in ('Nemesis-5', 'Mantis-7'): return 'snd/pistol_57.ews'
            return 'snd/pistol_9.ews'
        # assault rifles: 5.56 group, 5.45 (AK/RPD), 5.8 (Typ-95/QBZ), 7.62 (SCAR/FN)
        if name in ('AK-M82',): return 'snd/rifle_545.ews'
        if name in ('Typ-95', 'QBZ-83'): return 'snd/rifle_58.ews'
        if name in ('SCAR-K', 'FN FL-82'): return 'snd/rifle_762.ews'
        return 'snd/rifle_556.ews'

    with open(os.path.join(DATA,'scripts','weapons.lua'),'w') as f:
        f.write('-- Encombat 2082 arsenal: 76 fictional weapons (moddable)\n')
        for row in weapons:
            name, cls, cal, vel, mass, mag, spread, ads, recoil, rpm, auto = row[:11]
            explosive = len(row) > 11 and row[11]
            radius = row[12] if len(row) > 12 else 0
            slug = name.lower().replace(' ', '_').replace('.', '')
            wmodel = 'models/weapon_' + slug + '.emd'
            mounts = gm.anchors_str(name, cls, row)
            ammo = {'pistol':'9x19','machine_pistol':'9x19','pdw':'4.6x30','assault_rifle':'5.56x45',
                    'shotgun':'12ga','sniper':'7.62x51','lmg':'5.56x45','launcher':'40mm'}[cls]
            if name == 'AK-M82': ammo = '5.45x39'
            if name in ('Kestrel .45','Falcon 1911','Vektor-45','Kriss-V','VMF-45'): ammo = '.45ACP'
            if name in ('Lynx .357','Apex .50'): ammo = '.50AE'
            if name in ('SCAR-K','FN FL-82','AWM-V'): ammo = '7.62x51'
            if cls == 'sniper' and name not in ('Brtt M82X','Chy M200','AWM-V'): ammo = '7.62x51'
            if cls == 'lmg' and name in ('PKM-82','M60-V4','MG-42V'): ammo = '7.62x51'
            pellets = 8 if cls == 'shotgun' else 1
            dmg = 22 if cls == 'shotgun' else (95 if cls == 'sniper' else (34 if cls == 'assault_rifle' else 28))
            if cls == 'launcher':
                # Launchers fire grenades/rockets: no hitscan pellets at all.
                lc = launcher_cfg[name]
                lrecoil = max(recoil, 0.03)
                d = (f'class={cls};caliber={cal};velocity={vel};mass={mass};mag={lc["mag"]};spread={spread};'
                     f'ads_spread={ads};recoil={lrecoil};rpm={lc["rpm"]};auto=0;'
                     f'pellets=0;damage={dmg};ammo={ammo};reload={lc["reload"]};'
                     f'fire_mode={lc["mode"]};template={lc["template"]};explosive=1;radius={lc["radius"]};'
                     f'muzzle={muzzles};optic={optics};ext_mag={mags};grip={grips};underbarrel={ubs};'
                     f'sound={lc["sound"]};model={wmodel};texture=tex/metal.etx;mounts={mounts}')
            else:
                snd = weapon_sound(cls, name)
                d = (f'class={cls};caliber={cal};velocity={vel};mass={mass};mag={mag};spread={spread};'
                     f'ads_spread={ads};recoil={recoil};rpm={rpm};auto={1 if auto else 0};'
                     f'pellets={pellets};damage={dmg};ammo={ammo};reload={1.8 if cls!="sniper" else 2.6};'
                     f'muzzle={muzzles};optic={optics};ext_mag={mags};grip={grips};underbarrel={ubs};'
                     f'sound={snd};model={wmodel};texture=tex/metal.etx;mounts={mounts}')
                if explosive: d += f';explosive=1;radius={radius}'
            f.write(f'define_weapon("{name}", "{d}")\n')

    with open(os.path.join(DATA,'scripts','init.lua'),'w') as f:
        f.write('''-- Encombat Lua entry point
print("Encombat Lua 5.4 ready // 2082 protocols loaded")
hook("on_map_load", function(name) end)
register_command("lua_version", function() return "Lua 5.4.7 / Encombat bridge v1" end, "lua_version")
''')

# ------------------------------------------------------------------ levels
def ground(w, d, tex='tex/concrete.etx', thickness=1.0, y=-0.5):
    return ([(0,y,0),(w,thickness,d),(0.55,0.56,0.56),tex,0,1])

def wall(x, y, z, sx, sy, sz, tex='tex/concrete.etx', color=(0.65,0.66,0.67), mat=0, solid=1, visible=True, yaw=0.0, top=''):
    return ([(x,y,z),(sx,sy,sz),color,tex,mat,solid,visible,yaw,top])


def deco(x, y, z, sx, sy, sz, tex='tex/concrete.etx', color=(0.65,0.66,0.67), yaw=0.0, top=''):
    """Visible, non-solid decorative box (backdrop buildings, distant mountains, terrain)."""
    return ([(x,y,z),(sx,sy,sz),color,tex,0,0,True,yaw,top])


# Level builders append static visual-only models here (trees, cars, lamps, towers);
# main() hands the list to make_elvl() and clears it between maps.
DECOS = []


def deco_model(x, y, z, scale=1.0, model='models/tree_conifer.emd', yaw=0.0):
    """Static decorative model entry for make_elvl(decos=[...])."""
    return ([(x, y, z), scale, model, yaw])


def add_deco(x, y, z, scale=1.0, model='models/tree_conifer.emd', yaw=0.0):
    DECOS.append(([(x, y, z), scale, model, yaw]))


def backdrop_mountains(rnd, radius, count, hmin, hmax, scale=(1.6, 3.4), y=-12.0, skip=None):
    """A ring of real mountain-ridge models on the horizon. Scales are big (2-4x the 70 m
    base mesh = 140-280 m across, 80-230 m tall) so the skyline reads as a mountain range."""
    mdls = ('models/mountain_a.emd', 'models/mountain_b.emd', 'models/mountain_snow.emd')
    for i in range(count):
        ang = (i + rnd.uniform(-0.3, 0.3)) / count * math.pi * 2
        r = radius + rnd.uniform(-0.08, 0.10) * radius
        x = math.sin(ang) * r; z = math.cos(ang) * r
        if skip and skip(x, z): continue
        h = rnd.uniform(hmin, hmax)
        sc = scale[1] if h > (hmin + hmax) * 0.5 else scale[0]
        add_deco(x, y, z, sc, mdls[0] if h > (hmin + hmax) * 0.62 else mdls[i % 3], rnd.uniform(0, 6.28))


def backdrop_forest(rnd, radius, count, scale=(1.4, 2.6), y=-0.4, skip=None, species=4):
    """Dense tree line on the horizon ring (real tree models)."""
    mdls = ('models/tree_conifer.emd', 'models/tree_conifer_b.emd',
            'models/tree_broadleaf.emd', 'models/tree_broadleaf_b.emd')[:species]
    for i in range(count):
        ang = (i + rnd.uniform(-0.5, 0.5)) / count * math.pi * 2
        r = radius + rnd.uniform(-0.12, 0.18) * radius
        x = math.sin(ang) * r; z = math.cos(ang) * r
        if skip and skip(x, z): continue
        add_deco(x, y, z, rnd.uniform(scale[0], scale[1]), mdls[rnd.randrange(len(mdls))], rnd.uniform(0, 6.28))


# ------------------------------------------------------------------ world extents (v2 levels)
def _visible_box(box):
    """Unpack a level box; returns (pos, size, visible)."""
    if len(box) >= 7:
        return box[0], box[1], box[6]
    return box[0], box[1], True


def level_bounds(boxes, pad=0.0):
    """Playable AABB from the visible solid boxes: the footprint the invisible boundary
    walls sit on. Never includes the boundary walls themselves."""
    mnx = mnz = 1e9; mxx = mxz = -1e9; mxy = 0.0
    for b in boxes:
        pos, size, vis = _visible_box(b)
        if not vis: continue
        if b[5] == 0: continue
        # Distant backdrop (skyline towers, mountains, terrain aprons) is non-solid scenery
        # that sits far outside the play area - it must not stretch the playable bounds.
        if pos[1] - size[1] * 0.5 > 30.0 or max(size[0], size[2]) > 140.0: continue
        # Slim tall items (utility poles, lamp posts, minaret tops, awnings on poles) are
        # not part of the playable footprint: they would push the level bounds out by the
        # length of a sagging cable span.
        if size[1] > 6.0 and max(size[0], size[2]) < 2.5: continue
        mnx = min(mnx, pos[0] - size[0] * 0.5); mxx = max(mxx, pos[0] + size[0] * 0.5)
        mnz = min(mnz, pos[2] - size[2] * 0.5); mxz = max(mxz, pos[2] + size[2] * 0.5)
        mxy = max(mxy, pos[1] + size[1] * 0.5)
    return (mnx - pad, -50.0, mnz - pad), (mxx + pad, max(200.0, mxy * 4.0), mxz + pad)


def boundary_walls(xmin, xmax, zmin, zmax, height=48.0, thick=1.0):
    """Four invisible solid walls around the playable area. They stop the player and stop
    bullets (material -1 => no decals) but are never drawn, so the map no longer looks like
    a platform floating in the void."""
    return [
        ([(0.0, height * 0.5, zmin), (xmax - xmin + thick, height, thick), (1, 1, 1), '', 0, 1, False]),
        ([(0.0, height * 0.5, zmax), (xmax - xmin + thick, height, thick), (1, 1, 1), '', 0, 1, False]),
        ([(xmin, height * 0.5, 0.0), (thick, height, zmax - zmin + thick), (1, 1, 1), '', 0, 1, False]),
        ([(xmax, height * 0.5, 0.0), (thick, height, zmax - zmin + thick), (1, 1, 1), '', 0, 1, False]),
    ]


def wrap_level(base_boxes, base_props, base_weapons, base_spawns, base_targets,
               bounds, walls=True, extra_boxes=None, extra_props=None):
    """Adds invisible boundary walls (unless disabled) and returns the full 5-tuple."""
    boxes = list(base_boxes)
    if extra_boxes: boxes += extra_boxes
    if walls:
        (xmin, _, zmin), (xmax, _, zmax) = bounds
        boxes += boundary_walls(xmin, xmax, zmin, zmax)
    props = list(base_props) + (extra_props or [])
    return boxes, props, list(base_weapons), list(base_spawns), list(base_targets)


# ------------------------------------------------------------------ heightfield terrain (v3)
def terrain_grid(xmin, xmax, zmin, zmax, cell):
    """Returns (nx, nz) grid sizes covering the rectangle with the given cell size."""
    nx = int(round((xmax - xmin) / cell)) + 1
    nz = int(round((zmax - zmin) / cell)) + 1
    return nx, nz


def make_terrain(xmin, xmax, zmin, zmax, cell, tex, tile, height_fn, flat_rect=None):
    """Samples height_fn(x, z) on a regular grid. `flat_rect` = (x0, x1, z0, z1, base_h)
    forces the play area to a constant height (buildings need a flat pad)."""
    nx, nz = terrain_grid(xmin, xmax, zmin, zmax, cell)
    hs = []
    for iz in range(nz):
        z = zmin + iz * cell
        row = []
        for ix in range(nx):
            x = xmin + ix * cell
            h = height_fn(x, z)
            if flat_rect:
                fx0, fx1, fz0, fz1, fh = flat_rect
                # smooth blend from the pad edge out to the wild terrain
                dx = max(fx0 - x, 0.0, x - fx1)
                dz = max(fz0 - z, 0.0, z - fz1)
                d = math.hypot(dx, dz)
                k = max(0.0, min(1.0, d / 26.0))
                k = k * k * (3 - 2 * k)
                h = fh + (h - fh) * k
            row.append(round(h, 3))
        hs.append(row)
    flat = [v for r in hs for v in r]
    return dict(origin=(xmin, zmin), cell=cell, nx=nx, nz=nz, tex=tex, tex2='', tile=tile, heights=flat)


def fbm(x, z, seed, scale=1.0, octaves=4, amp=1.0):
    """Deterministic value-noise fBm (hash based, no external deps)."""
    def h2(ix, iz):
        n = (ix * 374761393 + iz * 668265263 + seed * 1274126177) & 0xffffffff
        n = (n ^ (n >> 13)) * 1274126177 & 0xffffffff
        return ((n ^ (n >> 16)) & 0xffff) / 65535.0
    def vnoise(px, pz):
        ix, iz = math.floor(px), math.floor(pz)
        fx, fz = px - ix, pz - iz
        ux = fx * fx * (3 - 2 * fx); uz = fz * fz * (3 - 2 * fz)
        a = h2(ix, iz); b = h2(ix + 1, iz); c = h2(ix, iz + 1); d = h2(ix + 1, iz + 1)
        return a + (b - a) * ux + (c - a) * uz + (a - b - c + d) * ux * uz
    total, norm, freq, a = 0.0, 0.0, 1.0 / scale, 1.0
    for _ in range(octaves):
        total += vnoise(x * freq, z * freq) * a
        norm += a
        freq *= 2.07; a *= 0.5
    return (total / norm) * 2.0 - 1.0


# ------------------------------------------------------------------ outdoor terrain height functions
def forest_h(x, z):
    """Rolling forest valley: gentle hills in the play area, rising to the north (mountain
    foot), a lower rise to the east, fading below the far apron at the mesh border."""
    h = fbm(x, z, 91, scale=60.0, octaves=3, amp=1.0) * 2.4
    h += fbm(x, z, 133, scale=20.0, octaves=2, amp=1.0) * 0.55
    if z < -45.0:
        t = min(1.0, (-45.0 - z) / 75.0)
        h += (t ** 1.7) * 14.0
    if x > 55.0:
        t = min(1.0, (x - 55.0) / 65.0)
        h += (t ** 1.8) * 6.0
    e = max(abs(x), abs(z))
    if e > 96.0:
        k = min(1.0, (e - 96.0) / 24.0); k = k * k * (3 - 2 * k)
        h = h * (1 - k) + (-0.9) * k
    return h


def winter_h(x, z):
    """Snow valley: flat-ish drifts near the base, rising to a ridge rim at the edges."""
    h = fbm(x, z, 211, scale=70.0, octaves=3, amp=1.0) * 2.0
    r = max(abs(x), abs(z))
    if r > 50.0:
        t = min(1.0, (r - 50.0) / 55.0)
        h += (t ** 1.9) * 13.0 + fbm(x, z, 7, scale=14.0, octaves=2, amp=1.0) * 1.6 * t
    if r > 96.0:
        k = min(1.0, (r - 96.0) / 14.0); k = k * k * (3 - 2 * k)
        h = h * (1 - k) + 11.0 * k
    return h


def terrain_sample(t, x, z):
    """Bilinear height lookup on a make_terrain() dict (mirrors Terrain::heightAt in C++)."""
    ox, oz = t['origin']; cell = t['cell']; nx = t['nx']; nz = t['nz']; hs = t['heights']
    fx = (x - ox) / cell; fz = (z - oz) / cell
    fx = max(0.0, min(nx - 1.0001, fx)); fz = max(0.0, min(nz - 1.0001, fz))
    ix = int(fx); iz = int(fz)
    tx = fx - ix; tz = fz - iz
    h00 = hs[iz * nx + ix]; h10 = hs[iz * nx + ix + 1]
    h01 = hs[(iz + 1) * nx + ix]; h11 = hs[(iz + 1) * nx + ix + 1]
    a = h00 + (h10 - h00) * tx; b = h01 + (h11 - h01) * tx
    return a + (b - a) * tz


def terrain_forest():
    t = make_terrain(-120, 120, -120, 120, 5.0, 'tex/forest_ground.etx', 6.0, forest_h)
    t['tex2'] = 'tex/cliff_rock.etx'
    return t


def terrain_winter():
    t = make_terrain(-110, 110, -110, 110, 5.0, 'tex/snow_ground.etx', 7.0, winter_h,
                     flat_rect=(-46, 46, -46, 46, 0.0))
    t['tex2'] = 'tex/snow_rock.etx'
    return t


def level_proving_ground():
    boxes = [ground(80, 80, 'tex/asphalt_road.etx')]
    # perimeter walls
    boxes += [wall(0,2,-40,80,4,1), wall(0,2,40,80,4,1), wall(-40,2,0,1,4,80), wall(40,2,0,1,4,80)]
    # shooting range lanes from z=-10 to z=-38, separators and booths
    for x in (-24,-12,0,12,24):
        boxes.append(wall(x, 1.2, -25, 0.5, 2.4, 28, 'tex/concrete.etx', (0.6,0.6,0.6)))
    for x in (-18,-6,6,18):
        boxes.append(wall(x, 1.0, -8, 5, 2.0, 3, 'tex/crate.etx', (0.62,0.60,0.56), top='tex/wood_planks.etx'))
    # weapon display tables (z=19.4..25.8): one steel table per column, 3.4 x 6.4 m with
    # an open top.  All 76 arsenal guns lie on those six tables in a 4x4 grid (z rows 1.6 m
    # apart, sub-columns 0.8 m apart); the old layout had a single 1.2 m table at z=20 while
    # the weapon grid reached z=24.2, so 58 of 76 guns spawned in mid-air, fell, and the
    # heavy launchers (SPG-9M) then rocked on the floor for 12+ seconds.
    for x in (-28,-18,-8,2,12,22):
        boxes.append(wall(x, 0.65, 22.6, 3.4, 1.30, 6.4, 'tex/metal.etx', (0.35,0.38,0.4)))
        boxes.append(wall(x, 1.36, 22.6, 3.6, 0.12, 6.6, 'tex/metal.etx', (0.46,0.49,0.52)))
    # cover crates & obstacles
    for x,z in [(-30,0),(30,0),(-15,6),(15,6),(0,5),(-6,32),(6,32)]:
        boxes.append(wall(x,0.75,z,3,1.5,3,'tex/crate.etx',(0.75,0.65,0.5)))
    # elevated catwalk
    boxes.append(wall(-34,3.0,0,6,0.3,20,'tex/metal.etx',(0.4,0.42,0.44)))
    boxes.append(wall(-31,4.0,0,0.2,2.0,20,'tex/metal.etx',(0.4,0.42,0.44)))
    props = []
    for i,(x,z) in enumerate([(-32,15),(-32,18),(32,15),(32,18),(-20,-4),(20,-4),(0,-2)]):
        props.append(([(x,0.5,z),(0.62,1.0,0.62),'models/barrel.emd','tex/metal.etx',12,0,2]))
    # full arsenal placed on stands (all 76 weapons are placed by main())
    weapons = []
    spawns = [([0,1.7,32], 0.0), ([6,1.7,32], 0.0)]
    targets = [([-24,2.0,-36],[1.0,1.0],0), ([-18,2.0,-36],[1.0,1.0],0), ([-12,2.0,-36],[1.0,1.0],0),
               ([-6,2.0,-36],[1.0,1.0],0), ([0,2.0,-36],[1.0,1.0],0), ([6,2.0,-36],[1.0,1.0],0),
               ([12,2.0,-36],[1.0,1.0],0), ([18,2.0,-36],[1.0,1.0],0), ([24,2.0,-36],[1.0,1.0],0),
               ([-18,4.0,-30],[0.7,0.7],1), ([0,4.0,-30],[0.7,0.7],1), ([18,4.0,-30],[0.7,0.7],1)]
    # Surrounding training camp (decorative, non-solid: barracks with windowed facades,
    # hangars with corrugated roofs, watchtowers as real models)
    camp = []
    for i, (x, z, w, d, h) in enumerate([(-78, -70, 26, 16, 9), (-44, -86, 30, 14, 12), (8, -94, 40, 18, 8),
                                          (62, -78, 24, 22, 14), (96, -40, 20, 34, 10), (-96, -30, 22, 30, 11),
                                          (-92, 44, 30, 18, 7), (90, 40, 26, 20, 9), (40, 92, 36, 16, 10)]):
        facade = 'tex/facade_panel.etx' if i % 3 else 'tex/facade_brick.etx'
        camp.append(deco(x, h * 0.5, z, w, h, d, facade, (0.72, 0.70, 0.66), top='tex/roof_metal.etx'))
        camp.append(deco(x, h + 0.35, z, w * 1.05, 0.7, d * 1.05, 'tex/roof_metal.etx', (0.52, 0.54, 0.56)))
    # watch towers (model + concrete base)
    for (x, z) in [(-64, -52), (64, -52), (-64, 52), (64, 52)]:
        camp.append(deco(x, 0.5, z, 4.4, 1.0, 4.4, 'tex/concrete.etx', (0.55, 0.56, 0.54)))
        add_deco(x, 0.0, z, 1.0, 'models/watchtower.emd', (x * 0.37 + z) % 3.14)
    # distant hills: layered rock strata (never flat green blocks) with a pine tree line
    # in front of them so the horizon reads as a forested ridge
    rnd = random.Random(77)
    hills = []
    for i in range(12):
        ang = i / 12.0 * math.pi * 2 + rnd.uniform(-0.1, 0.1)
        dist = 190 + rnd.uniform(0, 50)
        x = math.sin(ang) * dist; z = math.cos(ang) * dist
        if abs(x) < 80 and abs(z) < 80: continue
        h = rnd.uniform(20, 46)
        hills.append((x, z, h))
        for k in range(3):   # three shrinking strata -> sloped ridge silhouette
            f = 1.0 - k * 0.28
            camp.append(deco(x + rnd.uniform(-8, 8), h * (0.5 - k * 0.28) * 0.9, z + rnd.uniform(-8, 8),
                             rnd.uniform(70, 120) * f, h * 0.62, rnd.uniform(60, 100) * f,
                             'tex/rock.etx', (0.40 + k * 0.04, 0.44 + k * 0.04, 0.42 + k * 0.04),
                             yaw=rnd.uniform(-0.4, 0.4), top='tex/forest_ground.etx'))
    for i in range(260):
        ang = rnd.uniform(0, math.pi * 2)
        dist = rnd.uniform(60, 165)
        x = math.sin(ang) * dist; z = math.cos(ang) * dist
        if abs(x) < 47 and abs(z) < 47: continue
        if any(math.hypot(x - hx, z - hz) < 24 for hx, hz, _ in hills): continue
        mdl = ('models/tree_conifer.emd', 'models/tree_conifer_b.emd')[i % 2]
        add_deco(x, 0.0, z, rnd.uniform(1.2, 2.3), mdl, rnd.uniform(0, 6.28))
    # scattered pines and scrub on the apron behind the range, plus street lights along the
    # perimeter track
    trnd = random.Random(404)
    for i in range(70):
        ang = trnd.uniform(0, math.pi * 2)
        dist = trnd.uniform(52, 120)
        x = math.sin(ang) * dist; z = math.cos(ang) * dist
        if abs(x) < 46 and abs(z) < 46: continue
        mdl = 'models/tree_conifer.emd' if i % 3 else 'models/tree_broadleaf.emd'
        add_deco(x, 0.0, z, trnd.uniform(0.9, 1.7), mdl, trnd.uniform(0, 6.28))
    for i in range(12):
        ang = i / 12.0 * math.pi * 2 + 0.26
        add_deco(math.sin(ang) * 44.0, 0.0, math.cos(44.0 * ang / ang) if False else math.cos(ang) * 44.0,
                 1.0, 'models/street_lamp.emd', ang + math.pi)
    # Far backdrop: a range of mountain ridges on the horizon behind the camp, a forested
    # foothill belt in front of them and the towers of a distant town — the training camp
    # sits in a valley, not in an empty void.
    def in_camp(x, z):
        return abs(x) < 120 and abs(z) < 120
    backdrop_mountains(rnd, 330, 22, 90, 170, scale=(2.0, 3.4), y=-16.0, skip=in_camp)
    backdrop_mountains(rnd, 250, 16, 55, 100, scale=(1.3, 2.1), y=-10.0, skip=in_camp)
    backdrop_forest(rnd, 150, 180, scale=(1.5, 2.8), skip=in_camp)
    # industrial silhouettes scattered between the camp buildings and the hills
    for (x, z, w, h, d) in [(-150, 30, 9, 26, 9), (140, -120, 12, 34, 12), (60, 165, 8, 22, 8),
                            (-60, -160, 14, 18, 14), (175, 60, 10, 30, 10)]:
        camp.append(deco(x, h * 0.5 - 2.0, z, w, h, d, 'tex/concrete.etx', (0.52, 0.54, 0.56), top='tex/roof_metal.etx'))
        camp.append(deco(x, h - 1.4, z, w * 0.5, 2.4, d * 0.5, 'tex/roof_metal.etx', (0.44, 0.46, 0.48)))
    for (x, z) in [(-150, 30), (140, -120), (60, 165)]:
        camp.append(deco(x + 4.0, 21.0, z + 1.0, 1.4, 18.0, 1.4, 'tex/rust.etx', (0.50, 0.44, 0.40)))
    bounds = ((-40.0, -50.0, -40.0), (40.0, 240.0, 40.0))
    boxes, props, weapons, spawns, targets = wrap_level(boxes, props, weapons, spawns, targets, bounds, extra_boxes=camp)
    return boxes, props, weapons, spawns, targets

def level_snd_test():
    """Scripted 3D-sound test room (`snd_test`): one closed concrete box, nothing else.

    Interior 24 x 24 m, floor at y = 0, ceiling at y = 14; the spawn point is the listening
    position at the centre of the room with the eye at y = 7.  The room is deliberately
    empty: a 4.5 m sphere around the listener (where the 18 spoken directions are placed)
    must not touch any geometry, otherwise a downward cue would be occluded by the floor.
    The four walls are tinted like a compass: front / -Z blue, right / +X red, back / +Z
    amber, left / -X green.  No props, no decos (so no lamp lights), no weapons, no targets."""
    half = 12.5
    h = 14.0
    boxes = [
        wall(0.0, -0.5, 0.0, 2 * half, 1.0, 2 * half, 'tex/concrete.etx', (0.34, 0.35, 0.36)),            # floor (top y=0)
        wall(0.0, h * 0.5, -half + 0.25, 2 * half, h, 0.5, 'tex/concrete.etx', (0.30, 0.42, 0.62)),       # front (-Z, blue)
        wall(half - 0.25, h * 0.5, 0.0, 0.5, h, 2 * half, 'tex/concrete_panel.etx', (0.62, 0.30, 0.28)),  # right (+X, red)
        wall(0.0, h * 0.5, half - 0.25, 2 * half, h, 0.5, 'tex/concrete.etx', (0.62, 0.50, 0.26)),        # back (+Z, amber)
        wall(-half + 0.25, h * 0.5, 0.0, 0.5, h, 2 * half, 'tex/concrete_panel.etx', (0.30, 0.55, 0.34)), # left (-X, green)
        wall(0.0, h + 0.25, 0.0, 2 * half, 0.5, 2 * half, 'tex/roof_metal.etx', (0.30, 0.32, 0.35)),      # ceiling (bottom y=14)
    ]
    spawns = [([0.0, 7.0, 0.0], 0.0)]      # listening position = eye, facing -Z (blue wall)
    return boxes, [], [], spawns, []


def level_night_proving_ground():
    """Night proving ground = OVERLAY over `proving_ground` (`.elvl` v6 dependency).

    The base map keeps its geometry, props, weapons and targets; this overlay only adds the
    night-only cover (two extra steel walls) and its own sky/fog/night flags.  The level
    loader merges the layers (base first, overlay on top), so the same map plays as a day
    or night variant without duplicating the geometry."""
    boxes = [wall(10,1.2,10,8,2.4,2,'tex/metal.etx',(0.25,0.28,0.30)),
             wall(-10,1.2,10,8,2.4,2,'tex/metal.etx',(0.25,0.28,0.30))]
    return boxes, [], [], [], []

def level_city_block():
    """Urban block: brick and precast-panel buildings with real window facades, tiled and
    corrugated roofs, parked cars, street lamps and a small plaza with trees."""
    boxes = [ground(120, 120, 'tex/asphalt_road.etx', 1.0)]
    # The old 4 m brick box around the block is replaced by invisible boundary walls; the
    # visible edge is a low kerb, and the city continues beyond it (see skyline below).
    boxes += [wall(0,0.3,-59.5,120,0.6,0.6,'tex/concrete.etx',(0.60,0.60,0.58)),
              wall(0,0.3,59.5,120,0.6,0.6,'tex/concrete.etx',(0.60,0.60,0.58)),
              wall(-59.5,0.3,0,0.6,0.6,120,'tex/concrete.etx',(0.60,0.60,0.58)),
              wall(59.5,0.3,0,0.6,0.6,120,'tex/concrete.etx',(0.60,0.60,0.58))]
    # sidewalks
    for x in (-22,22):
        boxes.append(wall(x,0.1,0,10,0.2,110,'tex/concrete_panel.etx',(0.66,0.66,0.62)))
    # enterable multi-storey buildings with doorways and floors
    for bx,bz in [(-34,-20),(-34,20),(34,-20),(34,20)]:
        brick = 'tex/facade_brick.etx'
        panel = 'tex/facade_panel.etx'
        roof = 'tex/roof_tiles.etx'
        # front/back walls with doorway gap (two segments + lintel)
        for side in (-1,1):
            z = bz + side * 12
            boxes.append(wall(bx-5,6,z,6,12,1,brick,(0.86,0.80,0.74)))
            boxes.append(wall(bx+5,6,z,6,12,1,brick,(0.86,0.80,0.74)))
            boxes.append(wall(bx,10.5,z,4,3,1,brick,(0.80,0.74,0.68)))
        boxes.append(wall(bx-12,6,bz,1,12,24,panel,(0.80,0.80,0.76)))
        boxes.append(wall(bx+12,6,bz,1,12,24,panel,(0.78,0.78,0.74)))
        # floors + roof
        for fy, tex in ((0.1,'tex/concrete.etx'), (4.0,'tex/concrete.etx'), (8.0,'tex/concrete.etx'), (12.1, roof)):
            boxes.append(wall(bx,fy,bz,24,0.3,24,tex,(0.62,0.62,0.60), top=roof if fy < 12 else ''))
        # interior stairs / cover
        boxes.append(wall(bx-6,1.0,bz,3,2,3,'tex/crate.etx',(0.7,0.65,0.55), top='tex/wood_planks.etx'))
        boxes.append(wall(bx+4,5.0,bz+4,3,2,3,'tex/crate.etx',(0.7,0.65,0.55), top='tex/wood_planks.etx'))
        boxes.append(wall(bx-4,9.0,bz-4,3,2,3,'tex/crate.etx',(0.7,0.65,0.55), top='tex/wood_planks.etx'))
    # Distant city blocks outside the playable square: asphalt aprons continue the streets
    # and rows of buildings + towers fill the horizon (visible, non-solid decoration).
    decor = []
    for (x, z, w, d) in [(-90, 0, 60, 118), (90, 0, 60, 118), (0, -90, 120, 60), (0, 90, 120, 60)]:
        decor.append(deco(x, -0.55, z, w, 1.0, d, 'tex/asphalt_road.etx', (0.70, 0.72, 0.75)))
    rnd = random.Random(2082)
    def skyline_ring(radius, count, hmin, hmax):
        for i in range(count):
            ang = (i + rnd.uniform(-0.25, 0.25)) / count * math.pi * 2
            r = radius + rnd.uniform(-8, 14)
            x = math.sin(ang) * r; z = math.cos(ang) * r
            w = rnd.uniform(10, 22); d = rnd.uniform(10, 22)
            h = rnd.uniform(hmin, hmax)
            shade = 0.60 + rnd.uniform(0, 0.16)
            face = 'tex/facade_panel.etx' if rnd.random() < 0.55 else 'tex/facade_brick.etx'
            decor.append(deco(x, h * 0.5, z, w, h, d, face, (shade, shade + 0.02, shade + 0.05), top='tex/roof_metal.etx'))
            # roof parapet + rooftop plant room / water tank
            decor.append(deco(x, h + 0.55, z, w * 1.03, 1.1, d * 1.03, 'tex/concrete.etx', (0.62, 0.62, 0.60)))
            decor.append(deco(x + rnd.uniform(-w*0.2, w*0.2), h + 1.6, z + rnd.uniform(-d*0.2, d*0.2),
                              w * 0.34, 1.9, d * 0.34, 'tex/concrete.etx', (0.56, 0.56, 0.54), top='tex/roof_metal.etx'))
    skyline_ring(96, 26, 18, 64)
    skyline_ring(150, 30, 30, 110)
    skyline_ring(215, 26, 40, 150)
    # outer industrial belt: low warehouse slabs, tank farms, chimneys and radio masts that
    # fill the gaps between the towers. No mountain backdrop here on purpose: a city block
    # sits in a basin of buildings, not under alpine ridges - the skyline rings above are
    # what closes the horizon (mountains stay on the forest / winter / proving maps).
    for i in range(40):
        ang = (i + rnd.uniform(-0.4, 0.4)) / 40.0 * math.pi * 2
        r = 128 + rnd.uniform(-14, 22)
        x = math.sin(ang) * r; z = math.cos(ang) * r
        w = rnd.uniform(14, 28); d = rnd.uniform(12, 24); h = rnd.uniform(5, 11)
        shade = 0.50 + rnd.uniform(0, 0.12)
        decor.append(deco(x, h * 0.5, z, w, h, d, 'tex/concrete_panel.etx' if rnd.random() < 0.5 else 'tex/facade_panel.etx',
                          (shade, shade + 0.01, shade + 0.03), top='tex/roof_metal.etx'))
        if rnd.random() < 0.45:
            decor.append(deco(x + rnd.uniform(-4, 4), h + 8.0, z + rnd.uniform(-4, 4), 1.8, 16.0, 1.8,
                              'tex/rust.etx', (0.48, 0.43, 0.40)))
        if rnd.random() < 0.35:
            decor.append(deco(x + rnd.uniform(-4, 4), h + 2.0, z + rnd.uniform(-4, 4), 2.0, 4.0, 2.0,
                              'tex/roof_metal.etx', (0.42, 0.44, 0.46)))
    # street lamps around the block: real lamp models with a warm emissive head
    for i in range(16):
        ang = i / 16.0 * math.pi * 2
        x = math.sin(ang) * 72; z = math.cos(ang) * 72
        add_deco(x, 0.0, z, 1.0, 'models/street_lamp.emd', ang + math.pi)
    # street cover: barrier blocks (jersey barriers in concrete, lid from planks)
    for z in (-35,-15,5,25,40):
        boxes.append(wall(-4+ (z%6), 0.6, z, 2.2, 1.2, 4.5, 'tex/concrete.etx',(0.56,0.58,0.60), top='tex/concrete.etx'))
        boxes.append(wall(5-(z%4), 0.6, z+4, 2.2, 1.2, 4.5, 'tex/concrete.etx',(0.50,0.52,0.54), top='tex/concrete.etx'))
    # small park / courthouse square in the middle of the block: raised plaza, trees, benches
    boxes.append(wall(0, 0.12, 0, 16, 0.24, 16, 'tex/concrete_panel.etx', (0.70, 0.70, 0.66)))
    crnd = random.Random(77)
    for i in range(8):
        ang = i / 8.0 * math.pi * 2 + 0.3
        px, pz = math.sin(ang) * 6.2, math.cos(ang) * 6.2
        # low tree pit kerb + a real tree model (no more green cubes)
        boxes.append(wall(px, 0.32, pz, 1.5, 0.16, 1.5, 'tex/concrete.etx', (0.62, 0.62, 0.58)))
        mdl = 'models/tree_broadleaf.emd' if i % 2 else 'models/tree_broadleaf_b.emd'
        add_deco(px, 0.30, pz, 0.85 + crnd.uniform(-0.08, 0.12), mdl, crnd.uniform(0, 6.28))
    # benches and a fountain plinth
    for i in range(4):
        ang = i / 4.0 * math.pi * 2
        boxes.append(wall(math.sin(ang) * 3.2, 0.55, math.cos(ang) * 3.2, 2.4, 0.12, 0.6,
                          'tex/wood_planks.etx', (0.72, 0.58, 0.42), yaw=ang))
        boxes.append(wall(math.sin(ang) * 3.2, 0.30, math.cos(ang) * 3.2, 2.0, 0.36, 0.16,
                          'tex/concrete.etx', (0.60, 0.60, 0.58), yaw=ang))
    boxes.append(wall(0, 0.55, 0, 1.8, 0.9, 1.8, 'tex/concrete.etx', (0.78, 0.78, 0.74), top='tex/concrete.etx'))
    # parked cars along the kerb: actual car models instead of grey boxes
    cr = random.Random(9)
    for cz in (-30, -8, 14, 34):
        add_deco(-24.5, 0.0, cz, 1.0, 'models/car_sedan.emd', 0.04 + cr.uniform(-0.02, 0.02))
        add_deco(24.5, 0.0, cz + 6, 1.0, 'models/car_van.emd' if cz % 3 else 'models/car_truck.emd', math.pi - 0.03)
    # a parked truck near the plaza corner
    add_deco(18.0, 0.0, -30.0, 1.0, 'models/car_truck.emd', 0.6)
    # a few street trees along the sidewalks
    for (tx, tz) in [(-27, -44), (-27, 44), (27, -44), (27, 44), (-50, 30), (50, -30)]:
        add_deco(tx, 0.0, tz, cr.uniform(0.8, 1.1), 'models/tree_broadleaf_b.emd', cr.uniform(0, 6.28))
    props = [([(x,0.5,z),(0.62,1.0,0.62),'models/barrel.emd','tex/metal.etx',12,0,2])
             for x,z in [(-20,-10),(-20,10),(20,-10),(20,10),(0,30)]]
    spawns = [([0,1.7,50], 0.0), ([4,1.7,50], 0.0)]
    targets = []
    boxes, props, wps, spawns, targets = wrap_level(boxes, props, [], spawns, targets,
                                                    ((-60.0, -50.0, -60.0), (60.0, 260.0, 60.0)))
    boxes += decor
    return boxes, props, wps, spawns, targets


def level_forest_mountain():
    """Summer mountain valley: heightfield terrain (rolling hills, northern slope, cliffs),
    dense mixed forest, dirt track, boulders, bunkers. Playable area stays within +-80 m."""
    ter = terrain_forest()
    th = lambda x, z: terrain_sample(ter, x, z)
    boxes = []
    # far apron beyond the terrain mesh (fades into fog), well below the terrain border
    boxes += [deco(0, -6.0, 0, 1400, 1.0, 1400, 'tex/forest_ground.etx', (0.44, 0.52, 0.38))]
    rnd = random.Random(2082)

    # near mountain escarpment along the north edge: large rock masses (ridge + boulder
    # models) seated on the slope so they read as a rock face, not freestanding blocks
    for i in range(14):
        x = -78 + i * 11.6 + rnd.uniform(-3, 3)
        z = -76 + rnd.uniform(-5, 3)
        hb = th(x, z)
        sc = rnd.uniform(0.85, 1.25)
        add_deco(x, hb - 4.2 * sc, z, sc, 'models/mountain_small.emd', rnd.uniform(0, 6.28))
    for i in range(26):
        x = rnd.uniform(-80, 80); z = rnd.uniform(-78, -56)
        hb = th(x, z)
        sc = rnd.uniform(1.6, 3.6)
        add_deco(x, hb - 0.28 * sc, z, sc, 'models/boulder.emd' if i % 2 else 'models/boulder_b.emd', rnd.uniform(0, 6.28))
    # eastern rocky ridge: boulders of varying size climbing the slope
    for i in range(22):
        z = -54 + i * 5.6 + rnd.uniform(-2.5, 2.5)
        x = 74 + rnd.uniform(-5, 5)
        hb = th(x, z)
        sc = rnd.uniform(1.4, 3.2)
        add_deco(x, hb - 0.3 * sc, z, sc, 'models/boulder.emd' if i % 3 else 'models/boulder_b.emd', rnd.uniform(0, 6.28))
    # far mountain ranges outside the terrain mesh: real ridge meshes (jagged radial
    # heightfields) so the horizon is a mountain range, not a skyline of towers
    def peak(x, z, h, scale):
        mdl = 'models/mountain_a.emd' if h > 44 else ('models/mountain_b.emd' if rnd.random() < 0.6 else 'models/mountain_snow.emd')
        add_deco(x, -10.0, z, scale, mdl, rnd.uniform(0, 6.28))
    for i in range(14):
        x = -180 + i * 26 + rnd.uniform(-6, 6)
        peak(x, -150 - rnd.uniform(0, 34), 34 + rnd.randint(0, 34), rnd.uniform(0.9, 1.5))
    for i in range(12):
        z = -140 + i * 26
        h = 28 + rnd.randint(0, 30)
        for sx in (1, -1):
            peak(sx * (152 + rnd.uniform(0, 30)), z, h, rnd.uniform(0.85, 1.4))
    for i in range(12):
        x = -170 + i * 28 + rnd.uniform(-6, 6)
        peak(x, 146 + rnd.uniform(0, 30), 26 + rnd.randint(0, 30), rnd.uniform(0.85, 1.35))
    # second, higher rank behind the first: big ridge meshes (2-3.2x) so the range has depth
    backdrop_mountains(rnd, 250, 22, 60, 110, scale=(1.8, 3.2), y=-14.0)
    # far forest belt all around the valley (ring beyond the playable apron)
    backdrop_forest(rnd, 175, 240, scale=(1.5, 2.9), y=-1.0)
    backdrop_forest(rnd, 215, 160, scale=(1.9, 3.2), y=-1.6)

    # forest: conifers and broadleaf trees as real models (trunk + cone tiers / blob crown
    # + alpha foliage cards), randomly rotated and scaled; denser on the slopes, clearing
    # around spawn and the dirt track.
    placed = 0
    for i in range(300):
        x = rnd.uniform(-80, 80); z = rnd.uniform(-66, 82)
        # keep the spawn meadow and the dirt track clear
        if abs(x) < 10 and z > 26: continue
        if abs(x - 3.0 * math.sin(z * 0.045)) < 6.5: continue
        if placed > 240: break
        sc = rnd.uniform(0.72, 1.5)
        if rnd.random() < 0.58:
            mdl = 'models/tree_conifer.emd' if rnd.random() < 0.6 else 'models/tree_conifer_b.emd'
        else:
            mdl = 'models/tree_broadleaf.emd' if rnd.random() < 0.5 else 'models/tree_broadleaf_b.emd'
        add_deco(x, th(x, z) - 0.03, z, sc, mdl, rnd.uniform(0, 6.28))
        placed += 1
    # a few trees on the far apron beyond the playable valley (silhouette fill)
    for i in range(120):
        ang = rnd.uniform(0, math.pi * 2)
        r = rnd.uniform(84, 140)
        x = math.sin(ang) * r; z = math.cos(ang) * r
        mdls = ('models/tree_conifer.emd', 'models/tree_conifer_b.emd', 'models/tree_broadleaf.emd')
        add_deco(x, terrain_sample(ter, min(max(x, -120), 120), min(max(z, -120), 120)) - 0.05 if abs(x) < 120 and abs(z) < 120 else -1.2,
                 z, rnd.uniform(1.0, 1.9), mdls[i % 3], rnd.uniform(0, 6.28))
    # bushes and low scrub as foliage models
    for i in range(120):
        x = rnd.uniform(-78, 78); z = rnd.uniform(-64, 78)
        if abs(x) < 7 and z > 30: continue
        s = rnd.uniform(0.8, 1.9)
        add_deco(x, th(x, z) - 0.04, z, s, 'models/bush.emd', rnd.uniform(0, 6.28))
    # boulders as displaced-rock models
    for i in range(46):
        x = rnd.uniform(-74, 74); z = rnd.uniform(-60, 74)
        if abs(x) < 6 and z > 30: continue
        s = rnd.uniform(0.9, 2.6)
        add_deco(x, th(x, z) - 0.15 * s, z, s, 'models/boulder.emd' if i % 2 else 'models/boulder_b.emd', rnd.uniform(0, 6.28))
    # fallen logs: real log models (tapered cylinder + end-grain caps + stub branches)
    for i in range(16):
        x = rnd.uniform(-60, 60); z = rnd.uniform(-50, 60)
        if abs(x) < 6 and z > 30: continue
        add_deco(x, th(x, z) + 0.12, z, rnd.uniform(0.7, 1.25), 'models/log.emd', rnd.uniform(0, 6.28))
    # two concrete bunkers on the valley floor (weathered concrete + rusted iron roof)
    for (bx, bz, bw, bd) in [(-14, -10, 8, 6), (16, -28, 6, 8)]:
        hb = th(bx, bz)
        boxes.append(wall(bx, hb + 1.1, bz, bw, 3, bd, 'tex/concrete.etx', (0.62, 0.62, 0.58), top='tex/roof_metal.etx'))
        boxes.append(wall(bx, hb + 2.9, bz, bw * 0.8, 0.5, bd * 0.8, 'tex/rust.etx', (0.60, 0.52, 0.44)))
    # wooden watchtower model on a concrete footing
    wx, wz = -28, -34
    hb = th(wx, wz)
    boxes.append(wall(wx, hb + 0.2, wz, 3.2, 0.4, 3.2, 'tex/concrete.etx', (0.58, 0.58, 0.54)))
    add_deco(wx, hb + 0.25, wz, 1.0, 'models/watchtower.emd', 0.4)

    props = [([(x, th(x, z) + 0.55, z), (0.62, 1.0, 0.62), 'models/barrel.emd', 'tex/metal.etx', 12, 0, 2])
             for x, z in [(-10, -8), (12, -24), (3, 15), (-22, 24), (18, 34)]]
    spawns = [([0.0, th(0, 55) + 1.7, 55.0], 0.0), ([4.0, th(4, 55) + 1.7, 55.0], 0.0)]
    boxes, props, wps, spawns, targets = wrap_level(boxes, props, [], spawns, [], ((-80.0, -50.0, -80.0), (80.0, 260.0, 80.0)))
    return boxes, props, wps, spawns, targets, ter


def level_winter_base():
    # Snow valley heightfield: a flat pad under the base (|x|,|z| <= 46), drifts and a
    # climbing ridge rim outside it. The old flat snow box is gone.
    ter = terrain_winter()
    th = lambda x, z: terrain_sample(ter, x, z)
    boxes = []
    # far snowfield beyond the terrain mesh; invisible walls bound play
    boxes += [deco(0, -6.0, 0, 1200, 1.0, 1200, 'tex/snow_ground.etx', (0.80, 0.86, 0.92))]
    # ice ridges and rock walls ring the valley well outside the playable base: ring of
    # snow-capped ridge models, with a few ice floe slabs for variety
    rnd = random.Random(2082)
    # ridge footprint is ~70 m * scale, so the near ring sits at 150 m (flanks clear of the
    # base at +-50 m) and the far ring beyond 230 m
    for i in range(18):
        ang = i / 18.0 * math.pi * 2 + rnd.uniform(-0.08, 0.08)
        r = 150 + rnd.uniform(0, 24)
        x = math.sin(ang) * r; z = math.cos(ang) * r
        sc = rnd.uniform(0.85, 1.25)
        mdls = ('models/mountain_snow.emd', 'models/mountain_a.emd', 'models/mountain_b.emd')
        add_deco(x, -6.0, z, sc, mdls[i % 3], rnd.uniform(0, 6.28))
    for i in range(20):
        ang = i / 20.0 * math.pi * 2 + rnd.uniform(-0.1, 0.1)
        r = 235 + rnd.uniform(0, 40)
        x = math.sin(ang) * r; z = math.cos(ang) * r
        sc = rnd.uniform(1.3, 2.0)
        add_deco(x, -8.0, z, sc, 'models/mountain_snow.emd' if i % 3 else 'models/mountain_a.emd', rnd.uniform(0, 6.28))
    # third, far rank: very large snow peaks fading into the fog
    backdrop_mountains(random.Random(31337), 420, 20, 150, 260, scale=(2.8, 4.4), y=-22.0)
    # pine belt on the outer slopes (snow-dusted conifers read as a winter tree line)
    backdrop_forest(rnd, 190, 150, scale=(1.2, 2.2), y=-3.0, species=2)
    # distant fuel tanks / antenna masts on the periphery (decor)
    for (x, z) in [(-78, -20), (-78, 26), (78, -30), (76, 18), (10, 84)]:
        boxes.append(deco(x, 3.5, z, 7, 7, 7, 'tex/roof_metal.etx', (0.62, 0.68, 0.74), top='tex/snow.etx'))
        boxes.append(deco(x, 8.0, z, 0.8, 3.0, 0.8, 'tex/roof_metal.etx', (0.56, 0.60, 0.64)))
    # base compound: enterable barracks + hangar + watchtowers — snow-covered roofs and
    # corrugated walls with painted facades so the base stops reading as grey boxes
    for bx,bz in [(-20,10),(20,10)]:
        for side in (-1,1):
            z = bz + side*10
            boxes.append(wall(bx-4,4,z,8,8,1,'tex/facade_panel.etx',(0.80,0.82,0.80)))
            boxes.append(wall(bx+4,4,z,8,8,1,'tex/facade_panel.etx',(0.80,0.82,0.80)))
            boxes.append(wall(bx,7,z,4,2,1,'tex/facade_panel.etx',(0.80,0.82,0.80)))
        boxes.append(wall(bx-10,4,bz,1,8,20,'tex/facade_panel.etx',(0.80,0.82,0.80)))
        boxes.append(wall(bx+10,4,bz,1,8,20,'tex/facade_panel.etx',(0.78,0.80,0.78)))
        boxes.append(wall(bx,8.1,bz,20,0.3,20,'tex/roof_metal.etx',(0.62,0.68,0.74)))
        boxes.append(wall(bx,8.42,bz,20.4,0.28,20.4,'tex/snow.etx',(0.88,0.92,0.96)))
    # hangar
    boxes.append(wall(0,5,-22,26,10,1,'tex/roof_metal.etx',(0.60,0.66,0.70)))
    boxes.append(wall(-13,5,-14,1,10,18,'tex/roof_metal.etx',(0.60,0.66,0.70)))
    boxes.append(wall(13,5,-14,1,10,18,'tex/roof_metal.etx',(0.60,0.66,0.70)))
    boxes.append(wall(0,10,-14,26,0.4,18,'tex/roof_metal.etx',(0.60,0.66,0.70)))
    boxes.append(wall(0,10.42,-14,26.4,0.28,18.4,'tex/snow.etx',(0.86,0.90,0.95)))
    # watchtowers (real models on concrete pads)
    for x in (-32,32):
        boxes.append(wall(x,0.4,-4,3.6,0.8,3.6,'tex/concrete.etx',(0.62,0.66,0.70)))
        add_deco(x, 0.7, -4, 1.0, 'models/watchtower.emd', 0.0 if x < 0 else 1.3)
    # snow-dusted pines around the valley rim + street lamps along the approach road
    prnd = random.Random(555)
    for i in range(46):
        ang = prnd.uniform(0, math.pi * 2)
        r = prnd.uniform(48, 76)
        x = math.sin(ang) * r; z = math.cos(ang) * r
        if abs(x) < 30 and abs(z) < 34: continue
        add_deco(x, th(x, z) - 0.05, z, prnd.uniform(0.8, 1.4), 'models/tree_conifer_b.emd' if i % 2 else 'models/tree_conifer.emd', prnd.uniform(0, 6.28))
    for (lx, lz) in [(-6, 40), (6, 40), (-6, 30), (6, 30), (-14, 18), (14, 18)]:
        add_deco(lx, 0.0, lz, 0.85, 'models/street_lamp.emd', 0.0 if lz > 25 else 1.57)
    # perimeter sandbag/concrete barriers, partially covered with camo netting
    wrnd = random.Random(31)
    for z in range(-40,45,10):
        boxes.append(wall(-38,0.7,z,1.5,1.4,6,'tex/concrete.etx',(0.7,0.72,0.75)))
        boxes.append(wall(38,0.7,z,1.5,1.4,6,'tex/concrete.etx',(0.7,0.72,0.75)))
        if wrnd.random() < 0.6:
            boxes.append(wall(-38, 1.62, z + wrnd.uniform(-1, 1), 2.0, 0.22, 6.2, 'tex/camo_net.etx', (0.62, 0.66, 0.58), yaw=wrnd.uniform(-0.06, 0.06)))
            boxes.append(wall(38, 1.62, z + wrnd.uniform(-1, 1), 2.0, 0.22, 6.2, 'tex/camo_net.etx', (0.62, 0.66, 0.58), yaw=wrnd.uniform(-0.06, 0.06)))
    # low snow-crusted barriers by the gate (winter palette, no warm sand boxes)
    for (sx, sz) in [(-7.5, 36.0), (7.5, 36.0)]:
        boxes.append(wall(sx, 0.40, sz, 2.4, 0.80, 1.0, 'tex/damaged_concrete.etx', (0.66, 0.70, 0.74), yaw=wrnd.uniform(-0.08, 0.08)))
        boxes.append(wall(sx, 0.86, sz, 2.5, 0.12, 1.1, 'tex/snow.etx', (0.88, 0.92, 0.96), yaw=wrnd.uniform(-0.08, 0.08)))
    props = [([(x,0.5,z),(0.62,1.0,0.62),'models/barrel.emd','tex/metal.etx',12,0,2])
             for x,z in [(-8,5),(8,5),(-8,-5),(8,-5),(0,25)]]
    # rock outcrops breaking through the snow on the ridge rim (decor)
    for i in range(18):
        ang = rnd.uniform(0, math.pi * 2)
        r = rnd.uniform(52, 96)
        x = math.sin(ang) * r; z = math.cos(ang) * r
        sz = rnd.uniform(2.5, 6.0)
        boxes.append(deco(x, th(x, z) + sz * 0.25, z, sz, sz * 0.7, sz * 0.8, 'tex/snow_rock.etx', (0.48, 0.52, 0.56)))
    spawns = [([0,1.7,45], 0.0), ([4,1.7,45], 0.0)]
    boxes, props, wps, spawns, targets = wrap_level(boxes, props, [], spawns, [], ((-60.0, -50.0, -60.0), (60.0, 260.0, 60.0)))
    return boxes, props, wps, spawns, targets, ter

# ------------------------------------------------------------------ survival maps (session 17)
def level_downturn():
    """Ruined quarter at dusk (survival). A flat cracked-asphalt square with four blocks of
    half-collapsed houses around a central plaza; the ring of blocks is broken open on the
    compass diagonals so wave enemies can come in from the streets. Enemies enter from the
    outer rim at r=56, four player spawns stand on the plaza corners."""
    boxes = []
    rnd = random.Random(1917)
    boxes += [deco(0, -6.0, 0, 1000, 1.0, 1000, 'tex/asphalt_cracked.etx', (0.30, 0.30, 0.32))]
    boxes += [deco(0, -0.05, 0, 124, 0.1, 124, 'tex/asphalt_road.etx', (0.38, 0.38, 0.40))]
    # four blocks (centres at +-30) with a 10 m cross street between them
    for bx in (-30.0, 30.0):
        for bz in (-30.0, 30.0):
            for i in range(5):
                x = bx + rnd.uniform(-9, 9)
                z = bz + rnd.uniform(-9, 9)
                if abs(x) < 8 or abs(z) < 8: continue
                w = rnd.uniform(6, 9); d = rnd.uniform(6, 9)
                h = rnd.uniform(4.0, 11.0)
                # a half collapsed block: the upper section is missing on some buildings
                wall_tex = rnd.choice(('tex/facade_brick.etx', 'tex/stucco_sand.etx', 'tex/concrete_panel.etx'))
                boxes.append(wall(x, h * 0.5, z, w, h, d, wall_tex, (0.62, 0.56, 0.50), yaw=rnd.uniform(-0.05, 0.05)))
                # rubble and roof edge
                boxes.append(deco(x + rnd.uniform(-w*0.4, w*0.4), 0.3, z + d*0.6, 2.0, 0.6, 1.6, 'tex/concrete.etx', (0.50, 0.48, 0.46), yaw=rnd.uniform(0, 3)))
    # cars, barricades and crates on the cross streets (solid, low)
    for (x, z, yaw) in [(-4, -16, 0.0), (4, 16, 1.57), (-14, 4, 0.2), (12, -4, 1.4)]:
        add_deco(x, 0.0, z, 1.0, 'models/car_sedan.emd' if (x+z) % 2 else 'models/car_van.emd', yaw)
    for (x, z) in [(-3.0, 3.0), (3.0, -3.0), (-5.0, -6.0)]:
        boxes.append(wall(x, 0.6, z, 2.4, 1.2, 0.9, 'tex/damaged_concrete.etx', (0.62, 0.62, 0.62), yaw=rnd.uniform(-0.3, 0.3)))
    for (x, z) in [(6.0, 8.0), (-9.0, -9.0), (10.0, 10.0)]:
        boxes.append(wall(x, 0.5, z, 1.0, 1.0, 1.0, 'tex/crate.etx', (0.70, 0.60, 0.42)))
    # street lamps on the corners of the plaza, a few dead utility poles on the rim
    for (x, z) in [(-12, -12), (12, -12), (-12, 12), (12, 12)]:
        add_deco(x, 0.0, z, 0.85, 'models/street_lamp.emd', 0.7)
    for (x, z) in [(-62, -40), (62, 40), (-40, 62), (40, -62)]:
        add_deco(x, 0.0, z, 1.0, 'models/utility_pole.emd', 0.0)
    # fires and cold dusk silhouettes: tree line and a distant tower block beyond the rim
    backdrop_mountains(random.Random(4242), 300, 14, 90, 170, scale=(2.0, 3.0), y=-12.0)
    enemy_spawns = []
    for i in range(16):
        ang = i / 16.0 * math.pi * 2
        x = math.sin(ang) * 56.0; z = math.cos(ang) * 56.0
        enemy_spawns.append(([round(x, 2), 1.7, round(z, 2)], round(math.atan2(-x, -z), 2)))
    player_spawns = [([-12.0, 1.7, -12.0], 0.78), ([12.0, 1.7, -12.0], -0.78),
                     ([-12.0, 1.7, 12.0], 2.36), ([12.0, 1.7, 12.0], -2.36)]
    spawns = [([0.0, 1.7, 0.0], 0.0)]
    boxes, props, wps, spawns, targets = wrap_level(boxes, [], [], spawns, [],
                                                    ((-66.0, -50.0, -66.0), (66.0, 260.0, 66.0)))
    return boxes, [], wps, spawns, targets, None, enemy_spawns, player_spawns


def level_bakaara():
    """Desert fort (survival). A walled stucco compound 100 m square with a gate in the north
    and south walls, corner towers, a market lane of stalls down the middle and a sand apron
    outside. Enemies stand on the sand at r=58, the four player spawns sit in the corners
    of the compound."""
    boxes = []
    rnd = random.Random(1212)
    boxes += [deco(0, -6.0, 0, 1000, 1.0, 1000, 'tex/sand_ground.etx', (0.90, 0.82, 0.68))]
    boxes += [deco(0, -0.05, 0, 104, 0.1, 104, 'tex/sand_street.etx', (0.84, 0.76, 0.62))]
    W, H = 50.0, 4.2
    T = 1.2
    gate = 6.0   # half-width of the gates in the north and south walls
    def run(x0, z0, x1, z1, gaps):
        # wall segments along one side, cut by gates (gaps = list of centre coordinates)
        if abs(z1 - z0) < 1e-6:
            pts = sorted([x0, x1]); a, b = pts
            cuts = sorted(g for g in gaps)
            segs = []; cur = a
            for g in cuts:
                if g - gate > cur: segs.append((cur, g - gate))
                cur = g + gate
            if b > cur: segs.append((cur, b))
            for (p, q) in segs:
                boxes.append(wall((p + q) * 0.5, H * 0.5, z0, q - p, H, T, 'tex/stucco_sand.etx', (0.88, 0.80, 0.68)))
        else:
            pts = sorted([z0, z1]); a, b = pts
            cuts = sorted(gaps)
            segs = []; cur = a
            for g in cuts:
                if g - gate > cur: segs.append((cur, g - gate))
                cur = g + gate
            if b > cur: segs.append((cur, b))
            for (p, q) in segs:
                boxes.append(wall(x0, H * 0.5, (p + q) * 0.5, T, H, q - p, 'tex/stucco_sand.etx', (0.88, 0.80, 0.68)))
    run(-W, -W, W, -W, [0.0])          # north wall with a gate
    run(-W, W, W, W, [0.0])            # south wall with a gate
    run(-W, -W, -W, W, [])             # west wall, solid
    run(W, -W, W, W, [])               # east wall, solid
    # corner towers (solid, taller than the walls)
    for (x, z) in [(-W, -W), (W, -W), (-W, W), (W, W)]:
        boxes.append(wall(x, 4.5, z, 5.0, 9.0, 5.0, 'tex/stucco_white.etx', (0.92, 0.88, 0.78)))
        add_deco(x, 0.0, z, 1.0, 'models/minaret.emd' if (x + z) > 0 else 'models/watchtower.emd', rnd.uniform(0, 6.28))
    # market lane: stalls (awnings over counters) and crates down the middle, open to the gates
    for z in (-26.0, -14.0, 14.0, 26.0):
        boxes.append(wall(-8.0, 0.9, z, 4.0, 1.8, 2.0, 'tex/wood.etx', (0.62, 0.48, 0.34)))
        boxes.append(wall(8.0, 0.9, z, 4.0, 1.8, 2.0, 'tex/wood.etx', (0.62, 0.48, 0.34)))
        boxes.append(wall(-8.0, 2.6, z, 4.4, 0.18, 2.6, 'tex/awning_red.etx', (0.95, 0.72, 0.62)))
        boxes.append(wall(8.0, 2.6, z, 4.4, 0.18, 2.6, 'tex/awning_green.etx', (0.72, 0.88, 0.70)))
    for (x, z) in [(-3.0, -6.0), (3.0, 6.0), (-4.0, 18.0), (4.5, -20.0), (0.0, 34.0)]:
        boxes.append(wall(x, 0.5, z, 1.0, 1.0, 1.0, 'tex/crate.etx', (0.70, 0.60, 0.42), yaw=rnd.uniform(0, 1.0)))
    for (x, z) in [(-20.0, -40.0), (20.0, 40.0), (-40.0, 20.0), (42.0, -10.0)]:
        add_deco(x, 0.0, z, 1.0, 'models/tree_palm_a.emd', rnd.uniform(0, 6.28))
    add_deco(-20.0, 0.0, 10.0, 1.0, 'models/jeep.emd', 1.2)
    add_deco(22.0, 0.0, -36.0, 1.0, 'models/barrel.emd', 0.0)
    # distant dune range and minarets beyond the apron
    backdrop_mountains(random.Random(515), 300, 16, 70, 140, scale=(2.0, 3.0), y=-14.0)
    enemy_spawns = []
    for i in range(16):
        ang = i / 16.0 * math.pi * 2 + 0.2
        x = math.sin(ang) * 58.0; z = math.cos(ang) * 58.0
        enemy_spawns.append(([round(x, 2), 1.7, round(z, 2)], round(math.atan2(-x, -z), 2)))
    player_spawns = [([-40.0, 1.7, -40.0], 0.78), ([40.0, 1.7, -40.0], -0.78),
                     ([-40.0, 1.7, 40.0], 2.36), ([40.0, 1.7, 40.0], -2.36)]
    spawns = [([0.0, 1.7, 0.0], 0.0)]
    boxes, props, wps, spawns, targets = wrap_level(boxes, [], [], spawns, [],
                                                    ((-66.0, -50.0, -66.0), (66.0, 260.0, 66.0)))
    return boxes, [], wps, spawns, targets, None, enemy_spawns, player_spawns


# ------------------------------------------------------------------ arab town level
def terrain_dune_none():
    return None


def level_arab_town():
    """Arab old town: the biggest level in the game and the survival playground.

    Layout (x east+, z south+; the playable square is 132 x 132 m):
      * Great mosque (NW) with a zellige dome, two small domes and a minaret; enterable hall
        with piers, a kilim floor and a painted mihrab.
      * Covered bazaar (N) with an arcade portal, market stalls and two roof domes.
      * Two-storey pharmacy/shop block and the rose-pink fort house (NE/E) — both enterable.
      * Central plaza + paved courtyard with a fountain, palms, a parked jeep and market
        props; a second sand courtyard (SW) with a well.
      * Long narrow east lane (4 m) between the courtyard and the east blocks.
      * Cafe with a green canvas awning over a terrace (SE) and a garage with an open front
        (S) housing a desert pickup.
      * A sunken concrete canal/ditch (2 m deep) crossing the south side, crossed by a stone
        bridge and a plank bridge, with a staircase down at the east end, and a dark service
        tunnel that runs from the canal back under the shops to a stairwell in the SW courtyard.
      * A ring of non-enterable town houses closes the skyline; dunes + far town silhouettes
        fill the horizon outside the invisible boundary walls.
    Four player spawns are spread across the map for the coop survival mode.
    """
    boxes = []
    props = []

    # ---- small construction helpers -------------------------------------------------
    def slab(x, z, w, d, y0, y1, tex, color=(0.86, 0.84, 0.80), top='', mat=0, yaw=0.0, solid=1):
        boxes.append(wall(x, (y0 + y1) * 0.5, z, w, y1 - y0, d, tex, color, mat, solid, True, yaw, top))

    def deco_box(x, y, z, sx, sy, sz, tex, color=(0.9, 0.88, 0.84), yaw=0.0):
        boxes.append(deco(x, y, z, sx, sy, sz, tex, color, yaw))

    def add_house(bx, bz, w, d, h, fac_tex, wall_tex, color, doors=(), roof_tex='tex/roof_flat.etx',
                  floor_tex='tex/ground_tiles.etx', floor_y=0.12, roof_col=(0.92, 0.88, 0.80),
                  parapet=True, teeth=False, roof_slab=True, thick=0.5, partitions=(), tint_top=0.95):
        """One enterable building: perimeter walls with door gaps (+lintels), interior floor,
        roof slab with an optional crenellated parapet and interior partition walls.

        doors: list of (side, at, width, height) where side in 'n','s','e','w' and `at` is
        the coordinate along that side where the opening is centred.
        partitions: list of (axis, at, from, to, gap_at, gap_w) interior partition walls.
        """
        x0, x1 = bx - w * 0.5, bx + w * 0.5
        z0, z1 = bz - d * 0.5, bz + d * 0.5
        by_side = {'n': [], 's': [], 'e': [], 'w': []}
        for dd in doors:
            by_side[dd[0]].append(dd)
        def hwall(side):
            """Horizontal (X-running) wall on the north ('n') or south ('s') side."""
            z = z0 + thick * 0.5 if side == 'n' else z1 - thick * 0.5
            segs = [(x0, x1)]
            for (_s, at, dw, dh) in by_side[side]:
                new = []
                for (a, b) in segs:
                    dl, dr = at - dw * 0.5, at + dw * 0.5
                    if dr <= a or dl >= b:
                        new.append((a, b)); continue
                    if dl - a > 0.05: new.append((a, dl))
                    if b - dr > 0.05: new.append((dr, b))
                    # lintel over the opening
                    slab(at, z, dw, thick, dh, h, wall_tex, color)
                segs = new
            for (a, b) in segs:
                slab((a + b) * 0.5, z, b - a, thick, 0.0, h, fac_tex, color)
        def vwall(side):
            """Vertical (Z-running) wall on the west ('w') or east ('e') side."""
            x = x0 + thick * 0.5 if side == 'w' else x1 - thick * 0.5
            segs = [(z0 + thick, z1 - thick)]
            for (_s, at, dw, dh) in by_side[side]:
                new = []
                for (a, b) in segs:
                    dl, dr = at - dw * 0.5, at + dw * 0.5
                    if dr <= a or dl >= b:
                        new.append((a, b)); continue
                    if dl - a > 0.05: new.append((a, dl))
                    if b - dr > 0.05: new.append((dr, b))
                    slab(x, at, thick, dw, dh, h, wall_tex, color)
                segs = new
            for (a, b) in segs:
                slab(x, (a + b) * 0.5, thick, b - a, 0.0, h, fac_tex, color)
        hwall('n'); hwall('s'); vwall('w'); vwall('e')
        # interior floor (top at floor_y)
        slab(bx, bz, w - 2 * thick + 0.02, d - 2 * thick + 0.02, 0.0, floor_y, floor_tex,
             (0.86, 0.82, 0.74), top=floor_tex)
        # interior partitions with a doorway gap
        for (axis, at, fa, fb, gap_at, gap_w) in partitions:
            if axis == 'x':           # wall running along Z at x = at
                segs = [(fa, fb)]
                for (a, b) in segs:
                    dl, dr = gap_at - gap_w * 0.5, gap_at + gap_w * 0.5
                    if dl > a + 0.05: slab(at, (a + dl) * 0.5, 0.35, dl - a, floor_y, h - 0.35, wall_tex, color)
                    if b > dr + 0.05: slab(at, (dr + b) * 0.5, 0.35, b - dr, floor_y, h - 0.35, wall_tex, color)
                    slab(at, gap_at, 0.35, gap_w, 2.25, h - 0.35, wall_tex, color)
            else:                     # wall running along X at z = at
                dl, dr = gap_at - gap_w * 0.5, gap_at + gap_w * 0.5
                if dl > fa + 0.05: slab((fa + dl) * 0.5, at, dl - fa, 0.35, floor_y, h - 0.35, wall_tex, color)
                if fb > dr + 0.05: slab((dr + fb) * 0.5, at, fb - dr, 0.35, floor_y, h - 0.35, wall_tex, color)
                slab(gap_at, at, gap_w, 0.35, 2.25, h - 0.35, wall_tex, color)
        # roof slab: top face carries the roof material
        if roof_slab:
            ry1 = h + 0.08
            slab(bx, bz, w + 0.3, d + 0.3, h - 0.28, ry1, roof_tex, roof_col, top=roof_tex)
        ry = (h + 0.08) if roof_slab else h
        if parapet:
            ph = 0.78
            pw = 0.34
            slab(bx, z0 - 0.02, w + 0.34, pw, ry, ry + ph, wall_tex, color)
            slab(bx, z1 + 0.02, w + 0.34, pw, ry, ry + ph, wall_tex, color)
            slab(x0 - 0.02, bz, pw, d + 0.34, ry, ry + ph, wall_tex, color)
            slab(x1 + 0.02, bz, pw, d + 0.34, ry, ry + ph, wall_tex, color)
            if teeth:
                step = 1.35
                n = int(w / step)
                for i in range(n + 1):
                    tx = x0 + (w * i / max(1, n))
                    slab(tx, z0 - 0.02, 0.55, pw + 0.04, ry + ph, ry + ph + 0.42, wall_tex, color)
                    slab(tx, z1 + 0.02, 0.55, pw + 0.04, ry + ph, ry + ph + 0.42, wall_tex, color)
                n = int(d / step)
                for i in range(n + 1):
                    tz = z0 + (d * i / max(1, n))
                    slab(x0 - 0.02, tz, pw + 0.04, 0.55, ry + ph, ry + ph + 0.42, wall_tex, color)
                    slab(x1 + 0.02, tz, pw + 0.04, 0.55, ry + ph, ry + ph + 0.42, wall_tex, color)
        return dict(x0=x0, x1=x1, z0=z0, z1=z1, roof=ry, h=h)

    SAND = (0.96, 0.90, 0.78)
    WHT = (0.97, 0.95, 0.90)
    ROSE = (0.98, 0.93, 0.88)
    DARK_C = (0.52, 0.50, 0.47)
    STONE = (0.88, 0.85, 0.78)
    T_FAC = 'tex/facade_arab_sand.etx'
    T_FACW = 'tex/facade_arab_white.etx'
    T_FACR = 'tex/facade_arab_rose.etx'
    T_ST = 'tex/stucco_sand.etx'
    T_STW = 'tex/stucco_white.etx'

    # ---- ground: sand base cut around the sunken canal and the service tunnel ---------
    # (x [-66..66], z [-66..66]; the canal corridor is z 11..15, the tunnel runs under
    #  courtyard B between x -28 and -8)
    boxes.append(wall(0.0, -0.25, -27.5, 132.0, 0.5, 77.0, 'tex/sand_street.etx', (0.94, 0.88, 0.76), 0, 1, True, 0.0, ''))
    boxes.append(wall(0.0, -0.25, 40.5, 132.0, 0.5, 51.0, 'tex/sand_street.etx', (0.94, 0.88, 0.76), 0, 1, True, 0.0, ''))
    boxes.append(wall(-47.0, -0.25, 13.0, 38.0, 0.5, 4.0, 'tex/sand_street.etx', (0.94, 0.88, 0.76), 0, 1, True, 0.0, ''))
    boxes.append(wall(59.0, -0.25, 13.0, 14.0, 0.5, 4.0, 'tex/sand_street.etx', (0.94, 0.88, 0.76), 0, 1, True, 0.0, ''))

    # ---- paved areas (thin slabs, slightly proud of the sand) -------------------------
    TILES = 'tex/ground_tiles.etx'
    # central plaza x[-8..8] z[-8..10]
    slab(0, 1.0, 16.0, 18.0, 0.0, 0.07, TILES, (0.92, 0.88, 0.80))
    # east courtyard x[8..26] z[-8..10]
    slab(17, 1.0, 18.0, 18.0, 0.0, 0.06, TILES, (0.90, 0.86, 0.78))
    # market street x[-52..56] z[-12..-8]
    slab(2, -10.0, 108.0, 4.0, 0.0, 0.04, 'tex/sand_street.etx', (0.90, 0.85, 0.74))
    # south lane x[-24..34] z[30..34]
    slab(5, 32.0, 58.0, 4.0, 0.0, 0.04, 'tex/sand_street.etx', (0.90, 0.85, 0.74))
    # east lane x[26..30] z[-52..34]
    slab(28, -9.0, 4.0, 86.0, 0.0, 0.05, 'tex/sand_street.etx', (0.88, 0.83, 0.72))
    # west lane x[-38..-34] z[-12..10]
    slab(-36, -1.0, 4.0, 22.0, 0.0, 0.04, 'tex/sand_street.etx', (0.88, 0.83, 0.72))
    # mosque forecourt x[-56..-22] z[-28..-12]
    slab(-39, -20.0, 34.0, 16.0, 0.0, 0.05, TILES, (0.92, 0.88, 0.80))
    # bazaar apron x[-20..0] z[-34..-12]
    slab(-10, -23.0, 20.0, 22.0, 0.0, 0.045, 'tex/sand_street.etx', (0.90, 0.85, 0.74))

    # ---- courtyard B (SW): sand courtyard with the stairwell to the service tunnel -----
    CBX0, CBX1, CBZ0, CBZ1 = -34.0, -12.0, 10.0, 30.0
    CB_SLAB = (0.0, 0.06)
    SHX0, SHX1, SHZ0, SHZ1 = -28.0, -24.0, 11.45, 14.55      # stairwell opening
    # slab pieces around the stairwell opening
    slab((CBX0 + CBX1) * 0.5, (CBZ0 + SHZ0) * 0.5 + 0.005, CBX1 - CBX0, SHZ0 - CBZ0, 0.0, 0.06, 'tex/sand_ground.etx', (0.93, 0.88, 0.78))
    slab((CBX0 + CBX1) * 0.5, (SHZ1 + CBZ1) * 0.5, CBX1 - CBX0, CBZ1 - SHZ1, 0.0, 0.06, 'tex/sand_ground.etx', (0.93, 0.88, 0.78))
    slab((CBX0 + SHX0) * 0.5, (SHZ0 + SHZ1) * 0.5, SHX0 - CBX0, SHZ1 - SHZ0, 0.0, 0.06, 'tex/sand_ground.etx', (0.93, 0.88, 0.78))
    slab((SHX1 + CBX1) * 0.5, (SHZ0 + SHZ1) * 0.5, CBX1 - SHX1, SHZ1 - SHZ0, 0.0, 0.06, 'tex/sand_ground.etx', (0.93, 0.88, 0.78))
    # low parapet around the stairwell so the drop is visible and guarded on three sides
    slab(SHX0 - 0.1, (SHZ0 + SHZ1) * 0.5, 0.24, SHZ1 - SHZ0 + 0.5, 0.06, 0.62, T_ST, STONE)
    slab(((SHX0 + SHX1) * 0.5) + ((SHX1 - SHX0) * 0.5) - 0.06, SHZ0 - 0.1, 0.24, 0.24, 0.06, 0.62, T_ST, STONE)

    # ---- the sunken canal / service tunnel --------------------------------------------
    TUN_Z0, TUN_Z1 = 11.45, 14.55       # inner width 3.1 m
    TUN_FLOOR = -2.05
    CAN_X0, CAN_X1 = -8.0, 52.0
    # tunnel segment x[-28..-8]: floor, walls, ceiling ribs, dark concrete
    slab(-18.0, (TUN_Z0 + TUN_Z1) * 0.5, 20.0, 3.3, TUN_FLOOR - 0.2, TUN_FLOOR, 'tex/asphalt_cracked.etx', (0.62, 0.60, 0.56))
    slab(-18.0, TUN_Z0 - 0.16, 20.0, 0.32, TUN_FLOOR, 0.0, 'tex/concrete.etx', DARK_C)
    slab(-18.0, TUN_Z1 + 0.16, 20.0, 0.32, TUN_FLOOR, 0.0, 'tex/concrete.etx', DARK_C)
    for rx in (-25.0, -21.0, -17.0, -13.0, -9.0):
        slab(rx, TUN_Z0 - 0.10, 0.34, 0.34, TUN_FLOOR, 0.0, 'tex/concrete.etx', (0.46, 0.44, 0.41))   # pilaster
        slab(rx, TUN_Z1 + 0.10, 0.34, 0.34, TUN_FLOOR, 0.0, 'tex/concrete.etx', (0.46, 0.44, 0.41))
        slab(rx, (TUN_Z0 + TUN_Z1) * 0.5, 0.10, 3.3, 0.0, 0.02, 'tex/concrete.etx', (0.44, 0.42, 0.40))   # ceiling rib
    # cover slab over the canal approach x[-12..-8] (the lintel of the tunnel mouth)
    slab(-10.0, 13.0, 4.1, 4.2, 0.0, 0.10, 'tex/concrete.etx', (0.68, 0.66, 0.60), top='tex/sand_street.etx')
    # the tunnel mouth into the open canal (x=-8): a dark concrete header
    slab(-8.0, 13.0, 0.4, 4.4, 0.0, 0.28, 'tex/concrete.etx', DARK_C)
    # canal x[-8..52] open: floor, walls, west/east end walls
    slab((CAN_X0 + CAN_X1) * 0.5, 13.0, CAN_X1 - CAN_X0, 4.4, TUN_FLOOR - 0.25, TUN_FLOOR, 'tex/asphalt_cracked.etx', (0.66, 0.63, 0.58))
    # north wall of the canal, split around the two bridge piers (bridges sit on top)
    slab((CAN_X0 + CAN_X1) * 0.5, 11.0 - 0.16 + 0.0, CAN_X1 - CAN_X0, 0.34, TUN_FLOOR, 0.0, 'tex/concrete.etx', DARK_C)
    slab((CAN_X0 + CAN_X1) * 0.5, 15.0 + 0.16, CAN_X1 - CAN_X0, 0.34, TUN_FLOOR, 0.0, 'tex/concrete.etx', DARK_C)
    slab(CAN_X0 + 0.2, 13.0, 0.4, 4.6, TUN_FLOOR, 0.30, 'tex/concrete.etx', DARK_C)          # west end wall
    slab(CAN_X1 - 0.2, 13.0, 0.4, 4.6, TUN_FLOOR, 0.0, 'tex/concrete.etx', DARK_C)           # east end wall
    # stone bridge (east lane crosses here at x 26..30): slab + low parapets
    slab(28.0, 13.0, 4.4, 5.4, -0.26, 0.05, 'tex/concrete_panel.etx', (0.82, 0.78, 0.70))
    slab(28.0, 10.45, 4.4, 0.24, 0.05, 0.58, T_ST, STONE)
    slab(28.0, 15.55, 4.4, 0.24, 0.05, 0.58, T_ST, STONE)
    # wooden plank bridge (x -2..2): planks + two stringers
    for i in range(9):
        px = -2.0 + i * 0.5
        slab(px, 13.0, 0.44, 4.9, -0.05, 0.06 + (0.0 if i % 2 else 0.015), 'tex/wood_planks.etx', (0.80, 0.70, 0.56), yaw=0.0)
    slab(-1.75, 13.0, 0.16, 5.2, -0.28, -0.04, 'tex/wood.etx', (0.60, 0.52, 0.42))
    slab(1.75, 13.0, 0.16, 5.2, -0.28, -0.04, 'tex/wood.etx', (0.60, 0.52, 0.42))
    # staircase down into the canal at the east end (north side, x 46..52)
    for i in range(5):
        sx = 51.3 - i * 0.62
        top = -0.42 * (i + 1)
        slab(sx, 12.05, 0.64, 1.5, TUN_FLOOR, top, 'tex/concrete.etx', (0.70, 0.67, 0.62), top='tex/concrete.etx')
    # shallow stagnant water in the low part of the canal (visual only)
    deco_box(2.0, TUN_FLOOR + 0.012, 13.4, 15.0, 0.024, 2.2, 'tex/water_dark.etx', (0.58, 0.66, 0.66))
    deco_box(38.0, TUN_FLOOR + 0.012, 12.4, 6.0, 0.024, 1.2, 'tex/water_dark.etx', (0.56, 0.64, 0.64))
    # debris in the canal: crates, pallets, a half-buried slab and broken pipes
    deco_box(-4.0, TUN_FLOOR + 0.42, 12.4, 1.15, 0.84, 1.15, 'tex/crate.etx', (0.78, 0.68, 0.54), yaw=0.18)
    deco_box(-2.6, TUN_FLOOR + 0.34, 12.2, 0.95, 0.68, 0.95, 'tex/crate.etx', (0.70, 0.62, 0.50), yaw=-0.3)
    deco_box(30.0, TUN_FLOOR + 0.10, 13.8, 2.6, 0.22, 1.4, 'tex/damaged_concrete.etx', (0.60, 0.58, 0.54), yaw=0.26)
    deco_box(16.0, TUN_FLOOR + 0.14, 12.6, 1.25, 0.08, 0.9, 'tex/wood_planks.etx', (0.70, 0.60, 0.46), yaw=-0.14)
    deco_box(42.0, TUN_FLOOR + 0.16, 14.0, 1.25, 0.08, 0.9, 'tex/wood_planks.etx', (0.66, 0.58, 0.44), yaw=0.4)
    # rubble at the base of the canal walls
    for (rx, rz, rs) in ((6.5, 11.9, 0.7), (12.0, 14.3, 0.55), (22.0, 12.0, 0.6), (34.5, 14.2, 0.66), (44.0, 11.8, 0.5)):
        deco_box(rx, TUN_FLOOR + rs * 0.4, rz, rs * 2.0, rs * 0.8, rs * 1.5, 'tex/gravel.etx', (0.78, 0.72, 0.62), yaw=rx)

    # ---- stairwell inside the shaft (x -28..-24) -------------------------------------
    # 6 steps descending WESTWARD along the north strip of the shaft (z 11.6..13.5)
    for i in range(6):
        sx = SHX1 - 0.30 - i * 0.60
        top = 0.06 - 0.36 * (i + 1)
        slab(sx, 12.55, 0.62, 1.95, TUN_FLOOR, top, 'tex/concrete.etx', (0.66, 0.63, 0.58), top='tex/concrete.etx')
    # shaft walls down to the tunnel floor
    slab(SHX0 - 0.15, 13.0, 0.30, 3.8, TUN_FLOOR - 0.2, 0.06, 'tex/concrete.etx', DARK_C)
    slab((SHX0 + SHX1) * 0.5, SHZ0 - 0.15, SHX1 - SHX0 + 0.3, 0.30, TUN_FLOOR - 0.2, 0.06, 'tex/concrete.etx', DARK_C)
    slab((SHX0 + SHX1) * 0.5, SHZ1 + 0.15, SHX1 - SHX0 + 0.3, 0.30, TUN_FLOOR - 0.2, 0.06, 'tex/concrete.etx', DARK_C)
    # shaft floor
    slab((SHX0 + SHX1) * 0.5, 13.0, SHX1 - SHX0 + 0.2, 3.3, TUN_FLOOR - 0.2, TUN_FLOOR, 'tex/asphalt_cracked.etx', (0.62, 0.60, 0.56))
    # a wall lamp bracket + crates in the tunnel for scale and cover
    deco_box(-14.0, TUN_FLOOR + 0.42, 14.1, 1.1, 0.84, 1.1, 'tex/crate.etx', (0.74, 0.66, 0.52), yaw=0.1)
    deco_box(-19.5, TUN_FLOOR + 0.30, 12.1, 0.9, 0.60, 0.9, 'tex/crate.etx', (0.70, 0.62, 0.48), yaw=-0.22)
    deco_box(-22.0, TUN_FLOOR + 0.16, 13.0, 2.2, 0.32, 1.0, 'tex/damaged_concrete.etx', (0.55, 0.53, 0.50), yaw=0.08)

    # ---- the great mosque (NW): x[-54..-24] z[-54..-28], h 7.4 -------------------------
    mq = add_house(-39.0, -41.0, 30.0, 26.0, 7.4, T_FAC, T_ST, SAND,
                   doors=[('s', -39.0, 3.6, 4.4), ('e', -44.0, 1.9, 2.6)],
                   roof_tex='tex/roof_flat.etx', floor_tex=TILES, floor_y=0.14,
                   roof_col=(0.90, 0.86, 0.78), parapet=True, teeth=True, thick=0.6)
    # mihrab niche on the west wall (inset panel) + minbar steps + prayer carpets + piers
    deco_box(-53.62, 2.6, -41.0, 0.10, 3.4, 2.4, 'tex/sign_weave.etx', (0.96, 0.90, 0.80))
    for i in range(4):
        slab(-52.4 + i * 0.55, -44.6, 0.55, 2.2, 0.14 + (i + 0) * 0.42, 0.14 + (i + 1) * 0.42, 'tex/wood.etx', (0.72, 0.62, 0.48), top='tex/wood_planks.etx')
    for i, (kx, kz) in enumerate(((-46, -37), (-46, -45), (-39, -37), (-39, -45), (-32, -37), (-32, -45))):
        slab(kx, kz, 0.9, 0.9, 0.14, 6.9, T_STW, (0.96, 0.94, 0.88), top=T_STW)
        slab(kx, kz, 1.14, 1.14, 0.14, 0.72, T_ST, (0.92, 0.88, 0.82))        # pier base
        slab(kx, kz, 1.14, 1.14, 6.5, 6.9, T_STW, (0.94, 0.92, 0.86))         # capital
    for i, rz in enumerate((-36.0, -41.0, -46.0)):
        deco_box(-50.0, 0.17, rz, 3.2, 0.05, 4.6, 'tex/kilim.etx', (0.90, 0.84, 0.74))
        deco_box(-35.5, 0.17, rz, 3.2, 0.05, 4.6, 'tex/kilim.etx', (0.90, 0.84, 0.74))
    # south entrance steps
    slab(-39.0, -27.4, 5.0, 1.0, 0.0, 0.08, T_ST, STONE)
    deco_box(-39.0, 3.15, -27.86, 3.9, 0.75, 0.14, 'tex/sign_teal.etx', (0.96, 0.94, 0.88))
    # domes on the roof: main zellige dome + two smaller ones, plus the minaret
    add_deco(-42.0, 7.5, -41.0, 1.0, 'models/dome_big.emd', 0.0)
    add_deco(-31.5, 7.5, -35.5, 0.62, 'models/dome_big.emd', 0.7)
    add_deco(-31.5, 7.5, -47.5, 0.62, 'models/dome_big.emd', 1.9)
    add_deco(-23.2, 0.0, -52.4, 1.0, 'models/minaret.emd', 0.0)
    # courtyard ablution basin (octagonal) in the forecourt
    slab(-39.0, -20.5, 3.6, 3.6, 0.05, 0.55, T_ST, (0.90, 0.86, 0.78), top='tex/water_dark.etx')
    slab(-39.0, -20.5, 2.6, 2.6, 0.05, 0.62, 'tex/water_dark.etx', (0.62, 0.70, 0.70))
    # arcade of three arches along the forecourt west side
    for i in range(3):
        add_deco(-55.6, 0.0, -24.5 + i * 4.6, 0.85, 'models/arch_gate.emd', math.pi * 0.5)

    # ---- bazaar (N): x[-18..-2] z[-52..-34], h 4.9 ------------------------------------
    bz_h = add_house(-10.0, -43.0, 16.0, 18.0, 4.9, T_FAC, T_ST, SAND,
                     doors=[('s', -10.0, 4.6, 4.0), ('e', -47.0, 1.9, 2.6), ('w', -40.0, 1.9, 2.6)],
                     roof_tex='tex/roof_flat.etx', floor_tex=TILES, floor_y=0.10,
                     roof_col=(0.88, 0.84, 0.76), parapet=True, teeth=False)
    add_deco(-10.0, 0.0, -33.5, 1.0, 'models/arch_gate.emd', 0.0)             # portal in front of the door
    add_deco(-10.0, 4.95, -39.0, 0.5, 'models/dome_big.emd', 0.0)
    add_deco(-10.0, 4.95, -47.0, 0.42, 'models/dome_big.emd', 1.1)
    # interior: back room partition with a gap, market stalls (counters + crates + cloth)
    for (sx, sz, sw, sd, sh) in ((-14.0, -40.5, 2.4, 1.1, 0.95), (-9.6, -40.5, 2.4, 1.1, 0.95),
                                 (-5.6, -43.5, 1.2, 2.6, 0.95), (-14.5, -45.5, 2.2, 1.1, 0.9)):
        slab(sx, sz, sw, sd, 0.10, 0.10 + sh, 'tex/wood_planks.etx', (0.76, 0.66, 0.50), top='tex/wood_planks.etx')
    deco_box(-14.0, 1.52, -40.5, 1.7, 0.9, 0.85, 'tex/crate.etx', (0.86, 0.76, 0.60), yaw=0.2)
    deco_box(-9.6, 1.50, -40.5, 1.5, 0.85, 0.9, 'tex/crate.etx', (0.80, 0.70, 0.56), yaw=-0.15)
    deco_box(-5.6, 1.48, -43.5, 0.9, 0.8, 1.9, 'tex/crate.etx', (0.84, 0.74, 0.58), yaw=0.05)
    # hanging cloth strips and a striped kilim banner across the hall
    for i, (bx_, tex, col) in enumerate(((-13.0, 'tex/awning_green.etx', (0.86, 0.90, 0.80)),
                                         (-8.0, 'tex/kilim.etx', (0.92, 0.86, 0.76)),
                                         (-4.0, 'tex/awning_red.etx', (0.92, 0.86, 0.82)))):
        deco_box(bx_, 3.55, -37.6, 2.6, 1.5, 0.06, tex, col)
    # shop signs on the bazaar facade + on the east wall along the lane
    deco_box(-14.6, 3.65, -33.84, 2.0, 0.7, 0.12, 'tex/sign_cream.etx', (0.96, 0.94, 0.88))
    deco_box(-5.4, 3.65, -33.84, 2.0, 0.7, 0.12, 'tex/sign_teal.etx', (0.96, 0.94, 0.88))
    deco_box(-1.86, 3.35, -42.0, 0.12, 0.7, 2.2, 'tex/sign_weave.etx', (0.94, 0.90, 0.84))

    # ---- pharmacy / two-storey shop block (E): x[30..48] z[-30..-14], h 6.9 -------------
    ph = add_house(39.0, -22.0, 18.0, 16.0, 6.9, T_FACW, T_STW, WHT,
                   doors=[('w', -19.0, 2.0, 2.5), ('n', 36.0, 1.8, 2.4)],
                   roof_tex='tex/roof_flat.etx', floor_tex=TILES, floor_y=0.12,
                   roof_col=(0.94, 0.90, 0.82), parapet=True, teeth=False)
    # mezzanine floor + stair of 7 steps along the west interior wall
    slab(41.0, -24.5, 11.4, 6.6, 3.36, 3.62, 'tex/wood_planks.etx', (0.80, 0.72, 0.56), top='tex/wood_planks.etx')
    for i in range(7):
        slab(31.4, -17.2 - i * 0.52, 2.0, 0.54, 0.12, 0.12 + 0.50 * (i + 1), 'tex/wood_planks.etx', (0.78, 0.68, 0.52), top='tex/wood_planks.etx')
    # shop interior: shelves along the north wall, counter, crates
    slab(42.0, -29.0, 9.0, 0.6, 0.12, 2.7, 'tex/wood.etx', (0.72, 0.62, 0.48), top='tex/wood_planks.etx')
    for sy in (0.75, 1.45, 2.15):
        deco_box(42.0, sy, -29.05, 8.6, 0.06, 0.72, 'tex/wood_planks.etx', (0.78, 0.68, 0.52))
        for k in range(7):
            deco_box(38.6 + k * 1.15, sy + 0.22, -29.02, 0.34, 0.38, 0.4, 'tex/crate.etx', (0.86 + 0.04 * (k % 3), 0.76, 0.60))
    slab(38.5, -21.0, 0.9, 3.2, 0.12, 1.12, 'tex/metal_painted.etx', (0.72, 0.82, 0.78), top='tex/wood_planks.etx')
    deco_box(38.5, 1.24, -21.2, 0.5, 0.24, 0.7, 'tex/crate.etx', (0.84, 0.74, 0.58), yaw=0.1)
    # shop sign over the west door, facing the lane
    deco_box(29.88, 3.30, -19.0, 0.10, 0.82, 2.6, 'tex/sign_teal.etx', (0.96, 0.94, 0.88))
    # roof dressing: dish, aerial, AC unit
    add_deco(33.5, 7.05, -27.5, 1.0, 'models/sat_dish.emd', 0.6)
    add_deco(44.0, 7.05, -16.5, 0.9, 'models/antenna.emd', 0.3)
    add_deco(46.4, 7.05, -27.0, 1.0, 'models/ac_unit.emd', math.pi * 0.5)
    add_deco(31.0, 7.05, -15.4, 0.9, 'models/ac_unit.emd', 0.0)

    # ---- rose fort house (NE): x[30..48] z[-54..-36], h 6.2 with crenellations ---------
    pf = add_house(39.0, -45.0, 18.0, 18.0, 6.2, T_FACR, T_ST, ROSE,
                   doors=[('s', 34.0, 1.9, 2.5), ('w', -49.0, 1.8, 2.4)],
                   roof_tex='tex/roof_flat.etx', floor_tex=TILES, floor_y=0.12,
                   roof_col=(0.90, 0.80, 0.72), parapet=True, teeth=True,
                   partitions=[('x', 39.0, -53.6, -36.4, -44.0, 2.2)])
    deco_box(34.0, 3.30, -35.86, 2.2, 1.9, 0.12, 'tex/shutter.etx', (0.86, 0.90, 0.88))     # shutter over the door
    deco_box(30.0 - 0.08, 3.4, -44.0, 0.10, 2.2, 2.6, 'tex/shutter.etx', (0.86, 0.90, 0.88))
    # corner stair tower with its own crenellations
    slab(31.5, -51.5, 3.4, 3.4, 0.0, 8.4, T_FACR, ROSE, top='tex/roof_flat.etx')
    for (tx, tz, sx_, sz_) in ((31.5, -53.35, 3.7, 0.36), (31.5, -49.65, 3.7, 0.36),
                               (29.65, -51.5, 0.36, 3.7), (33.35, -51.5, 0.36, 3.7)):
        slab(tx, tz, sx_, sz_, 8.4, 9.1, T_ST, ROSE)
    for i in range(3):
        slab(30.2 + i * 1.3, -53.36, 0.55, 0.42, 9.1, 9.52, T_ST, ROSE)
        slab(30.2 + i * 1.3, -49.64, 0.55, 0.42, 9.1, 9.52, T_ST, ROSE)
    add_deco(31.5, 9.1, -51.5, 0.8, 'models/antenna.emd', 0.5)
    add_deco(43.0, 6.36, -40.5, 1.0, 'models/sat_dish.emd', 2.4)
    add_deco(45.5, 6.36, -50.5, 1.1, 'models/sat_dish.emd', 1.1)
    # roof-top clothesline poles + water tank on the fort
    slab(44.5, -38.5, 1.7, 1.7, 6.36, 7.5, 'tex/roof_metal.etx', (0.66, 0.68, 0.66), top='tex/roof_metal.etx')

    # ---- cafe with the green canvas awning (SE): x[30..48] z[16..34], h 3.8 ------------
    cf = add_house(39.0, 25.0, 18.0, 18.0, 3.8, T_FAC, T_ST, (0.94, 0.88, 0.76),
                   doors=[('w', 24.0, 2.2, 2.5), ('n', 35.0, 1.7, 2.3)],
                   roof_tex='tex/roof_flat.etx', floor_tex=TILES, floor_y=0.10,
                   roof_col=(0.90, 0.86, 0.78), parapet=True, teeth=False)
    slab(41.0, 26.0, 8.0, 0.8, 0.10, 1.15, 'tex/wood_planks.etx', (0.74, 0.64, 0.48), top='tex/wood_planks.etx')  # bar counter
    for (tx_, tz_) in ((34.0, 21.0), (44.0, 21.5), (34.5, 29.5), (44.5, 29.0)):
        slab(tx_, tz_, 1.2, 1.2, 0.10, 0.84, 'tex/wood.etx', (0.72, 0.62, 0.46), top='tex/wood_planks.etx')
    deco_box(30.0 - 0.06, 3.15, 24.0, 0.10, 0.78, 2.6, 'tex/sign_cream.etx', (0.96, 0.94, 0.88))
    # terrace awning: green canvas panels on poles, west of the cafe across the lane edge
    AW_X0, AW_X1, AW_Z0, AW_Z1 = 20.6, 29.6, 19.0, 31.0
    for py_, pz_ in ((AW_X0 + 0.4, AW_Z0 + 0.5), (AW_X0 + 0.4, AW_Z1 - 0.5), (AW_X1 - 0.5, AW_Z0 + 0.5), (AW_X1 - 0.5, AW_Z1 - 0.5)):
        slab(py_, pz_, 0.16, 0.16, 0.0, 3.25, 'tex/metal_painted.etx', (0.58, 0.62, 0.58))
    deco_box((AW_X0 + AW_X1) * 0.5, 3.22, AW_Z0 + 1.6, AW_X1 - AW_X0 + 0.6, 0.07, 3.6, 'tex/awning_green.etx', (0.82, 0.88, 0.78), yaw=0.05)
    deco_box((AW_X0 + AW_X1) * 0.5, 3.34, AW_Z1 - 1.6, AW_X1 - AW_X0 + 0.6, 0.07, 3.6, 'tex/awning_green.etx', (0.84, 0.90, 0.80), yaw=-0.04)
    # terrace furniture: tables (barrels as bases + plank tops), rugs
    for (tx_, tz_) in ((23.0, 22.0), (27.4, 22.4), (23.2, 27.0), (27.6, 27.2)):
        slab(tx_, tz_, 1.5, 1.1, 0.76, 0.84, 'tex/wood_planks.etx', (0.80, 0.70, 0.54), top='tex/wood_planks.etx')
        for (lx, lz) in ((-0.6, -0.4), (0.6, -0.4), (-0.6, 0.4), (0.6, 0.4)):
            slab(tx_ + lx, tz_ + lz, 0.10, 0.10, 0.0, 0.76, 'tex/wood.etx', (0.66, 0.56, 0.42))
    deco_box(25.2, 0.075, 24.6, 5.4, 0.05, 2.6, 'tex/kilim.etx', (0.92, 0.86, 0.76), yaw=0.04)

    # ---- garage with an open front (S): x[-8..10] z[36..52], h 4.5 ----------------------
    ga = add_house(1.0, 44.0, 18.0, 16.0, 4.5, 'tex/roof_metal.etx', 'tex/metal_painted.etx', (0.72, 0.70, 0.64),
                   doors=[('s', 1.0, 6.6, 3.4), ('n', 6.0, 1.8, 2.4)],
                   roof_tex='tex/roof_flat.etx', floor_tex='tex/concrete.etx', floor_y=0.08,
                   roof_col=(0.78, 0.76, 0.70), parapet=False, thick=0.4)
    # workshop shelving along the north wall, tool bench, oil drums (static)
    slab(-5.0, 37.2, 4.2, 0.7, 0.08, 2.3, 'tex/metal_painted.etx', (0.66, 0.70, 0.66), top='tex/wood_planks.etx')
    for sy in (0.7, 1.35, 2.0):
        deco_box(-5.0, sy, 37.2, 4.0, 0.06, 0.8, 'tex/wood_planks.etx', (0.74, 0.64, 0.48))
    slab(7.6, 38.6, 2.6, 1.0, 0.08, 0.95, 'tex/metal.etx', (0.62, 0.64, 0.64), top='tex/metal.etx')
    # roof: corrugated top sheet + dish
    add_deco(7.5, 4.7, 49.0, 0.85, 'models/sat_dish.emd', 0.2)
    add_deco(-5.5, 4.7, 38.0, 0.9, 'models/antenna.emd', 1.4)

    # ---- SW house: x[-54..-36] z[16..34], h 5.7 ----------------------------------------
    sw = add_house(-45.0, 25.0, 18.0, 18.0, 5.7, T_FAC, T_ST, (0.94, 0.89, 0.78),
                   doors=[('e', 25.0, 1.8, 2.5), ('n', -40.0, 1.6, 2.3)],
                   roof_tex='tex/roof_flat.etx', floor_tex=TILES, floor_y=0.12,
                   roof_col=(0.88, 0.84, 0.76), parapet=True, teeth=False,
                   partitions=[('x', -45.0, 16.6, 33.4, 25.5, 2.0)])
    add_deco(-38.5, 5.85, 32.0, 0.95, 'models/sat_dish.emd', 2.9)
    add_deco(-51.0, 5.85, 19.0, 0.9, 'models/ac_unit.emd', 0.0)
    add_deco(-51.5, 5.85, 30.5, 1.0, 'models/antenna.emd', 0.8)

    # ---- W house: x[-54..-38] z[-10..8], h 6.5 -----------------------------------------
    wh = add_house(-46.0, -1.0, 16.0, 18.0, 6.5, T_FACW, T_STW, WHT,
                   doors=[('e', -1.0, 1.8, 2.5), ('s', -46.0, 1.6, 2.3)],
                   roof_tex='tex/roof_flat.etx', floor_tex=TILES, floor_y=0.12,
                   roof_col=(0.94, 0.90, 0.82), parapet=True, teeth=False)
    add_deco(-41.0, 6.65, 4.5, 1.0, 'models/sat_dish.emd', 0.4)
    add_deco(-51.0, 6.65, -6.0, 0.95, 'models/antenna.emd', 2.0)
    deco_box(-42.4, 3.15, 7.86, 2.2, 0.78, 0.12, 'tex/sign_teal.etx', (0.96, 0.94, 0.88))

    # ---- SE corner house: x[24..46] z[40..58], h 5.5 -----------------------------------
    se = add_house(35.0, 49.0, 22.0, 18.0, 5.5, T_FAC, T_ST, SAND,
                   doors=[('n', 34.0, 1.9, 2.5), ('w', 49.0, 1.7, 2.4)],
                   roof_tex='tex/roof_flat.etx', floor_tex=TILES, floor_y=0.12,
                   roof_col=(0.90, 0.86, 0.78), parapet=True, teeth=False,
                   partitions=[('x', 35.0, 40.6, 57.4, 49.0, 2.0)])
    add_deco(27.5, 5.65, 42.5, 1.0, 'models/sat_dish.emd', 1.7)
    add_deco(43.0, 5.65, 55.0, 1.0, 'models/antenna.emd', 0.2)
    slab(26.0, 45.0, 1.6, 1.6, 5.62, 6.8, 'tex/roof_metal.etx', (0.68, 0.70, 0.68), top='tex/roof_metal.etx')  # water tank

    # ---- perimeter town ring (non-enterable houses that close the skyline) -------------
    def edge_block(x, z, w, d, h, tex, color, top='tex/roof_flat.etx'):
        boxes.append(wall(x, h * 0.5, z, w, h, d, tex, color, 0, 1, True, 0.0, top))
        # roof parapet + a rooftop box so the silhouette is not a flat slab
        slab(x, z, w + 0.3, d + 0.3, h, h + 0.5, T_ST, color)
        if (int(abs(x) + abs(z)) % 3) == 0:
            slab(x + w * 0.18, z - d * 0.1, w * 0.34, d * 0.34, h + 0.5, h + 1.8, T_ST, color, top='tex/roof_metal.etx')

    # north ring (z = -60), west ring (x = -60), east ring (x = 56..), south ring (z = 60)
    edge_block(-60.0, -60.0, 12.0, 12.0, 8.0, T_FAC, SAND)
    edge_block(-46.0, -61.0, 14.0, 10.0, 9.5, T_FACR, ROSE)
    edge_block(-16.0, -60.0, 16.0, 11.0, 6.5, T_FACW, WHT)
    edge_block(0.0, -61.0, 14.0, 10.0, 8.5, T_FAC, SAND)
    edge_block(16.0, -60.0, 16.0, 11.5, 7.5, T_FAC, (0.92, 0.88, 0.78))
    edge_block(52.0, -60.0, 18.0, 12.0, 9.0, T_FACW, WHT)
    edge_block(61.0, -44.0, 10.0, 20.0, 7.5, T_FAC, SAND)
    edge_block(61.0, -20.0, 10.0, 22.0, 8.5, T_FACR, ROSE)
    edge_block(61.0, 4.0, 10.0, 20.0, 7.0, T_FAC, SAND)
    edge_block(61.0, 30.0, 10.0, 20.0, 8.0, T_FACW, WHT)
    edge_block(60.0, 52.0, 12.0, 18.0, 7.0, T_FAC, SAND)
    edge_block(-60.0, -38.0, 12.0, 18.0, 7.5, T_FAC, SAND)
    edge_block(-61.0, -12.0, 10.0, 20.0, 8.5, T_FACW, WHT)
    edge_block(-60.0, 8.0, 12.0, 14.0, 7.0, T_FACR, ROSE)
    edge_block(-60.0, 44.0, 12.0, 18.0, 8.0, T_FAC, SAND)
    edge_block(-44.0, 60.0, 18.0, 12.0, 7.5, T_FAC, SAND)
    edge_block(-26.0, 59.0, 16.0, 10.0, 6.5, T_FACW, WHT)
    edge_block(-10.0, 60.0, 14.0, 12.0, 8.0, T_FAC, (0.92, 0.88, 0.78))
    edge_block(8.0, 61.0, 14.0, 10.0, 7.0, T_FAC, SAND)

    # ---- town furniture ---------------------------------------------------------------
    # palms: courtyard A and B, the mosque forecourt, the street corners, the east lane
    palms = [(11.5, -6.2, 1.0), (23.0, -6.0, 0.9), (11.0, 8.4, 0.86), (24.0, 8.6, 1.02),
             (-35.0, -22.0, 1.05), (-43.5, -22.0, 0.95), (-28.0, -25.5, 0.88),
             (-32.0, 13.0, 0.95), (-15.0, 27.0, 1.0), (-20.0, 12.8, 0.84),
             (28.0, -34.0, 0.92), (28.0, -52.5, 0.86), (33.0, 37.5, 1.0), (-2.0, 36.0, 0.9),
             (49.0, -22.0, 0.92), (-48.0, 37.0, 1.05), (52.0, 34.0, 0.9), (-20.0, -31.0, 0.88),
             (12.0, 35.5, 0.86), (-30.0, -31.5, 1.0)]
    prnd = random.Random(9182)
    for i, (px, pz, sc) in enumerate(palms):
        add_deco(px, 0.0, pz, sc, 'models/tree_palm_a.emd' if i % 2 == 0 else 'models/tree_palm_b.emd', prnd.uniform(0, 6.28))

    # street lamps along the market street, the plaza edges and the forecourt
    lamps = [(-30.0, -11.2, 0.0), (-18.0, -11.2, 0.0), (-6.0, -11.2, 0.0), (6.0, -11.2, 0.0),
             (18.0, -11.2, 0.0), (30.0, -11.2, 0.0), (42.0, -11.2, 0.0),
             (-9.0, 6.0, math.pi), (9.0, 6.0, 0.0), (-9.0, -6.0, math.pi),
             (-36.0, -26.0, math.pi), (-27.0, 22.0, 0.0), (-3.0, 30.8, 0.0), (16.0, 30.8, 0.0),
             (28.0, -20.0, math.pi * 0.5), (28.0, 10.0, math.pi * 0.5), (28.0, 38.0, math.pi)]
    for (lx, lz, ly) in lamps:
        add_deco(lx, 0.0, lz, 0.9, 'models/street_lamp.emd', ly)

    # utility poles with sagging cables along the east lane and the market street
    for i, (ux, uz, uy) in enumerate(((30.6, -12.5, 0.0), (30.6, -28.0, 0.0), (30.6, -44.0, 0.0),
                                      (29.0, 36.0, math.pi), (-18.0, -12.4, math.pi * 0.5),
                                      (8.0, -12.4, math.pi * 0.5), (24.0, -12.4, math.pi * 0.5),
                                      (-44.0, -12.4, math.pi * 0.5))):
        add_deco(ux, 0.0, uz, 1.0, 'models/utility_pole.emd', uy)

    # market stalls in the plaza and courtyard A: static wooden frames + crate/pallet props
    def stall(sx, sz, yaw=0.0, awning='tex/awning_green.etx', acol=(0.84, 0.90, 0.80)):
        # counter + 4 posts + cloth canopy; the cloth is slightly tilted so it does not read as a slab
        slab(sx, sz, 2.4, 1.0, 0.0, 0.92, 'tex/wood_planks.etx', (0.76, 0.66, 0.50), top='tex/wood_planks.etx', yaw=yaw)
        for (lx, lz) in ((-1.1, -0.42), (1.1, -0.42), (-1.1, 0.62), (1.1, 0.62)):
            c, s_ = math.cos(yaw), math.sin(yaw)
            slab(sx + lx * c + lz * s_, sz - lx * s_ + lz * c, 0.09, 0.09, 0.0, 2.5, 'tex/wood.etx', (0.64, 0.54, 0.40))
        deco_box(sx, 2.56, sz, 2.9, 0.07, 1.9, awning, acol, yaw=yaw)
        deco_box(sx + 0.1, 1.30, sz, 1.5, 0.72, 0.8, 'tex/crate.etx', (0.86, 0.76, 0.60), yaw=yaw + 0.12)
    stall(-4.4, 2.0, 0.0, 'tex/awning_green.etx')
    stall(4.4, 2.0, 0.0, 'tex/awning_cloth.etx', (0.92, 0.88, 0.78))
    stall(15.0, -4.6, 0.06, 'tex/awning_red.etx', (0.94, 0.86, 0.80))
    stall(21.5, 6.4, -0.05, 'tex/awning_green.etx')
    stall(-24.0, 16.0, 0.9, 'tex/awning_cloth.etx', (0.90, 0.86, 0.76))

    # stalls with cloth overhead strung across the east lane (the alley bazaar)
    for i, (az, tex, col) in enumerate(((6.0, 'tex/awning_red.etx', (0.94, 0.86, 0.80)),
                                        (14.0, 'tex/kilim.etx', (0.92, 0.86, 0.78)),
                                        (22.0, 'tex/awning_green.etx', (0.84, 0.90, 0.80)))):
        deco_box(28.0, 4.35 + 0.06 * (i % 2), az, 4.6, 0.06, 2.4, tex, col, yaw=0.03 * (i - 1))
    # east lane dressing: AC units on the walls, crates, a dish on the fort wall
    deco_box(30.06, 2.7, -20.5, 0.36, 0.66, 1.05, 'tex/light_metal.etx', (0.86, 0.86, 0.84))
    deco_box(30.06, 2.7, -27.0, 0.36, 0.66, 1.05, 'tex/light_metal.etx', (0.84, 0.84, 0.82))
    deco_box(29.94, 2.6, 6.0, 0.36, 0.66, 1.05, 'tex/light_metal.etx', (0.86, 0.86, 0.84))

    # crates, pallets and barrels as cover (props: some dynamic so they can be shoved)
    dyn_crate = [(-6.0, 8.6), (6.4, -6.2), (20.5, 3.0), (-28.0, 20.0), (26.0, -30.0), (12.0, 25.0)]
    for (cx, cz) in dyn_crate:
        props.append(([(cx, 0.45, cz), (0.86, 0.86, 0.86), 'models/crate.emd', 'tex/crate.etx', 22, 0, 0]))
    dyn_barrels = [(-7.2, 9.0), (7.4, -7.0), (24.6, 0.5), (-31.0, 18.0), (44.0, -12.0), (2.0, 40.0),
                   (49.5, 30.0), (-20.0, 30.5), (18.5, 31.5), (-4.0, -10.5), (40.0, 60.0 - 30.0)]
    for (bx_, bz_) in dyn_barrels:
        props.append(([(bx_, 0.5, bz_), (0.62, 1.0, 0.62), 'models/barrel.emd', 'tex/metal.etx', 13, 0, 2]))
    # static pallet stacks and crate piles against the walls
    for (px, pz, pyaw) in ((9.4, -8.6, 0.1), (25.0, -7.4, -0.08), (-8.8, 4.0, 0.0), (-34.6, 8.0, 0.0),
                           (30.8, 32.4, 0.1), (-12.0, 36.0, 0.2)):
        props.append(([(px, 0.0, pz), (1.5, 1.0, 1.5), 'models/crate_stack.emd', 'tex/crate.etx', 0, 0, 0]))
    for (px, pz, pyaw) in ((13.0, 2.0, 0.2), (-18.0, 20.0, -0.3), (47.0, 12.6, 0.0), (-2.0, -20.0, 0.4),
                           (22.0, 45.0, 0.1)):
        boxes.append(wall(px, 0.1, pz, 1.5, 0.2, 1.6, 'tex/wood_planks.etx', (0.76, 0.66, 0.50), 0, 1, True, pyaw, 'tex/wood_planks.etx'))

    # well in courtyard B (octagonal ring + bucket post)
    slab(-18.0, 17.5, 2.2, 2.2, 0.06, 0.86, T_ST, (0.90, 0.86, 0.78), top='tex/water_dark.etx')
    slab(-18.0, 17.5, 1.5, 1.5, 0.06, 0.90, 'tex/water_dark.etx', (0.56, 0.66, 0.66))
    for (wx, wz) in ((-19.3, 17.5), (-16.7, 17.5)):
        slab(wx, wz, 0.16, 0.16, 0.86, 2.9, 'tex/wood.etx', (0.68, 0.58, 0.44))
    deco_box(-18.0, 2.95, 17.5, 3.1, 0.18, 1.7, 'tex/awning_cloth.etx', (0.90, 0.86, 0.76))

    # fountain in courtyard A (octagonal basin, water, a small spout column)
    slab(17.0, 1.0, 4.4, 4.4, 0.06, 0.62, T_ST, (0.92, 0.88, 0.80), top='tex/water_dark.etx')
    slab(17.0, 1.0, 3.3, 3.3, 0.06, 0.70, 'tex/water_dark.etx', (0.60, 0.70, 0.70))
    slab(17.0, 1.0, 0.7, 0.7, 0.70, 1.9, T_STW, (0.94, 0.92, 0.86))
    deco_box(17.0, 2.0, 1.0, 1.0, 0.16, 1.0, T_ST, (0.90, 0.86, 0.78))

    # benches along the courtyards (wood slab on stone legs)
    def bench(bx_, bz_, yaw=0.0):
        c, s_ = math.cos(yaw), math.sin(yaw)
        for lx in (-0.85, 0.85):
            slab(bx_ + lx * c, bz_ - lx * s_, 0.24, 0.46, 0.06, 0.48, T_ST, STONE, yaw=yaw)
        slab(bx_, bz_, 2.2, 0.5, 0.48, 0.56, 'tex/wood_planks.etx', (0.78, 0.68, 0.52), top='tex/wood_planks.etx', yaw=yaw)
    bench(12.5, 0.4, math.pi * 0.5)
    bench(21.6, 0.4, math.pi * 0.5)
    bench(17.0, -6.4, 0.0)
    bench(-22.0, 26.6, 0.0)
    bench(-28.4, 25.6, math.pi * 0.5)
    bench(-38.0, -24.6, 0.0)

    # parked vehicles: a jeep in the garage, one on the plaza, one by the fort
    add_deco(2.0, 0.08, 46.0, 1.0, 'models/jeep.emd', 0.6)
    add_deco(-2.6, 0.07, -3.0, 1.0, 'models/jeep.emd', 2.3)
    add_deco(27.4, 0.05, -47.0, 1.0, 'models/jeep.emd', 1.55)
    add_deco(47.0, 0.06, -28.0, 1.0, 'models/car_van.emd', 1.6)

    # far skyline: dunes around the town + distant blocks and domes beyond the ring
    rnd = random.Random(4242)
    # Low sand berms right behind the town wall: flat boxes tilted nowhere, they simply hide
    # the seam between the town floor and the far desert apron.
    for i in range(28):
        ang = (i + rnd.uniform(-0.28, 0.28)) / 28.0 * math.pi * 2
        r = 80 + rnd.uniform(-4, 14)
        x = math.sin(ang) * r; z = math.cos(ang) * r
        hh = rnd.uniform(0.8, 2.6)
        deco_box(x, hh * 0.5, z, rnd.uniform(9, 20), hh, rnd.uniform(9, 20), 'tex/sand_ground.etx',
                 (0.93, 0.88, 0.78), yaw=ang + rnd.uniform(-0.5, 0.5))
    for i in range(18):
        ang = (i + rnd.uniform(-0.35, 0.35)) / 18.0 * math.pi * 2
        r = 88 + rnd.uniform(-8, 18)
        x = math.sin(ang) * r; z = math.cos(ang) * r
        w = rnd.uniform(12, 24); d = rnd.uniform(11, 20); h = rnd.uniform(7, 16)
        shade = rnd.uniform(0.84, 0.98)
        face = rnd.choice((T_FAC, T_FACW, T_FACR, T_ST))
        deco_box(x, h * 0.5, z, w, h, d, face, (shade, shade * 0.94, shade * 0.84), yaw=rnd.uniform(-0.4, 0.4))
        deco_box(x, h + 0.4, z, w + 0.4, 0.8, d + 0.4, T_ST, (shade, shade * 0.94, shade * 0.84))
    for i in range(7):
        ang = (i + rnd.uniform(-0.4, 0.4)) / 7.0 * math.pi * 2 + 0.4
        r = 105 + rnd.uniform(0, 30)
        add_deco(math.sin(ang) * r, 9.0, math.cos(ang) * r, rnd.uniform(1.1, 1.7), 'models/dome_big.emd', rnd.uniform(0, 6.28))
    for i in range(4):
        ang = i / 4.0 * math.pi * 2 + 0.9
        r = 118 + rnd.uniform(0, 22)
        add_deco(math.sin(ang) * r, 0.0, math.cos(ang) * r, rnd.uniform(1.0, 1.3), 'models/minaret.emd', rnd.uniform(0, 6.28))
    backdrop_mountains(rnd, 300, 16, 20, 46, scale=(0.55, 0.95), y=-8.0)

    # No ground weapons on this map: the player starts with the issued kit, the town is
    # played as a survival arena and nothing lies around to pick up.
    wps = []

    # four coop spawns (eye positions; the engine drops the player 1.7 m to the ground)
    spawns = [([0.0, 1.7, 8.4], 0.0),
              ([28.0, 1.7, 2.0], 0.0),
              ([-18.5, 1.7, 23.5], 0.7),
              ([-38.0, 1.7, -21.0], 0.0)]

    # ---- spawn sets for the game modes (v7) --------------------------------------------
    # Survival: 16 enemy entry points around the town perimeter (one per compass sector, the
    # first standable open-air spot scanning inwards from the boundary ring). Wave enemies
    # enter from outside the alleys and close on the player from every side. All were solved
    # against the real geometry (open air, 1.2 m of standing room, floor at ground level);
    # yaw faces the town centre.
    enemy_spawns = [([0.00, 1.7, -54.50], 0.0),
                    ([21.81, 1.7, -52.66], 2.75),
                    ([34.29, 1.7, -34.29], 2.36),
                    ([54.51, 1.7, -22.58], 1.96),
                    ([54.50, 1.7, 0.00], 1.57),
                    ([54.51, 1.7, 22.58], 1.18),
                    ([38.54, 1.7, 38.54], 0.79),
                    ([22.58, 1.7, 54.51], 0.39),
                    ([0.00, 1.7, 54.50], 0.0),
                    ([-21.62, 1.7, 52.20], -0.39),
                    ([-44.19, 1.7, 44.19], -0.79),
                    ([-57.74, 1.7, 23.92], -1.18),
                    ([-54.29, 1.7, -11.54], -1.57),
                    ([-57.74, 1.7, -23.92], -1.96),
                    ([-34.34, 1.75, -25.88], -2.36),
                    ([-20.66, 1.7, -49.89], -2.75)]
    # Multiplayer: 4 player spawns, one in each corner of the town (diagonal outwards, open
    # sky, 2.2 m of free floor all around so a fresh player is never wedged in cover).
    player_spawns = [([-58.00, 1.7, -51.50], -0.85),
                     ([53.50, 1.7, -51.50], 0.85),
                     ([-58.00, 1.7, 58.00], -2.30),
                     ([51.50, 1.7, 58.00], 2.30)]

    targets = []
    boxes, props, wps, spawns, targets = wrap_level(boxes, props, wps, spawns, targets,
                                                    ((-66.0, -50.0, -66.0), (66.0, 260.0, 66.0)))
    # Distant decorative band beyond the invisible walls (non-solid, no collision). It is a
    # RING of four slabs, not one 900 m square: a single square centred on the town made
    # the footprint-derived playable bounds (which take every visible box <= 140 m) grow to
    # +-450 m, i.e. a minimap that spans a kilometre of empty desert.
    for (cx_, cz_, sx_, sz_) in ((0, -300, 900, 470), (0, 300, 900, 470),
                                 (-360, 0, 180, 190), (360, 0, 180, 190)):
        boxes.append(deco(cx_, -0.62, cz_, sx_, 0.3, sz_, 'tex/sand_ground.etx', (0.94, 0.88, 0.76)))
    # res[5] is the terrain slot (None: arab_town is flat); res[6]/res[7] are the spawn sets
    return boxes, props, wps, spawns, targets, None, enemy_spawns, player_spawns


def make_ice_variant(src_dir):
    src = os.path.join(src_dir, 'rock.png')
    dst = os.path.join(src_dir, 'ice.png')
    if not os.path.exists(src) or os.path.exists(dst): return
    w, h, rgba = read_png(src)
    out = bytearray(len(rgba))
    for i in range(w*h):
        r, g, b, a = rgba[i*4:i*4+4]
        lum = 0.3*r + 0.59*g + 0.11*b
        out[i*4] = int(min(255, lum*0.62 + 95))
        out[i*4+1] = int(min(255, lum*0.78 + 105))
        out[i*4+2] = int(min(255, lum*0.95 + 125))
        out[i*4+3] = a
    write_png(dst, w, h, out)


# ------------------------------------------------------------------ sky panoramas
def make_sky(name, kind, W=512, H=256, seed=7):
    """Equirectangular sky panorama: upper half sky/gradient + clouds/stars, lower half
    fades into the horizon colour. 2:1 aspect so u=angle and v=elevation."""
    rnd = random.Random(seed)
    buf = bytearray(W * H * 4)
    if kind == 'night':
        top = (6, 10, 22); mid = (18, 30, 52); hor = (48, 64, 82); low = (24, 30, 38)
        star_field = []
        for _ in range(420):
            star_field.append((rnd.randrange(W), rnd.randrange(0, H // 2), rnd.uniform(120, 255), rnd.uniform(0.3, 1.0)))
    elif kind == 'dusk':
        top = (40, 46, 92); mid = (150, 96, 108); hor = (236, 152, 92); low = (90, 66, 52)
        star_field = []
    elif kind == 'winter':
        top = (138, 170, 206); mid = (182, 206, 232); hor = (226, 236, 244); low = (180, 196, 210)
        star_field = []
    elif kind == 'forest':
        top = (104, 148, 208); mid = (158, 192, 228); hor = (206, 222, 232); low = (86, 110, 82)
        star_field = []
    else:  # day
        top = (72, 122, 196); mid = (140, 178, 224); hor = (206, 224, 236); low = (118, 132, 138)
        star_field = []

    # cloud blobs: (u_center, v_center, radius_u, radius_v, tone)
    clouds = []
    if kind in ('day', 'forest', 'winter', 'dusk'):
        for _ in range(14):
            clouds.append((rnd.uniform(0, 1), rnd.uniform(0.12, 0.42), rnd.uniform(0.05, 0.16), rnd.uniform(0.03, 0.09), rnd.uniform(0.4, 0.95)))
    for y in range(H):
        v = (y + 0.5) / H       # 0 zenith .. 1 nadir
        if v < 0.5:
            t = v / 0.5
            c = (top[0] + (mid[0] - top[0]) * t, top[1] + (mid[1] - top[1]) * t, top[2] + (mid[2] - top[2]) * t)
            c = (c[0] + (hor[0] - c[0]) * t * t, c[1] + (hor[1] - c[1]) * t * t, c[2] + (hor[2] - c[2]) * t * t)
        else:
            t = (v - 0.5) / 0.5
            c = (hor[0] + (low[0] - hor[0]) * t, hor[1] + (low[1] - hor[1]) * t, hor[2] + (low[2] - hor[2]) * t)
        for x in range(W):
            u = (x + 0.5) / W
            r, g, b = c
            # clouds: wrapped horizontal distance
            for (cu, cv, ru, rv, tone) in clouds:
                du = abs(u - cu)
                du = min(du, 1.0 - du)
                dv = abs(v - cv)
                e = (du / ru) ** 2 + (dv / rv) ** 2
                if e < 1.0:
                    k = (1.0 - e) ** 2 * 0.55 * tone
                    r += (252 - r) * k; g += (250 - g) * k; b += (246 - b) * k
            # subtle horizontal banding for a painted sky
            band = 0.5 + 0.5 * math.sin(v * 38.0 + math.sin(u * 12.0) * 1.5)
            if kind != 'night':
                r += band * 6; g += band * 6; b += band * 7
            i = (y * W + x) * 4
            buf[i] = int(max(0, min(255, r)))
            buf[i + 1] = int(max(0, min(255, g)))
            buf[i + 2] = int(max(0, min(255, b)))
            buf[i + 3] = 255
    if star_field:
        for (sx, sy, br, _) in star_field:
            i = (sy * W + sx) * 4
            buf[i] = int(min(255, buf[i] + br))
            buf[i + 1] = int(min(255, buf[i + 1] + br))
            buf[i + 2] = int(min(255, buf[i + 2] + br * 0.9))
    # night: soft moon glow
    if kind == 'night':
        mx, my = int(W * 0.72), int(H * 0.18)
        for y in range(max(0, my - 14), min(H, my + 15)):
            for x in range(max(0, mx - 14), min(W, mx + 15)):
                d = math.hypot(x - mx, y - my)
                k = max(0.0, 1.0 - d / 14.0) ** 2
                i = (y * W + x) * 4
                buf[i] = int(min(255, buf[i] + 150 * k))
                buf[i + 1] = int(min(255, buf[i + 1] + 160 * k))
                buf[i + 2] = int(min(255, buf[i + 2] + 175 * k))
    return bytes(buf)


def make_sky_etx(kind, seed=7):
    W, H = 512, 256
    return make_etx(W, H, make_sky(kind, kind, W, H, seed))


def _panorama(out, name, sky, fog, seed=3):
    """256x256 side texture with 2:1 panorama on the top 128 rows and a solid-ish haze
    below (the renderer only samples the upper half via v, so this keeps the .etx square)."""
    W, H = 512, 256
    rgba = bytearray(make_sky(name, sky, W, H, seed))
    return make_etx(W, H, rgba)


def make_fx_sprites(src_dir):
    """Offline-authored 2D sprite textures for particles, blood and targets."""
    N = 128
    def emit(name, fn, force=False):
        p = os.path.join(src_dir, name)
        if os.path.exists(p) and not force: return
        buf = bytearray(N*N*4)
        for y in range(N):
            for x in range(N):
                u, v = (x+0.5)/N*2-1, (y+0.5)/N*2-1
                r, g, b, a = fn(u, v, x, y)
                i = (y*N+x)*4
                buf[i:i+4] = bytes((int(max(0,min(255,r))),int(max(0,min(255,g))),int(max(0,min(255,b))),int(max(0,min(255,a)))))
        write_png(p, N, N, buf)
    # Effect sprites: fractal smoke/fire/dust/blood/debris shapes generated by gen_tex (the
    # old radial-blob sprites read as "circles" in game, so they are replaced here).
    def emit_img(name, img):
        write_png(os.path.join(src_dir, name), img.w, img.h, img.rgba())
    emit_img('smoke.png', gen_tex.tex_smoke(101, 128))
    emit_img('smoke_atlas.png', gen_tex.tex_smoke_atlas(256, 101))
    emit_img('fire.png', gen_tex.tex_fire(202, 128))
    emit_img('fire_atlas.png', gen_tex.tex_fire_atlas(256, 202))
    emit_img('dust.png', gen_tex.tex_dust(606, 128))
    emit_img('dust_atlas.png', gen_tex.tex_dust_atlas(256, 606))
    emit_img('flash.png', gen_tex.tex_flash(303, 128))
    emit_img('spark.png', gen_tex.tex_spark(404, 64))
    emit_img('blood.png', gen_tex.tex_blood(505, 128))
    emit_img('debris.png', gen_tex.tex_debris(707, 64))
    def target_fn(u,v,x,y):
        d = math.sqrt(u*u+v*v)
        if abs(d-0.92) < 0.04 or abs(d-0.62) < 0.035 or abs(d-0.32) < 0.03 or d < 0.12:
            return (175,25,20,255)
        return (235,232,220,255)
    emit('target.png', target_fn)
    # Bullet-hole / surface-mark decals (deterministic procedural sprites, no photos needed).
    # Every decal is a RADIAL sprite: alpha reaches EXACTLY zero well inside the quad (the
    # old sprites touched the border with alpha ~100, so on a wall the quad's square edge was
    # visible as a "2D square" patch; a radial falloff lets the quad lie on any surface).
    def _n2(x, y, s=1.0):
        # deterministic value noise (no RNG state, reproducible rebuilds)
        return (math.sin(x * 12.9898 * s + y * 78.233 * s) * 43758.5453) % 1.0

    def hole_fn(u, v, x, y):
        d = math.sqrt(u*u + v*v)
        ang = math.atan2(v, u)
        # jagged (chipped) hole edge, with cracks reaching outward
        jag = 1.0 + 0.13*math.sin(ang*5 + 0.7) + 0.07*math.sin(ang*9 + 0.3) + 0.04*math.sin(ang*17)
        crack = 0.0
        for k in range(7):
            ca = k * 0.8976 + 0.35
            da = abs(((ang - ca + math.pi) % (2*math.pi)) - math.pi)
            if da < 0.055:
                crack = max(crack, (1.0 - da / 0.055) * max(0.0, 1.0 - (d - 0.30) / 0.50))
        core_edge = 0.27 * jag
        if d < core_edge:
            # the puncture itself: near-black with a faint inner lip
            k = d / max(core_edge, 1e-4)
            c = 9 + 16*k*k
            return (c, c*0.96, c*0.90, 255)
        # crushed / chipped rim, then a dust scuff fading radially to fully transparent
        rim = 0.27 * jag + 0.22 * jag
        if d < rim:
            k = (d - core_edge) / max(rim - core_edge, 1e-4)     # 0 at hole, 1 at rim outer
            scuff = 0.75 + 0.25 * _n2(x, y, 0.4)
            c = 34 + 86 * k                                     # dark lip -> pale dust
            a = 255 * (1.0 - 0.86 * k * k) * (0.70 + 0.30 * scuff)
            # crack lines stay dark
            if crack > 0.15:
                c *= 1.0 - 0.55 * crack
                a = max(a, 235 * crack)
            return (c, c*0.97, c*0.92, a)
        # outer halo: dust + cracks, alpha falls smoothly to 0 by d = 0.93 (quad is 1.0)
        if d < 0.93:
            k = 1.0 - (d - rim) / max(0.93 - rim, 1e-4)          # 1 at rim, 0 at the border
            fade = k * k * (3.0 - 2.0 * k)
            a = 96.0 * fade
            c = 140.0 * (0.80 + 0.20 * _n2(x, y, 0.7))
            if crack > 0.0:
                a = max(a, 150.0 * crack * fade + 60.0 * crack)
                c *= 1.0 - 0.5 * crack
            return (c, c*0.98, c*0.93, a * (0.85 + 0.15 * _n2(x, y, 1.3)))
        return (0, 0, 0, 0)
    emit('decal_hole.png', hole_fn, force=True)

    def decal_material(base_r, base_g, base_b, chip=0, metallic=False):
        """Surface impact: a small dark pit, a chipped ring in the wall's own colour and a
        soft radial dust halo (alpha 0 before the quad border)."""
        def fn(u, v, x, y):
            d = math.sqrt(u*u + v*v)
            ang = math.atan2(v, u)
            jag = 1.0 + 0.07*math.sin(ang*(3 + chip) + 1.1) + 0.035*math.sin(ang*9 + 0.4)
            pit = 0.20 * jag
            ring_out = 0.46 * jag
            n = 0.80 + 0.20 * _n2(x, y, 0.9)
            if d < pit:
                k = d / max(pit, 1e-4)
                c = 14 + 18 * k
                return (c, c, c * 1.02, 255)
            if d < ring_out:
                k = (d - pit) / max(ring_out - pit, 1e-4)        # 0 pit .. 1 outer ring
                # chipped material: pale at the fresh break, darkening outward, never bright
                shade = (0.34 + 0.34 * (1.0 - k) ** 1.8) * n
                r = base_r * shade; g = base_g * shade; b = base_b * shade
                if metallic:
                    glint = max(0.0, math.sin(ang * 3.0 + 0.8)) ** 4
                    r += 56 * glint * (1.0 - k); g += 60 * glint * (1.0 - k); b += 68 * glint * (1.0 - k)
                a = 226.0 * (1.0 - k * k * 0.78)
                return (r, g, b, a)
            if d < 0.92:
                k = 1.0 - (d - ring_out) / max(0.92 - ring_out, 1e-4)
                fade = k * k * (3.0 - 2.0 * k)
                shade = 0.46 + 0.20 * n
                return (base_r*shade, base_g*shade, base_b*shade, 70.0 * fade)
            return (0, 0, 0, 0)
        return fn
    emit('decal_concrete.png', decal_material(202, 199, 190, chip=0), force=True)
    emit('decal_metal.png', decal_material(176, 184, 196, chip=2, metallic=True), force=True)
    emit('decal_wood.png', decal_material(176, 136, 92, chip=5), force=True)

    def scorch_fn(u, v, x, y):
        """Explosion scorch: a soot blot with radial streaks and a dark core, alpha 0 at
        the border so the quad never shows its own square edge on the ground."""
        d = math.sqrt(u*u + v*v)
        ang = math.atan2(v, u)
        blot = 0.80 + 0.14*math.sin(ang*3 + 0.6) + 0.07*math.sin(ang*7 + 2.1) + 0.05*math.sin(ang*13)
        lim = 0.88 * blot
        if d >= lim:
            return (0, 0, 0, 0)
        k = d / max(lim, 1e-4)                                   # 0 core .. 1 edge
        # streaks: soot thrown radially outwards, strongest in the outer half
        streak = 0.5 + 0.5 * math.sin(ang * 17.0 + 0.9 * math.sin(ang * 5.0))
        tex = 0.72 + 0.28 * _n2(x, y, 1.7)
        a = 235.0 * (1.0 - k) ** 1.15 * (0.70 + 0.30 * streak * k) * tex
        c = 10.0 + 24.0 * k + 9.0 * streak * k
        return (c, c*0.97, c*0.93, a)
    emit('decal_scorch.png', scorch_fn, force=True)


# ------------------------------------------------------------------ main build
def main():
    out = sys.argv[sys.argv.index('--out')+1] if '--out' in sys.argv else DATA
    os.makedirs(out, exist_ok=True)
    for sub in ('maps','snd','models','tex','scripts','art','fonts','hrtf'):
        os.makedirs(os.path.join(out, sub), exist_ok=True)

    write_lua()
    # collect weapon names from lua
    wnames = []
    for line in open(os.path.join(DATA,'scripts','weapons.lua')):
        if line.startswith('define_weapon("'):
            wnames.append(line.split('"')[1])
    print('weapons defined:', len(wnames))
    assert len(wnames) == 76

    # Effect sprite sheets (offline-authored dev assets, never generated by the game)
    src_dir = os.path.join(DATA, 'src_tex')
    make_fx_sprites(src_dir)
    make_ice_variant(src_dir)

    # textures: external AI-generated / CC0 photographic PNG sources -> compressed .etx
    tex_sources = {
        'tex/concrete.etx':'concrete.png', 'tex/metal.etx':'metal.png',
        'tex/asphalt.etx':'asphalt.png', 'tex/brick.etx':'brick.png', 'tex/wood.etx':'wood.png',
        'tex/crate.etx':'crate.png', 'tex/grass.etx':'grass.png', 'tex/rock.etx':'rock.png',
        'tex/snow.etx':'snow.png', 'tex/ice.etx':'ice.png', 'tex/dirt.etx':'dirt.png',
        'tex/plaster.etx':'plaster.png',
        'tex/target.etx':'target.png', 'tex/smoke.etx':'smoke.png', 'tex/fire.etx':'fire.png',
        'tex/flash.etx':'flash.png', 'tex/spark.etx':'spark.png', 'tex/blood.etx':'blood.png',
        'tex/smoke_atlas.etx':'smoke_atlas.png', 'tex/fire_atlas.etx':'fire_atlas.png',
        'tex/dust.etx':'dust.png', 'tex/dust_atlas.etx':'dust_atlas.png', 'tex/debris.etx':'debris.png',
        'tex/decal_hole.etx':'decal_hole.png', 'tex/decal_concrete.etx':'decal_concrete.png',
        'tex/decal_metal.etx':'decal_metal.png', 'tex/decal_wood.etx':'decal_wood.png',
        'tex/decal_scorch.etx':'decal_scorch.png',
        'tex/gravel.etx':'gravel.png', 'tex/rust.etx':'rust.png',
        'tex/forest_ground.etx':'forest_ground.png', 'tex/cliff_rock.etx':'cliff_rock.png',
        'tex/snow_ground.etx':'snow_ground.png', 'tex/snow_rock.etx':'snow_rock.png',
        'tex/mud.etx':'mud.png', 'tex/dirt_road.etx':'dirt_road.png',
        'tex/roof_tile.etx':'roof_tile.png', 'tex/damaged_concrete.etx':'damaged_concrete.png',
        'tex/mossy_rock.etx':'mossy_rock.png', 'tex/stone_wall.etx':'stone_wall.png',
        'tex/sand.etx':'sand.png', 'tex/camo_net.etx':'camo_net.png',
        'tex/concrete_panel.etx':'concrete_panel.png', 'tex/wood_planks.etx':'wood_planks.png',
        'tex/asphalt_cracked.etx':'asphalt_cracked.png',
    }
    # A few source textures are physically dark (raw steel, wet rock); lifting them keeps
    # the tint*texture product readable under the key+fill lighting model.
    tex_gain = {'metal.png': 1.55, 'rust.png': 1.35, 'rock.png': 1.30, 'cliff_rock.png': 1.25,
                'forest_ground.png': 1.35, 'mossy_rock.png': 1.30, 'asphalt_cracked.png': 1.15,
                'damaged_concrete.png': 1.15, 'mud.png': 1.25, 'dirt.png': 1.12, 'snow_rock.png': 1.1}
    assets = {}
    for dest, src in tex_sources.items():
        p = os.path.join(src_dir, src)
        if os.path.exists(p):
            w0, h0, px0 = read_png(p)
            gain = tex_gain.get(src, 1.0)
            if gain != 1.0:
                lut = bytes(min(255, int(i * gain)) for i in range(256))
                px0 = bytearray(px0)
                for ch in range(3):
                    px0[ch::4] = bytes(px0[ch::4]).translate(lut)
            assets[dest] = make_etx(256, 256, resize_rgba(w0, h0, px0, 256, 256))
        else:
            print('missing texture source:', src)
            alt = os.path.join(src_dir, 'concrete.png')
            assets[dest] = make_etx_from_png(alt, 256) if os.path.exists(alt) else make_etx(4,4,bytearray([128,128,128,255]*16))

    # --- procedural building / material textures (generated offline by gen_tex) -------
    # Facades carry real windows, storeys, balconies and grime so the level boxes read as
    # architecture; roof/ground/detail materials are 512x512 for crisp tiling up close.
    def gen(name, img, size=(512, 512)):
        if img.w != size[0] or img.h != size[1]:
            img2 = gen_tex.Img(size[0], size[1])
            for y in range(size[1]):
                sy = y * img.h // size[1]
                for x in range(size[0]):
                    sx = x * img.w // size[0]
                    si = (sy * img.w + sx) * 4
                    di = (y * size[0] + x) * 4
                    img2.px[di:di+4] = img.px[si:si+4]
            img = img2
        assets[name] = make_etx(img.w, img.h, img.rgba())
    gen('tex/facade_brick.etx',   gen_tex.tex_facade_soviet(512))
    gen('tex/facade_panel.etx',   gen_tex.tex_facade_panel(512))
    gen('tex/plaster.etx',        gen_tex.tex_plaster(512))
    gen('tex/roof_tiles.etx',     gen_tex.tex_roof_tiles(512))
    gen('tex/roof_metal.etx',     gen_tex.tex_corrugated(512))
    gen('tex/concrete.etx',       gen_tex.tex_concrete(512))
    gen('tex/asphalt_road.etx',   gen_tex.tex_asphalt(512))
    gen('tex/asphalt_cracked.etx', gen_tex.tex_asphalt(512, lanes=False, puddles=True))
    gen('tex/forest_ground.etx',  gen_tex.tex_ground_moss(512))
    gen('tex/grass.etx',          gen_tex.tex_ground_grass(512))
    gen('tex/tree_bark.etx',      gen_tex.tex_bark(256), (256, 256))
    gen('tex/metal_dark.etx',     gen_tex.tex_metal_dark(256), (256, 256))
    gen('tex/glass_dark.etx',     gen_tex.tex_glass_dark(128), (128, 128))
    gen('tex/rubber_dark.etx',    gen_tex.tex_rubber(128), (128, 128))
    gen('tex/car_paint.etx',      gen_tex.tex_car_paint(128), (128, 128))
    # foliage: opaque crown mass + two alpha cards (conifer spray / broadleaf cluster)
    # gun / hands / cloth materials for the v2 weapon models and view-model arms
    gen('tex/gun_steel.etx',      gen_tex.tex_gun_steel(256), (256, 256))
    gen('tex/gun_blued.etx',      gen_tex.tex_gun_blued(256), (256, 256))
    gen('tex/gun_polymer.etx',    gen_tex.tex_gun_polymer(256), (256, 256))
    gen('tex/gun_polymer_tan.etx', gen_tex.tex_gun_polymer_tan(256), (256, 256))
    gen('tex/gun_wood.etx',       gen_tex.tex_gun_wood(256), (256, 256))
    gen('tex/gun_camo.etx',       gen_tex.tex_gun_camo(256), (256, 256))
    gen('tex/skin.etx',           gen_tex.tex_skin(256), (256, 256))
    gen('tex/glove_black.etx',    gen_tex.tex_glove_black(256), (256, 256))
    gen('tex/uniform_urban.etx',  gen_tex.tex_uniform_urban(256), (256, 256))
    gen('tex/combat_sleeve.etx',  gen_tex.tex_combat_sleeve(256), (256, 256))
    gen('tex/sweater_green.etx',  gen_tex.tex_sweater_green(256), (256, 256))
    gen('tex/camo_sleeve.etx',    gen_tex.tex_camo_sleeve(256), (256, 256))
    gen('tex/foliage_leaf.etx',   gen_tex.tex_foliage_dense(256, 5, (58, 104, 44)), (256, 256))
    gen('tex/foliage_needles.etx', gen_tex.tex_foliage_needles(256, 4), (256, 256))
    gen('tex/foliage_conifer.etx', gen_tex.tex_foliage(256, 'conifer', 5), (256, 256))
    gen('tex/foliage_broadleaf.etx', gen_tex.tex_foliage(256, 'broadleaf', 9), (256, 256))

    # --- arab old-town material set: stucco washes, glazed zellige, sand, signs, cloth ------
    gen('tex/stucco_sand.etx',    gen_tex.tex_stucco_sand(384), (384, 384))
    gen('tex/stucco_white.etx',   gen_tex.tex_stucco_white(384), (384, 384))
    gen('tex/stucco_rose.etx',    gen_tex.tex_stucco_rose(384), (384, 384))
    gen('tex/facade_arab_sand.etx',  gen_tex.tex_facade_arab(512, 'sand'), (512, 512))
    gen('tex/facade_arab_white.etx', gen_tex.tex_facade_arab(512, 'white'), (512, 512))
    gen('tex/facade_arab_rose.etx',  gen_tex.tex_facade_arab(512, 'rose'), (512, 512))
    gen('tex/sand_ground.etx',    gen_tex.tex_sand_ground(512), (512, 512))
    gen('tex/sand_street.etx',    gen_tex.tex_sand_street(512), (512, 512))
    gen('tex/ground_tiles.etx',   gen_tex.tex_ground_tiles(512), (512, 512))
    gen('tex/zellige_dome.etx',   gen_tex.tex_zellige_dome(384), (384, 384))
    gen('tex/roof_flat.etx',      gen_tex.tex_roof_flat(384), (384, 384))
    gen('tex/shutter.etx',        gen_tex.tex_wood_shutter(256), (256, 256))
    gen('tex/sign_teal.etx',      gen_tex.tex_sign_arabic(256, seed=503, palette=0), (256, 256))
    gen('tex/sign_cream.etx',     gen_tex.tex_sign_arabic(256, seed=511, palette=1), (256, 256))
    gen('tex/sign_weave.etx',     gen_tex.tex_sign_arabic(256, seed=519, palette=2), (256, 256))
    gen('tex/awning_green.etx',   gen_tex.tex_awning_cloth(256, seed=601, green=True), (256, 256))
    gen('tex/awning_cloth.etx',   gen_tex.tex_awning_cloth(256, seed=602, green=False), (256, 256))
    gen('tex/awning_red.etx',     gen_tex.tex_sign_arabic(256, seed=617, palette=2), (256, 256))
    gen('tex/metal_painted.etx',  gen_tex.tex_metal_painted(256, seed=701, base=(96, 132, 116)), (256, 256))
    gen('tex/light_metal.etx',    gen_tex.tex_light_metal(256), (256, 256))
    gen('tex/canvas.etx',         gen_tex.tex_canvas(256), (256, 256))
    gen('tex/kilim.etx',          gen_tex.tex_kilim(256), (256, 256))
    gen('tex/water_dark.etx',     gen_tex.tex_water_dark(128), (128, 128))
    gen('tex/car_paint_sand.etx', gen_tex.tex_paint_sand(128), (128, 128))
    gen('tex/foliage_palm.etx',   gen_tex.tex_foliage_palm(256, seed=41), (256, 256))
    gen('tex/foliage_palm_core.etx', gen_tex.tex_foliage_palm_core(256), (256, 256))
    gen('tex/palm_trunk.etx',     gen_tex.tex_palm_trunk(256), (256, 256))

    # sky panoramas (.etx, 768x384 equirectangular with layered fbm clouds + sun glow)
    for nm, kind, sd in (('sky_day', 'day', 11), ('sky_dusk', 'dusk', 23), ('sky_night', 'night', 31),
                         ('sky_winter', 'winter', 41), ('sky_forest', 'forest', 53), ('sky_desert', 'desert', 61)):
        sky = gen_tex.tex_sky(kind, 768, 384, seed=sd)
        assets['tex/' + nm + '.etx'] = make_etx(sky.w, sky.h, sky.rgba())

    # sounds (.ews): every sound is cut from real CC0 field/foley recordings (see
    # tools/sound_src.py, which documents the source packs and their licences).  The
    # older DSP synthesiser below is kept only as a fallback for names the real
    # catalogue does not cover - it is not used for any shipped sound.
    cat = _catalog()
    real = None
    try:
        import sound_src
        real = sound_src.build_catalog()
    except Exception as e:
        print('sound_src unavailable (%s); falling back to synthesized sounds' % (e,))
    n_real = 0
    for k in sorted(cat.keys()):
        if real is not None and k in real:
            samples_f = real[k]()
            assets['snd/' + k + '.ews'] = sound_src.make_ews(samples_f)
            n_real += 1
        else:
            assets['snd/' + k + '.ews'] = make_ews(cat[k]())
    print('sounds built from recordings: %d / %d' % (n_real, len(cat)))

    # 3D-sound test phrases: neural-TTS voice takes (data/snd/tts/*.wav) cut into per-phrase
    # .ews blobs by tools/sndtest_tts.py, plus the synthesised orbit test tone.
    try:
        import sndtest_tts
        st_blobs, st_info = sndtest_tts.build_blobs()
        for k, blob in st_blobs.items():
            assets['snd/' + k + '.ews'] = blob
        print('sound-test phrases: %d (%.1f s total)' % (len(st_blobs), sum(st_info.values())))
    except Exception as e:
        print('sndtest_tts unavailable (%s); sound test will have no phrases' % (e,))

    # HRTF data set (measured head-related impulse responses, SADIE II KU100): the binaural
    # mixer reads hrtf/sadie_ku100.ehrf from the archive.  Built by tools/hrtf_pack.py from
    # tools/hrtf_sadie_ku100.mhr (OpenAL Soft's default HRTF, Apache-2.0).
    try:
        import hrtf_pack
        hb, hinfo = hrtf_pack.build_blob()
        assets['hrtf/sadie_ku100.ehrf'] = hb
        print('HRTF: %d directions, %d taps, norm %.3f (%.0f bytes)' %
              (hinfo['total'], hinfo['taps'], hinfo['norm_gain'], len(hb)))
    except Exception as e:
        print('hrtf_pack unavailable (%s); binaural path falls back to the pan law' % (e,))

    # models (.emd offline-built)
    # 76 weapons: each gets its own mesh (no shared class placeholder) plus per-weapon
    # attachment anchors, so modules sit where they were authored for that gun.
    attach_anchors = {}
    for row in WEAPON_ROWS:
        wname, wcls = row[0], row[1]
        subs, anch = gm.weapon_emd(wname, wcls, row)
        slug = wname.lower().replace(' ', '_').replace('.', '')
        # v2 detailed multi-material model (bones + clips) drives the first-person view;
        # the old single-material mesh stays as the WorldWeapon model for dropped guns
        # until the physics-side naming is switched over.
        vsubs, vanch, vrig = gm.vmodel_emd(wname, wcls, row)
        assets['models/weapon_' + slug + '.emd'] = make_emd(vsubs, rig=vrig)
        attach_anchors[wname] = vanch
    # view-model hands (bound to the weapon skeleton: hand_r / hand_l)
    for arm_skin in ('marine', 'desert', 'dark'):
        asubs, arig = gm.arms_emd(arm_skin)
        assets['models/c_arms_' + arm_skin + '.emd'] = make_emd(asubs, rig=arig)
    # keep the old class names as aliases so older maps/saves still resolve
    for cls in ('pistol','machine_pistol','pdw','assault_rifle','shotgun','sniper','lmg','launcher'):
        assets.setdefault('models/weapon_'+cls+'.emd', weapon_model(cls))
    assets['models/crate.emd'] = crate_model()
    assets['models/barrel.emd'] = barrel_model()
    assets['models/soldier.emd'] = soldier_model()
    # 38 attachment models: real 3-D parts (suppressors, optics with lenses, mags, grips,
    # underbarrel modules) instead of the single 4 cm box that served every slot.
    attach_models = {}
    for _row in ATTACH_ROWS:
        aname, acat, aub = _row[0], _row[1], _row[11]
        aslug = aname.lower().replace(' ', '_').replace('.', '')
        assets['models/attach_' + aslug + '.emd'] = make_emd(gm.attach_emd(aname, acat, aub))
        attach_models[aname] = 'models/attach_' + aslug + '.emd'
    assets['models/attach.emd'] = make_emd([(box_tris((0,0,0),(0.04,0.04,0.12)), 'tex/metal.etx')])
    # world props: trees, scrub, boulders, vehicles, street lights, watchtower
    assets['models/tree_conifer.emd'] = tree_conifer_model(1, 6.6)
    assets['models/tree_conifer_b.emd'] = tree_conifer_model(7, 5.4)
    assets['models/tree_broadleaf.emd'] = tree_broadleaf_model(2, 6.4)
    assets['models/tree_broadleaf_b.emd'] = tree_broadleaf_model(9, 5.2)
    assets['models/bush.emd'] = bush_model()
    assets['models/boulder.emd'] = boulder_model(7, 1.3)
    assets['models/boulder_b.emd'] = boulder_model(12, 0.9)
    assets['models/car_sedan.emd'] = car_model('sedan')
    assets['models/car_van.emd'] = car_model('van')
    assets['models/car_truck.emd'] = car_model('truck')
    assets['models/street_lamp.emd'] = lamp_model(6.5)
    assets['models/watchtower.emd'] = watchtower_model()
    assets['models/log.emd'] = log_model(3, 4.0, 0.28)
    assets['models/mountain_a.emd'] = mountain_model(1, 70.0, 52.0)
    assets['models/mountain_b.emd'] = mountain_model(4, 58.0, 40.0)
    assets['models/mountain_snow.emd'] = mountain_model(8, 66.0, 58.0, snow=0.55)
    assets['models/mountain_small.emd'] = mountain_model(12, 22.0, 13.0)

    # arab town kit: palms, domes, minaret, gates, dishes, aerials, poles, AC boxes, jeep,
    # pallets, crate stacks, dune ridges for the horizon
    assets['models/tree_palm_a.emd'] = palm_model(1, 7.4, 0.09)
    assets['models/tree_palm_b.emd'] = palm_model(7, 6.3, 0.13)
    assets['models/dome_big.emd'] = dome_model(4.4, 3.4, 1.8, 0.16, finial=True)
    assets['models/minaret.emd'] = minaret_model(15.0, 1.05)
    assets['models/arch_gate.emd'] = arch_model(4.4, 4.6, 0.9, 2.4)
    assets['models/sat_dish.emd'] = satellite_dish_model(0.62)
    assets['models/antenna.emd'] = antenna_mast_model(4.2)
    assets['models/utility_pole.emd'] = utility_pole_model(8.4)
    assets['models/ac_unit.emd'] = ac_unit_model()
    assets['models/jeep.emd'] = jeep_model()
    assets['models/pallet.emd'] = pallet_model()
    assets['models/crate_stack.emd'] = crate_stack_model()

    # levels (.elvl version 2: sky panorama, fog range, playable bounds, invisible walls)
    levels = {}
    # Per-level sky + fog settings (fogEnd large: the world extends far beyond the play area)
    level_meta = {
        'proving_ground':       dict(sky='tex/sky_day.etx',    fog_start=90.0, fog_end=760.0),
        'night_proving_ground': dict(sky='tex/sky_night.etx',  fog_start=40.0, fog_end=420.0),
        'city_block':           dict(sky='tex/sky_dusk.etx',   fog_start=110.0, fog_end=900.0),
        'forest_mountain':      dict(sky='tex/sky_forest.etx', fog_start=55.0, fog_end=430.0),
        'winter_base':          dict(sky='tex/sky_winter.etx', fog_start=60.0, fog_end=460.0),
        'snd_test':             dict(sky='tex/sky_day.etx',    fog_start=90.0, fog_end=760.0),
        'arab_town':            dict(sky='tex/sky_desert.etx',  fog_start=105.0, fog_end=620.0),
        'downturn':             dict(sky='tex/sky_dusk.etx',   fog_start=90.0, fog_end=520.0),
        'bakaara':              dict(sky='tex/sky_desert.etx', fog_start=110.0, fog_end=560.0),
    }
    amb_day = open(os.path.join(ROOT, 'data', 'maps', 'ambient_day.lua'), encoding='utf-8').read()
    amb_nat = open(os.path.join(ROOT, 'data', 'maps', 'ambient_nature.lua'), encoding='utf-8').read()
    # Base maps carry only minimal ambience scripts (birds, distant aircraft); all real
    # gameplay logic lives in the map, never in the engine.  The night overlay adds its
    # own night ambience script (insects + aircraft) on top of the base floor.
    scripts_by_map = {
        'city_block': [('ambience', amb_day)],
        'forest_mountain': [('ambience', amb_day)],
        'winter_base': [('ambience', amb_day)],
        'arab_town': [('ambience', amb_day)],
        'downturn': [('ambience', amb_day)],
        'bakaara': [('ambience', amb_day)],
    }
    def build_level(fname, name, desc, sky, fog, flags, builder, scripts=None, depends=None):
        if scripts is None:
            scripts = scripts_by_map.get(fname, [])
        DECOS.clear()
        res = builder()
        boxes, props, wps, spawns, targets = res[:5]
        terrain = res[5] if len(res) > 5 else None
        enemy_spawns = res[6] if len(res) > 6 else None
        player_spawns = res[7] if len(res) > 7 else None
        meta = level_meta[fname]
        bmin, bmax = level_bounds(boxes)
        assets['maps/'+fname+'.elvl'] = make_elvl(name, 'Encombat', desc, sky, fog, flags, boxes, props, wps, spawns, targets,
                                                  sky_tex=meta['sky'], fog_start=meta['fog_start'], fog_end=meta['fog_end'],
                                                  bounds=(bmin, bmax), terrain=terrain, decos=list(DECOS),
                                                  depends=depends, scripts=scripts,
                                                  enemy_spawns=enemy_spawns, player_spawns=player_spawns)
        levels[fname] = (len(boxes), len(props), 'terrain %dx%d' % (terrain['nx'], terrain['nz']) if terrain else 'flat',
                         len(DECOS))

    # populate proving ground with every weapon on the stands & in the range
    boxes, props, _, spawns, targets = level_proving_ground()
    wps = []
    # 6 display tables (x=-28..22); each holds its guns in a 4x4 grid on the table top
    # (sub-columns 0.8 m apart in x, depth rows 1.6 m apart in z).  The spawn solve in
    # Game::spawnGroundWeapons() then rests each model's lowest point (the magazine) on
    # the table, so nothing floats and nothing is embedded.
    for i, wn in enumerate(wnames):
        col = i % 6; k = i // 6
        sx = -1.2 + 0.8 * (k % 4)
        sz = 20.0 + 1.6 * (k // 4)
        wps.append(([-28 + col * 10.0 + sx, 1.9, sz], wn, []))
    bmin, bmax = level_bounds(boxes)
    meta = level_meta['proving_ground']
    assets['maps/proving_ground.elvl'] = make_elvl('Полигон','Encombat','76 видов вооружения на стендах + тир с мишенями',0x9aaab8,0x9aaab8,0, boxes, props, wps, spawns, targets,
                                                    sky_tex=meta['sky'], fog_start=meta['fog_start'], fog_end=meta['fog_end'], bounds=(bmin, bmax), decos=list(DECOS),
                                                    scripts=[('ambience', amb_day)])
    levels['proving_ground'] = (len(boxes), len(props), 'flat', len(DECOS))
    DECOS.clear()
    boxes2, props2, _, spawns2, targets2 = level_night_proving_ground()
    meta = level_meta['night_proving_ground']
    assets['maps/night_proving_ground.elvl'] = make_elvl('Ночной полигон','Encombat','Ночной тир с ПНВ (N) и полным арсеналом',0x0b1218,0x0b1218,3, boxes2, props2, [], [], [],
                                                           sky_tex=meta['sky'], fog_start=meta['fog_start'], fog_end=meta['fog_end'],
                                                           depends=['proving_ground'], scripts=[('night_ambience', amb_nat)])
    levels['night_proving_ground'] = ('overlay:proving_ground', len(boxes2), 'flat')
    build_level('city_block','Участок города','Многоуровневый городской квартал с входимыми зданиями',0x8a97a3,0x8a97a3,0, level_city_block)
    build_level('forest_mountain','Лесной-горный ландшафт','Летний Кавказ: лес, горные склоны, укрытия',0x8fa8b8,0x8fa8b8,0, level_forest_mountain)
    build_level('winter_base','Военная база','Зимняя база в ледяных горах',0xb4c6d6,0xb4c6d6,0, level_winter_base)
    build_level('arab_town','Арабский город','Старый город: мечеть, базар, переулки, подвал и канал. Площадка выживания',0xc9b596,0xd6c3a2,0, level_arab_town)
    build_level('downturn','Разрушенный квартал','Разрушенные кварталы на закате. Площадка выживания',0xa88a74,0xa88a74,0, level_downturn)
    build_level('bakaara','Пустынный форт','Пустынный форт с рынком и башнями. Площадка выживания',0xd8c2a0,0xd8c2a0,0, level_bakaara)
    snd_script = open(os.path.join(ROOT, 'data', 'maps', 'snd_test.lua'), encoding='utf-8').read()
    build_level('snd_test','Тест 3D-звука','Скриптовый тестовый уровень: 18 направлений, орбита, Доплер',0x0d1014,0x0d1014,0, level_snd_test,
                scripts=[('snd_test', snd_script)])

    # pack custom archive .epk
    entries = []
    body = bytearray()
    hdr_size = 12 + len(assets) * (96 + 20)
    for name, blob in sorted(assets.items()):
        comp = zlib.compress(blob, 9)
        if len(comp) >= len(blob): comp = blob; flags = 0
        else: flags = 1
        nb = name.encode()
        assert len(nb) < 96
        off = hdr_size + len(body)
        body += comp
        entries.append((name, off, len(comp), len(blob), flags, crc32(blob)))
    ar = bytearray(b'ENCPAK1\0')
    ar += struct.pack('<I', len(entries))
    for name, off, sz, rawsz, flags, crc in entries:
        nb = name.encode()
        ar += nb + b'\0'*(96-len(nb))
        ar += struct.pack('<IIIII', off, sz, rawsz, flags, crc)
    ar += body
    open(os.path.join(out,'assets.epk'),'wb').write(ar)
    # also write loose level files (one file per level requirement)
    for name, blob in assets.items():
        if name.startswith('maps/'):
            open(os.path.join(out,name),'wb').write(blob)
    print('packed', len(entries), 'resources ->', os.path.join(out,'assets.epk'), os.path.getsize(os.path.join(out,'assets.epk')), 'bytes')
    print('levels:', levels)

if __name__ == '__main__': main()
