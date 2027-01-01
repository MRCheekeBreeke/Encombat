#!/usr/bin/env python3
"""Offline HRTF dataset packer: OpenAL Soft's default HRTF -> Encombat .ehrf.

Input:  tools/hrtf_sadie_ku100.mhr  (OpenAL Soft "Default HRTF.mhr", MinPHR03 container,
        derived from the SADIE II database, subject D1 / KU100, University of York,
        Apache-2.0 - see data/CREDITS_sounds.txt).
Output: data/hrtf/sadie_ku100.ehrf  (little-endian binary, also packed into assets.epk)

The .mhr file stores a measured, minimum-phase head-related impulse response (HRIR) per
direction at 48 kHz, one channel (the left ear); the right ear is the mirrored azimuth
(that is what OpenAL Soft's loader builds in memory as well).  This tool:
  * expands the left-only table into explicit (left, right) HRIR pairs,
  * resamples 48 kHz -> 44.1 kHz (4-point cubic; the mixer runs at 44.1 kHz),
  * truncates the tail to HRIR_TAPS samples (keeps >99.5% of the energy everywhere),
  * quantises the coefficients to int16 with one global scale,
  * writes the delays as fractional sample values at 44.1 kHz,
  * writes a makeup gain that equalises the loudness against the classic panning path.

Layout of the .ehrf file (little-endian):
    char[8]  "ENCHRF1\\0"
    u32      sampleRate            (44100)
    u32      taps                  (HRIR length in samples)
    u32      evCount               (elevation layers, -90..+90 degrees evenly)
    u32      total                 (sum of azCount = number of HRIRs)
    f32      normGain              (makeup gain so a diffuse field is as loud as 2D)
    f32      coefScale             (int16 coefficient -> float: divide by this)
    u16      azCount[evCount]      (azimuths per elevation layer, clockwise from front)
    f32      delay[total][2]       (left, right ear delay in samples, fractional)
    i16      coef[total][taps][2]  (left, right ear HRIR taps, interleaved)

Azimuth 0 = straight ahead, +90 deg = right, clockwise; elevation +90 = straight up.

  python3 tools/hrtf_pack.py            # write data/hrtf/sadie_ku100.ehrf
"""
import os
import struct
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MHR_PATH = os.path.join(ROOT, 'tools', 'hrtf_sadie_ku100.mhr')
OUT_RATE = 44100
HRIR_TAPS = 48
OUT_PATH = os.path.join(ROOT, 'data', 'hrtf', 'sadie_ku100.ehrf')


def read_mhr(path):
    """MinPHR03 reader (mono/left-only or stereo HRIR tables) -> (rate, fields, mono, delays)."""
    d = open(path, 'rb').read()
    assert d[:8] == b'MinPHR03', 'not a MinPHR03 file: ' + path
    pos = 8
    rate, = struct.unpack('<I', d[pos:pos + 4]); pos += 4
    channel_type, hrir_size, fd_count = d[pos], d[pos + 1], d[pos + 2]; pos += 3
    assert channel_type in (0, 1), 'unsupported channel type'
    channels = 1 if channel_type == 0 else 2
    fields = []
    for _ in range(fd_count):
        dist, = struct.unpack('<H', d[pos:pos + 2]); pos += 2
        ev = d[pos]; pos += 1
        az = list(d[pos:pos + ev]); pos += ev
        fields.append((dist, ev, az))
    total = sum(sum(a) for _, _, a in fields)
    coef = np.zeros((total, hrir_size), dtype=np.float64)
    for i in range(total):
        for j in range(hrir_size):
            b = d[pos:pos + 3 * channels]; pos += 3 * channels
            v = b[0] | (b[1] << 8) | (b[2] << 16)
            if v & 0x800000:
                v -= 0x1000000
            coef[i, j] = v / 8388608.0
    delays = np.frombuffer(d[pos:pos + total * channels], dtype=np.uint8).astype(np.float64) / 4.0
    delays = delays.reshape(total, channels)
    return rate, fields, coef, delays


