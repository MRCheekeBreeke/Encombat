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
    out = bytearray(nw*nh*4)
    for y in range(nh):
        sy = min(h-1, int(y * h / nh))
        for x in range(nw):
            sx = min(w-1, int(x * w / nw))
            si = (sy*w+sx)*4; di = (y*nw+x)*4
            out[di:di+4] = rgba[si:si+4]
    return out
