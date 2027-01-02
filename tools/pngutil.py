"""Minimal PNG reader/writer (8-bit RGB/RGBA) for the offline asset builder."""
import struct, zlib

def read_png(path):
    data = open(path, 'rb').read()
    assert data[:8] == b'\x89PNG\r\n\x1a\n', path
    pos = 8
    idat = bytearray()
    w = h = bd = ct = None
    while pos < len(data):
        ln = struct.unpack_from('>I', data, pos)[0]
        typ = data[pos+4:pos+8]
        body = data[pos+8:pos+8+ln]
        pos += 12 + ln
        if typ == b'IHDR':
            w, h, bd, ct, comp, filt, inter = struct.unpack('>IIBBBBB', body)
            assert bd == 8 and inter == 0, (bd, inter)
        elif typ == b'IDAT':
            idat += body
        elif typ == b'IEND':
            break
    ch = {0:1, 2:3, 3:1, 4:2, 6:4}[ct]
    raw = zlib.decompress(bytes(idat))
    stride = w * ch
    out = bytearray(h * stride)
    prev = bytearray(stride)
    p = 0
    for y in range(h):
        f = raw[p]; p += 1
        row = bytearray(raw[p:p+stride]); p += stride
        if f == 1:
            for i in range(ch, stride): row[i] = (row[i] + row[i-ch]) & 255
        elif f == 2:
            for i in range(stride): row[i] = (row[i] + prev[i]) & 255
        elif f == 3:
            for i in range(stride):
                a = row[i-ch] if i >= ch else 0
                row[i] = (row[i] + ((a + prev[i]) >> 1)) & 255
        elif f == 4:
            for i in range(stride):
                a = row[i-ch] if i >= ch else 0
                b = prev[i]
                c = prev[i-ch] if i >= ch else 0
                pa, pb, pc = abs(b-c), abs(a-c), abs(a+b-2*c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                row[i] = (row[i] + pr) & 255
        out[y*stride:(y+1)*stride] = row
        prev = row
    if ch == 3:
        rgba = bytearray(w*h*4)
        for i in range(w*h):
            rgba[i*4:i*4+3] = out[i*3:i*3+3]; rgba[i*4+3] = 255
        return w, h, rgba
    if ch == 1:
        rgba = bytearray(w*h*4)
        for i in range(w*h):
            v = out[i]; rgba[i*4:i*4+3] = bytes([v,v,v]); rgba[i*4+3] = 255
        return w, h, rgba
    if ch == 2:
        rgba = bytearray(w*h*4)
        for i in range(w*h):
            rgba[i*4:i*4+2] = out[i*2:i*2+2]; rgba[i*4+2:i*4+4] = b'\xff\xff'
        return w, h, rgba
    return w, h, out

def write_png(path, w, h, rgba):
    def chunk(t, b):
        return struct.pack('>I', len(b)) + t + b + struct.pack('>I', zlib.crc32(t+b) & 0xffffffff)
    raw = bytearray()
    for y in range(h):
        raw.append(0)
        raw += rgba[y*w*4:(y+1)*w*4]
    png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0))
    png += chunk(b'IDAT', zlib.compress(bytes(raw), 9)) + chunk(b'IEND', b'')
    open(path, 'wb').write(png)

def resize_rgba(w, h, rgba, nw, nh):
    # Bilinear resample (RGBA).  The old nearest-neighbour copy threw away 3 of every 4
    # source pixels on a 512->256 downscale: cliff rock and forest ground turned into
    # 2x2 colour blocks that read as flat mosaic tiling on the terrain.  Weights are
    # precomputed per column/row so the inner loop is a plain 4-channel mix.
    out = bytearray(nw * nh * 4)
    if w <= 0 or h <= 0 or nw <= 0 or nh <= 0:
        return out
    def span(n, m):
        sc = n / float(m)
        idx = []
        for i in range(m):
            f = (i + 0.5) * sc - 0.5
            if f < 0.0: f = 0.0
            a = int(f)
            if a >= n - 1:
                a = n - 1
            idx.append((a, min(n - 1, a + 1), f - a))
        return idx
    xs = span(w, nw)
    ys = span(h, nh)
    for y in range(nh):
        y0, y1, wy = ys[y]
        wy0 = 1.0 - wy
        r0 = y0 * w * 4
        r1 = y1 * w * 4
        dro = y * nw * 4
        for x in range(nw):
            x0, x1, wx = xs[x]
            wx0 = 1.0 - wx
            w00 = wx0 * wy0; w10 = wx * wy0
            w01 = wx0 * wy;  w11 = wx * wy
            a = r0 + x0 * 4; b = r0 + x1 * 4
            c = r1 + x0 * 4; d = r1 + x1 * 4
            o = dro + x * 4
            out[o]     = int(rgba[a]   * w00 + rgba[b]   * w10 + rgba[c]   * w01 + rgba[d]   * w11 + 0.5)
            out[o + 1] = int(rgba[a+1] * w00 + rgba[b+1] * w10 + rgba[c+1] * w01 + rgba[d+1] * w11 + 0.5)
            out[o + 2] = int(rgba[a+2] * w00 + rgba[b+2] * w10 + rgba[c+2] * w01 + rgba[d+2] * w11 + 0.5)
            out[o + 3] = int(rgba[a+3] * w00 + rgba[b+3] * w10 + rgba[c+3] * w01 + rgba[d+3] * w11 + 0.5)
    return out