def resample_cubic(h, n_out, ratio):
    """4-point Catmull-Rom interpolation of one HRIR array along the time axis.

    ratio = out_rate / in_rate.  `h` is (count, taps); returns (count, n_out)."""
    pad = 8
    hp = np.concatenate([np.zeros((h.shape[0], pad)), h, np.zeros((h.shape[0], pad + 4))], axis=1)
    x = np.arange(n_out) / ratio
    i0 = np.floor(x).astype(int)
    f = x - i0
    idx = i0 + pad
    p0 = hp[:, idx - 1]; p1 = hp[:, idx]; p2 = hp[:, idx + 1]; p3 = hp[:, idx + 2]
    c0 = p1
    c1 = 0.5 * (p2 - p0)
    c2 = p0 - 2.5 * p1 + 2 * p2 - 0.5 * p3
    c3 = -0.5 * p0 + 1.5 * p1 - 1.5 * p2 + 0.5 * p3
    return ((c3 * f + c2) * f + c1) * f + c0


def build(mhr_path=MHR_PATH):
    rate, fields, mono, delays = read_mhr(mhr_path)
    assert len(fields) == 1, 'only single-distance HRTF sets are supported'
    _, ev_count, az_counts = fields[0]

    # Expand the left-only table into (left, right) pairs.  The stored table is the LEFT
    # ear response at azimuth az (clockwise from front); the right ear at that azimuth is
    # the left-ear response of the mirrored azimuth (azcount - az) % azcount.
    n_total = sum(az_counts)
    left = np.zeros((n_total, mono.shape[1]))
    right = np.zeros((n_total, mono.shape[1]))
    dleft = np.zeros(n_total)
    dright = np.zeros(n_total)
    base = 0
    for n in az_counts:
        for j in range(n):
            rj = (n - j) % n
            left[base + j] = mono[base + j]
            right[base + j] = mono[base + rj]
            dleft[base + j] = delays[base + j, 0]
            dright[base + j] = delays[base + rj, 0]
        base += n

    ratio = OUT_RATE / float(rate)
    taps = HRIR_TAPS
    rl = resample_cubic(left, taps, ratio)
    rr = resample_cubic(right, taps, ratio)
    # Delays are propagation times; scale them with the sample rate (keep the fraction).
    dleft = dleft * ratio
    dright = dright * ratio

    # Global quantisation: one scale for every coefficient so relative levels between
    # directions (the head shadow, the pinna gain) survive exactly.
    peak = max(float(np.abs(rl).max()), float(np.abs(rr).max()))
    scale = peak / 32767.0 if peak > 0 else 1.0
    ql = np.clip(np.round(rl / scale), -32767, 32767).astype('<i2')
    qr = np.clip(np.round(rr / scale), -32767, 32767).astype('<i2')

    # Loudness parity with the classic panner: a diffuse field must have the same RMS
    # energy as a pan-law source.  Energy here = sum over taps of L^2+R^2; the classic
    # constant-power centre pan gives 0.5+0.5 = 1.0.
    energy = (rl ** 2).sum(axis=1) + (rr ** 2).sum(axis=1)
    diffuse = float(energy.mean())
    norm_gain = 1.0 / np.sqrt(diffuse) if diffuse > 1e-9 else 1.0

    hdr = bytearray(b'ENCHRF1\x00')
    hdr += struct.pack('<IIII', OUT_RATE, taps, ev_count, n_total)
    hdr += struct.pack('<ff', norm_gain, scale)
    for n in az_counts:
        hdr += struct.pack('<H', n)
    hdr += struct.pack('<%df' % (n_total * 2), *np.stack([dleft, dright], axis=1).reshape(-1))
    coefs = np.stack([ql, qr], axis=2).reshape(-1)   # interleave L,R
    # int16 with a forced little-endian byte order
    litle = np.ascontiguousarray(coefs.astype('<i2'))
    hdr += litle.tobytes()
    return bytes(hdr), dict(rate=rate, out_rate=OUT_RATE, taps=taps, ev_count=ev_count,
                            total=n_total, norm_gain=norm_gain, coef_scale=scale,
                            energy_min=float(energy.min()), energy_max=float(energy.max()),
                            diffuse=diffuse)


def build_blob():
    """Called by tools/make_assets.py: returns (blob, info)."""
    blob, info = build()
    return blob, info


def main():
    blob, info = build()
    os.makedirs(os.path.dirname(OUT_PATH), exist_ok=True)
    with open(OUT_PATH, 'wb') as f:
        f.write(blob)
    print('wrote', OUT_PATH, len(blob), 'bytes')
    print('source %.0f Hz -> %d Hz, %d HRIRs, %d taps, ev layers %d, norm gain %.3f, '
          'coef scale %.6f, diffuse energy %.4f' %
          (info['rate'], info['out_rate'], info['total'], info['taps'], info['ev_count'],
           info['norm_gain'], info['coef_scale'], info['diffuse']))
    return 0


if __name__ == '__main__':
    sys.exit(main())
