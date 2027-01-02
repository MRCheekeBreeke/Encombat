"""Procedural mesh primitives for the offline asset compiler.

Everything returns flat lists of triangle vertices in the .emd vertex format:
    (pos3, normal3, uv2, color3)
Vertices are emitted triangle by triangle (three consecutive entries per triangle),
matching the sequential index table written by make_emd().

The primitives exist so world props, trees, vehicles and weapon view models are built
from chamfered boxes, cylinders and displaced spheres instead of raw cubes.
"""
import math, random

# ------------------------------------------------------------------ helpers
def _sub(a, b): return (a[0]-b[0], a[1]-b[1], a[2]-b[2])
def _add(a, b): return (a[0]+b[0], a[1]+b[1], a[2]+b[2])
def _mul(a, s): return (a[0]*s, a[1]*s, a[2]*s)
def _dot(a, b): return a[0]*b[0] + a[1]*b[1] + a[2]*b[2]
def _cross(a, b): return (a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0])
def _len(a): return math.sqrt(_dot(a, a))
def _norm(a):
    l = _len(a)
    if l < 1e-9: return (0.0, 1.0, 0.0)
    return (a[0]/l, a[1]/l, a[2]/l)

def _tri(p0, p1, p2, n0, n1, n2, uv0, uv1, uv2, col):
    return [(p0, n0, uv0, col), (p1, n1, uv1, col), (p2, n2, uv2, col)]

def _quad(p0, p1, p2, p3, n, uv0, uv1, uv2, uv3, col):
    return _tri(p0, p1, p2, n, n, n, uv0, uv1, uv2, col) + _tri(p0, p2, p3, n, n, n, uv0, uv2, uv3, col)

def flat_normal(p0, p1, p2):
    return _norm(_cross(_sub(p1, p0), _sub(p2, p0)))

def transform(tris, translate=(0,0,0), rot_y=0.0, rot_x=0.0, rot_z=0.0, scale=(1,1,1)):
    """Rigid transform of a triangle list (positions and normals)."""
    sx, sy, sz = scale
    cy, sy_ = math.cos(rot_y), math.sin(rot_y)
    cx, sx_ = math.cos(rot_x), math.sin(rot_x)
    cz, sz_ = math.cos(rot_z), math.sin(rot_z)
    def rp(p):
        x, y, z = p[0]*sx, p[1]*sy, p[2]*sz
        # X rotation
        y, z = y*cx - z*sx_, y*sx_ + z*cx
        # Z rotation
        x, y = x*cz - y*sz_, x*sz_ + y*cz
        # Y rotation
        x, z = x*cy + z*sy_, -x*sy_ + z*cy
        return (x + translate[0], y + translate[1], z + translate[2])
    def rn(n):
        x, y, z = n[0]/ (sx if abs(sx)>1e-9 else 1.0), n[1]/(sy if abs(sy)>1e-9 else 1.0), n[2]/(sz if abs(sz)>1e-9 else 1.0)
        y, z = y*cx - z*sx_, y*sx_ + z*cx
        x, y = x*cz - y*sz_, x*sz_ + y*cz
        x, z = x*cy + z*sy_, -x*sy_ + z*cy
        return _norm((x, y, z))
    out = []
    for p, n, uv, c in tris:
        out.append((rp(p), rn(n), uv, c))
    return out

# ------------------------------------------------------------------ boxes
def box_tris(center, size, color=(1,1,1), uvscale=1.0):
    """Plain axis-aligned box (kept for compatibility with the old asset code)."""
    cx, cy, cz = center; hx, hy, hz = size[0]*0.5, size[1]*0.5, size[2]*0.5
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
        uv = [(0,0),(uvdim[0]*uvscale,0),(uvdim[0]*uvscale,uvdim[1]*uvscale),(0,uvdim[1]*uvscale)]
        tris += _quad(pts[0], pts[1], pts[2], pts[3], n, uv[0], uv[1], uv[2], uv[3], color)
    return tris

def bevel_box(center, size, bevel, color=(1,1,1), uvscale=1.0, taper=0.0):
    """Box with chamfered edges and corners (6 faces + 12 chamfer strips + 8 corner tris).

    `bevel` is the cut width on each face; clamped to 45% of the smallest half extent.
    `taper` optionally shrinks the +Y face in X/Z (0 = straight, 0.3 = tapered top) so
    housings, hoods and grips stop reading as cubes.
    """
    cx, cy, cz = center
    hx, hy, hz = size[0]*0.5, size[1]*0.5, size[2]*0.5
    b = max(1e-4, min(bevel, hx*0.45, hy*0.45, hz*0.45))
    # top/bottom scale factors (taper narrows the top)
    tx, tz = 1.0 - taper, 1.0 - taper
    def sx(f): return hx*f, hz*f
    # 24 vertices: for each corner sign (sx_,sy_,sz_) three points, one per adjacent chamfer.
    V = {}
    for sx_ in (-1, 1):
        for sy_ in (-1, 1):
            for sz_ in (-1, 1):
                fx = 1.0 if sy_ < 0 else tx
                fz = 1.0 if sy_ < 0 else tz
                ex, ez = hx*fx, hz*fz
                # point on the X-face (inset in Y and Z)
                V[(sx_,sy_,sz_,'x')] = (cx + sx_*ex,     cy + sy_*(hy-b), cz + sz_*(ez-b))
                # point on the Y-face (inset in X and Z)
                V[(sx_,sy_,sz_,'y')] = (cx + sx_*(ex-b), cy + sy_*hy,     cz + sz_*(ez-b))
                # point on the Z-face (inset in X and Y)
                V[(sx_,sy_,sz_,'z')] = (cx + sx_*(ex-b), cy + sy_*(hy-b), cz + sz_*ez)
    tris = []
    def uvfor(p, axis):
        # planar UVs from the two axes that are not `axis`
        if axis == 0: return (p[2]*uvscale, p[1]*uvscale)
        if axis == 1: return (p[0]*uvscale, p[2]*uvscale)
        return (p[0]*uvscale, p[1]*uvscale)
    # --- 6 main faces
    for s in (-1, 1):
        for axis in (0, 1, 2):
            # gather the four 'x/y/z' points on this face
            key = 'xyz'[axis]
            pts = []
            for a in (-1, 1):
                for c in (-1, 1):
                    if axis == 0: p = V[(s, a, c, 'x')]
                    elif axis == 1: p = V[(a, s, c, 'y')]
                    else: p = V[(a, c, s, 'z')]
                    pts.append(p)
            # order them around the face: (-,-), (+,-), (+,+), (-,+)
            p0, p1, p2, p3 = pts[0], pts[1], pts[3], pts[2]
            # flat normal from the actual quad, flipped to face outward (tapered faces tilt)
            n = flat_normal(p0, p1, p2)
            outward = [0.0, 0.0, 0.0]; outward[axis] = float(s)
            if _dot(n, outward) < 0.0: n = _mul(n, -1.0)
            uv = [uvfor(p, axis) for p in (p0, p1, p2, p3)]
            tris += _quad(p0, p1, p2, p3, n, uv[0], uv[1], uv[2], uv[3], color)
    # --- 12 edge chamfers
    # edges parallel to each axis
    for axis in (0, 1, 2):
        o1, o2 = [a for a in (0, 1, 2) if a != axis]
        for s1 in (-1, 1):
            for s2 in (-1, 1):
                # quad between face o1 and face o2 along this edge; the two ends along `axis`
                q = []
                for sa in (-1, 1):
                    # endpoint on the o1 face: inset along axis and o2
                    def mk(on_face):
                        idx = [None, None, None]
                        idx[axis] = sa
                        idx[o1] = s1
                        idx[o2] = s2
                        if on_face == o1: p = V[(idx[0], idx[1], idx[2], 'xyz'[o1])]
                        else: p = V[(idx[0], idx[1], idx[2], 'xyz'[o2])]
                        return p
                    q.append((mk(o1), mk(o2)))
                (a0, b0), (a1, b1) = q  # a* on face o1, b* on face o2, at axis = -1 / +1
                n = [0.0, 0.0, 0.0]; n[o1] = float(s1); n[o2] = float(s2)
                n = _norm((n[0], n[1], n[2]))
                pts = (a0, b0, b1, a1)
                uv = [uvfor(p, o1) for p in pts]
                tris += _quad(pts[0], pts[1], pts[2], pts[3], n, uv[0], uv[1], uv[2], uv[3], color)
    # --- 8 corner triangles
    for sx_ in (-1, 1):
        for sy_ in (-1, 1):
            for sz_ in (-1, 1):
                p0 = V[(sx_, sy_, sz_, 'x')]
                p1 = V[(sx_, sy_, sz_, 'y')]
                p2 = V[(sx_, sy_, sz_, 'z')]
                n = _norm((float(sx_), float(sy_), float(sz_)))
                uv = [uvfor(p, 1) for p in (p0, p1, p2)]
                tris += _tri(p0, p1, p2, n, n, n, uv[0], uv[1], uv[2], color)
    return tris

# ------------------------------------------------------------------ round shapes
def cyl(p0, p1, r0, r1, segs=12, color=(1,1,1), uvscale=1.0, caps=True, cap_color=None):
    """Tapered cylinder from p0 (radius r0) to p1 (radius r1)."""
    if isinstance(r1, (int, float)) is False:
        raise TypeError('r1 must be a number')
    axis = _sub(p1, p0)
    L = _len(axis)
    if L < 1e-9: return []
    a = (axis[0]/L, axis[1]/L, axis[2]/L)
    # build an orthonormal frame
    ref = (0.0, 1.0, 0.0) if abs(a[1]) < 0.9 else (1.0, 0.0, 0.0)
    u = _norm(_cross(a, ref))
    v = _cross(a, u)
    circ = 2.0 * math.pi * max(r0, r1)
    tris = []
    ring0, ring1, nr = [], [], []
    for i in range(segs + 1):
        ang = 2.0 * math.pi * i / segs
        dirv = (u[0]*math.cos(ang) + v[0]*math.sin(ang),
                u[1]*math.cos(ang) + v[1]*math.sin(ang),
                u[2]*math.cos(ang) + v[2]*math.sin(ang))
        ring0.append(_add(p0, _mul(dirv, r0)))
        ring1.append(_add(p1, _mul(dirv, r1)))
        # side normal takes the taper into account
        slope = (r0 - r1) / L
        nr.append(_norm(_add(dirv, _mul(a, slope))))
    for i in range(segs):
        j = i + 1
        u0, u1 = (i / segs) * circ * uvscale, (j / segs) * circ * uvscale
        tris += _tri(ring0[i], ring1[i], ring1[j], nr[i], nr[i], nr[j], (u0, 0.0), (u0, L*uvscale), (u1, L*uvscale), color)
        tris += _tri(ring0[i], ring1[j], ring0[j], nr[i], nr[j], nr[j], (u0, 0.0), (u1, L*uvscale), (u1, 0.0), color)
    if caps:
        cc = cap_color if cap_color is not None else color
        for (center, r, n, flip) in ((p0, r0, _mul(a, -1.0), True), (p1, r1, a, False)):
            if r <= 1e-6: continue
            for i in range(segs):
                ang0 = 2.0 * math.pi * i / segs
                ang1 = 2.0 * math.pi * (i + 1) / segs
                d0 = _add(center, _add(_mul(u, math.cos(ang0)*r), _mul(v, math.sin(ang0)*r)))
                d1 = _add(center, _add(_mul(u, math.cos(ang1)*r), _mul(v, math.sin(ang1)*r)))
                ruv = 2.0 * r * uvscale
                if flip:
                    tris += _tri(center, d1, d0, n, n, n, (0.0, 0.0), (ruv, 0.0), (0.0, ruv), cc)
                else:
                    tris += _tri(center, d0, d1, n, n, n, (0.0, 0.0), (0.0, ruv), (ruv, 0.0), cc)
    return tris

def sphere(center, radii, rings=6, segs=10, color=(1,1,1), uvscale=1.0, jitter=0.0, seed=1):
    """Ellipsoid. With `jitter` > 0 the radius is perturbed per vertex (rock/foliage blob)."""
    cx, cy, cz = center
    rx, ry, rz = radii
    rnd = random.Random(seed)
    # vertex grid: (rings+1) x (segs+1)
    pts, nrms = [], []
    for r in range(rings + 1):
        phi = math.pi * r / rings
        rowp, rown = [], []
        for s in range(segs + 1):
            th = 2.0 * math.pi * s / segs
            nx = math.sin(phi) * math.cos(th)
            ny = math.cos(phi)
            nz = math.sin(phi) * math.sin(th)
            k = 1.0
            if jitter > 0.0 and 0 < r < rings:
                k = 1.0 + rnd.uniform(-jitter, jitter)
            p = (cx + nx*rx*k, cy + ny*ry*k, cz + nz*rz*k)
            rowp.append(p)
            rown.append(_norm((nx/rx, ny/ry, nz/rz)))
        pts.append(rowp); nrms.append(rown)
    tris = []
    for r in range(rings):
        for s in range(segs):
            p00, p10 = pts[r][s], pts[r+1][s]
            p01, p11 = pts[r][s+1], pts[r+1][s+1]
            n00, n10, n01, n11 = nrms[r][s], nrms[r+1][s], nrms[r][s+1], nrms[r+1][s+1]
            u00 = (s / segs) * 2.0 * math.pi * max(rx, rz) * uvscale
            u01 = ((s+1) / segs) * 2.0 * math.pi * max(rx, rz) * uvscale
            v00 = (r / rings) * math.pi * ry * uvscale
            v10 = ((r+1) / rings) * math.pi * ry * uvscale
            # r == 0 is the top pole: the quad (p00 == p01, collapsed) is the fan triangle
            # p00-p10-p11.  r == rings-1 is the bottom pole: the fan triangle is p00-p11-p01.
            # The old conditions were swapped (`if r > 0` skipped the top fan and drew a
            # degenerate tri, `if r < rings-1` did the same at the bottom), which left a hole
            # at each pole of every sphere/rock/blob.
            if r < rings - 1:
                tris += _tri(p00, p10, p11, n00, n10, n11, (u00, v00), (u00, v10), (u01, v10), color)
            if r > 0:
                tris += _tri(p00, p11, p01, n00, n11, n01, (u00, v00), (u01, v10), (u01, v00), color)
    return tris

def cone(base_center, radius, height, segs=10, color=(1,1,1), uvscale=1.0, jag=0.0, seed=3):
    """Cone standing on +Y from base_center. `jag` randomises the rim radius (fir tiers)."""
    cx, cy, cz = base_center
    rnd = random.Random(seed)
    apex = (cx, cy + height, cz)
    rim = []
    for i in range(segs + 1):
        ang = 2.0 * math.pi * i / segs
        r = radius * (1.0 + (rnd.uniform(-jag, jag) if jag > 0 and i < segs else 0.0))
        rim.append((cx + math.cos(ang) * r, cy, cz + math.sin(ang) * r))
    slope = radius / max(1e-6, height)
    circ = 2.0 * math.pi * radius
    tris = []
    for i in range(segs):
        a, b = rim[i], rim[i+1]
        # outward normal: radial + up
        mx = 0.5*(a[0]+b[0]) - cx; mz = 0.5*(a[2]+b[2]) - cz
        ml = math.hypot(mx, mz) or 1.0
        n = _norm((mx/ml, slope, mz/ml))
        u0, u1 = (i / segs) * circ * uvscale, ((i+1) / segs) * circ * uvscale
        tris += _tri(apex, a, b, n, n, n, ((u0+u1)*0.5, 0.0), (u0, height*uvscale), (u1, height*uvscale), color)
    return tris

def disc(center, normal, radius, segs=12, color=(1,1,1), uvscale=1.0):
    """Flat disc facing `normal`."""
    c = center
    n = _norm(normal)
    ref = (0.0, 1.0, 0.0) if abs(n[1]) < 0.9 else (1.0, 0.0, 0.0)
    u = _norm(_cross(n, ref)); v = _cross(n, u)
    tris = []
    for i in range(segs):
        a0 = 2.0 * math.pi * i / segs
        a1 = 2.0 * math.pi * (i + 1) / segs
        p0 = _add(c, _add(_mul(u, math.cos(a0)*radius), _mul(v, math.sin(a0)*radius)))
        p1 = _add(c, _add(_mul(u, math.cos(a1)*radius), _mul(v, math.sin(a1)*radius)))
        ruv = 2.0 * radius * uvscale
        tris += _tri(c, p0, p1, n, n, n, (0.0, 0.0), (ruv, 0.0), (0.0, ruv), color)
    return tris

def rock(center, radius, color=(1,1,1), seed=5, uvscale=1.0, squash=0.75, lumps=0.22):
    """Displaced sphere used for boulders (round silhouette, irregular surface)."""
    rnd = random.Random(seed)
    rings, segs = 5, 9
    rx, ry, rz = radius * rnd.uniform(0.9, 1.15), radius * squash * rnd.uniform(0.85, 1.1), radius * rnd.uniform(0.85, 1.15)
    # per-latitude lumpiness so the silhouette is not a perfect ellipsoid
    pts = []
    for r in range(rings + 1):
        phi = math.pi * r / rings
        row = []
        for s in range(segs):
            th = 2.0 * math.pi * s / segs
            nx, ny, nz = math.sin(phi) * math.cos(th), math.cos(phi), math.sin(phi) * math.sin(th)
            # The lump term depends on `th`, so it must NOT be applied on the pole rings
            # (phi = 0 and phi = pi): the pole row would stop being a single point and the
            # fan triangles around it would leave a slit (the "hole" in the top of a rock).
            lump = 1.0 if (r == 0 or r == rings) else \
                1.0 + lumps * (math.sin(nx*3.1 + seed) * math.cos(nz*2.7 + seed*0.7) + 0.6*math.sin(ny*4.3 + th*2.0))
            row.append((center[0] + nx*rx*lump, center[1] + ny*ry*lump, center[2] + nz*rz*lump, nx, ny, nz))
        pts.append(row)
    tris = []
    def nn(p):
        d = _sub(p, center)
        return _norm((d[0]/rx, d[1]/ry, d[2]/rz))
    for r in range(rings):
        for s in range(segs):
            s2 = (s + 1) % segs
            a = pts[r][s][:3]; b = pts[r+1][s][:3]; c = pts[r+1][s2][:3]; d = pts[r][s2][:3]
            na, nb, nc, nd = nn(a), nn(b), nn(c), nn(d)
            def uv(p):
                return (math.atan2(p[2]-center[2], p[0]-center[0]) * radius * uvscale + 0.5*radius*uvscale,
                        (p[1]-center[1]) * uvscale)
            # Pole rings (r == 0, r == rings-1) collapse to a single point: only the fan
            # triangle is real there.  See the comment in sphere(): the conditions used to
            # be swapped and every boulder was open at the top and bottom.
            if r < rings - 1:
                tris += _tri(a, b, c, na, nb, nc, uv(a), uv(b), uv(c), color)
            if r > 0:
                tris += _tri(a, c, d, na, nc, nd, uv(a), uv(c), uv(d), color)
    return tris

def card(center, width, height, color=(1,1,1), yaw=0.0, pitch=0.0, double=True):
    """Textured quad (foliage card). UV 0..1 across the whole quad."""
    cx, cy, cz = center
    hw, hh = width * 0.5, height * 0.5
    cp, sp = math.cos(pitch), math.sin(pitch)
    cy_, sy_ = math.cos(yaw), math.sin(yaw)
    def P(x, y):
        # local quad: x right, y up; pitch tilts around the right axis, yaw turns around Y
        ry = y * cp
        rz = y * sp
        wx = x * cy_ + rz * sy_
        wz = -x * sy_ + rz * cy_
        return (cx + wx, cy + ry, cz + wz)
    n = _norm((sy_ * cp, sp, cy_ * cp))
    p0, p1, p2, p3 = P(-hw, -hh), P(hw, -hh), P(hw, hh), P(-hw, hh)
    tris = _quad(p0, p1, p2, p3, n, (0, 1), (1, 1), (1, 0), (0, 0), color)
    if double:
        tris += _quad(p0, p3, p2, p1, _mul(n, -1.0), (0, 1), (0, 0), (1, 0), (1, 1), color)
    return tris

def ridge(center, radius_x, radius_z, height, rings=5, segs=12, seed=7, color=(1,1,1), uvscale=0.12,
          peak_off=(0.0, 0.0), snow_line=0.0, snow_color=None, jag=0.35):
    """Mountain ridge: a radial heightfield dome with a noisy silhouette.

    The summit sits at `peak_off` (fraction of the radius) and the profile falls off as a
    power curve, so the flanks are concave and the crest is sharp-ish rather than a box.
    A second smaller shoulder bump is mixed in for asymmetry.
    """
    rnd = random.Random(seed)
    cx, cy, cz = center
    px, pz = peak_off
    # vertex grid: rings x segs (ring 0 = summit point)
    pts = []
    for r in range(rings + 1):
        t = r / rings                     # 0 at summit, 1 at rim
        row = []
        for s in range(segs):
            a = 2.0 * math.pi * s / segs
            # radial noise so the rim is not a circle
            jr = 1.0 + jag * (math.sin(a * 3.0 + seed) * 0.5 + 0.5) * 0.6 + rnd.uniform(-0.08, 0.08) * t
            rr = t * jr
            x = cx + px * radius_x + math.cos(a) * rr * radius_x
            z = cz + pz * radius_z + math.sin(a) * rr * radius_z
            # profile: steep near the top, flattening toward the base
            prof = (1.0 - t) ** 1.7
            # shoulder bump for an asymmetric ridge (only on one side)
            bump = 0.22 * max(0.0, math.cos(a - 1.1)) * math.sin(t * math.pi) ** 1.2
            h = height * (prof + bump)
            row.append((x, cy + h, z))
        pts.append(row)
    tris = []
    def nrm(p, t):
        # approximate normal from the dome slope
        d = ((p[0] - (cx + px * radius_x)) / max(1e-4, radius_x),
             (p[1] - cy) / max(1e-4, height),
             (p[2] - (cz + pz * radius_z)) / max(1e-4, radius_z))
        n = _norm((d[0] * 0.7, 0.85, d[2] * 0.7))
        return n
    def uv(p):
        return (p[0] * uvscale + 0.5, p[2] * uvscale + 0.5)
    def shade(p):
        if snow_color is not None and snow_line > 0.0:
            k = (p[1] - cy) / max(1e-4, height)
            if k > snow_line:
                return snow_color
        return color
    # summit fan (ring 0 collapsed to a small cap)
    for s in range(segs):
        s2 = (s + 1) % segs
        a = pts[0][s]; b = pts[1][s]; c = pts[1][s2]
        tris += _tri(a, b, c, nrm(a, 0), nrm(b, 1), nrm(c, 1), uv(a), uv(b), uv(c), shade(a))
    for r in range(1, rings):
        for s in range(segs):
            s2 = (s + 1) % segs
            a = pts[r][s]; b = pts[r + 1][s]; c = pts[r + 1][s2]; d = pts[r][s2]
            na, nb, nc, nd = nrm(a, r), nrm(b, r + 1), nrm(c, r + 1), nrm(d, r)
            tris += _tri(a, b, c, na, nb, nc, uv(a), uv(b), uv(c), shade(a))
            tris += _tri(a, c, d, na, nc, nd, uv(a), uv(c), uv(d), shade(a))
    # Close the footprint: the last ring is an open loop of rim vertices, so a mountain
    # seen from the side (a boulder-sized ridge, the near escarpment) showed a hollow
    # shell with a slit between the rim and the ground.  A fan to the skirt centre seals
    # it into a single-sided closed bowl: the rim vertices are reused (no duplicate
    # walls), and the centre is pushed below the rim by a small skirt depth.
    skirt = cy - max(0.05 * height, 0.4)
    cen = (cx + px * radius_x, skirt, cz + pz * radius_z)
    for s in range(segs):
        s2 = (s + 1) % segs
        a = pts[rings][s]; b = pts[rings][s2]
        ncen = _norm(((cen[0] - (cx + px * radius_x)) / max(1e-4, radius_x),
                      -0.35,
                      (cen[2] - (cz + pz * radius_z)) / max(1e-4, radius_z)))
        tris += _tri(cen, b, a, ncen, nrm(b, rings), nrm(a, rings),
                     uv(cen), uv(b), uv(a), shade(a))
    return tris


# ------------------------------------------------------------------ helpers for detail
def extrude_2d(pts, z0, z1, color=(1, 1, 1), cap=True, side_color=None, side_only=False, cap_color=None):
    """Extrude a convex-ish 2D outline (list of (x,y), counter-clockwise) along Z.

    Used for weapon silhouettes: receivers, stocks and handguards are extruded profiles
    instead of stacked boxes, which is what makes a gun read as machined hardware rather
    than a pile of bricks.
    """
    if len(pts) < 3:
        return []
    # ensure CCW
    area = 0.0
    for i in range(len(pts)):
        x0, y0 = pts[i]; x1, y1 = pts[(i + 1) % len(pts)]
        area += x0 * y1 - x1 * y0
    if area < 0:
        pts = list(reversed(pts))
    n = len(pts)
    tris = []
    side_col = side_color if side_color is not None else color
    cap_col = cap_color if cap_color is not None else color
    # side quads
    for i in range(n):
        x0, y0 = pts[i]; x1, y1 = pts[(i + 1) % n]
        dx, dy = x1 - x0, y1 - y0
        ln = math.hypot(dx, dy)
        if ln < 1e-9:
            continue
        nx, ny = dy / ln, -dx / ln            # outward normal for CCW outline
        a = (x0, y0, z0); b = (x1, y1, z0); c = (x1, y1, z1); d = (x0, y0, z1)
        u0, u1 = 0.0, ln
        nrm = (nx, ny, 0.0)
        if not side_only:
            tris += _tri(a, b, c, nrm, nrm, nrm, (u0, z0), (u1, z0), (u1, z1), side_col)
            tris += _tri(a, c, d, nrm, nrm, nrm, (u0, z0), (u1, z1), (u0, z1), side_col)
        else:
            tris += _tri(a, b, c, nrm, nrm, nrm, (u0, z0), (u1, z0), (u1, z1), side_col)
            tris += _tri(a, c, d, nrm, nrm, nrm, (u0, z0), (u1, z1), (u0, z1), side_col)
    if cap:
        # fan triangulation around the centroid (works for convex and mildly concave outlines)
        cx = sum(p[0] for p in pts) / n
        cy = sum(p[1] for p in pts) / n
        for zz, nz in ((z1, (0, 0, 1)), (z0, (0, 0, -1))):
            for i in range(n):
                x0, y0 = pts[i]; x1, y1 = pts[(i + 1) % n]
                p0 = (cx, cy, zz); p1 = (x0, y0, zz); p2 = (x1, y1, zz)
                if nz[2] > 0:
                    tris += _tri(p0, p1, p2, nz, nz, nz, (cx, cy), (x0, y0), (x1, y1), cap_col)
                else:
                    tris += _tri(p0, p2, p1, nz, nz, nz, (cx, cy), (x1, y1), (x0, y0), cap_col)
    return tris


def lathe(profile, axis='z', center=(0, 0, 0), segs=14, color=(1, 1, 1), uvscale=1.0, cap_start=True, cap_end=True):
    """Surface of revolution around X, Y or Z from a (radius, along) profile list.

    `profile` points: (r, t) where t runs along the axis. Used for barrels, muzzle brakes,
    scope tubes, suppressors and grenade bodies (rounded tips instead of flat cylinders).
    """
    tris = []
    cx, cy, cz = center
    n = len(profile)
    def P(r, t, ang):
        ca, sa = math.cos(ang), math.sin(ang)
        if axis == 'z':
            return (cx + r * ca, cy + r * sa, cz + t)
        if axis == 'y':
            return (cx + r * ca, cz + r * sa, cy + t)
        return (cx + t, cy + r * ca, cz + r * sa)
    def N(r, t, ang):
        ca, sa = math.cos(ang), math.sin(ang)
        if axis == 'z':
            return (ca, sa, 0.0)
        if axis == 'y':
            return (ca, 0.0, sa)
        return (0.0, ca, sa)
    for i in range(n - 1):
        r0, t0 = profile[i]; r1, t1 = profile[i + 1]
        for s in range(segs):
            a0 = s / float(segs) * 2.0 * math.pi
            a1 = (s + 1) / float(segs) * 2.0 * math.pi
            p00 = P(r0, t0, a0); p01 = P(r0, t0, a1)
            p10 = P(r1, t1, a0); p11 = P(r1, t1, a1)
            n00 = N(r0, t0, a0); n01 = N(r0, t0, a1)
            n10 = N(r1, t1, a0); n11 = N(r1, t1, a1)
            uv00 = (t0 * uvscale, a0 * 0.35); uv01 = (t0 * uvscale, a1 * 0.35)
            uv10 = (t1 * uvscale, a0 * 0.35); uv11 = (t1 * uvscale, a1 * 0.35)
            tris += _tri(p00, p01, p11, n00, n01, n11, uv00, uv01, uv11, color)
            tris += _tri(p00, p11, p10, n00, n11, n10, uv00, uv11, uv10, color)
    if cap_start and profile[0][0] > 1e-5:
        r, t = profile[0]
        nrm = (0, 0, -1) if axis == 'z' else ((0, -1, 0) if axis == 'y' else (-1, 0, 0))
        c = P(0.0, t, 0.0)
        for s in range(segs):
            a0 = s / float(segs) * 2.0 * math.pi
            a1 = (s + 1) / float(segs) * 2.0 * math.pi
            p0 = P(r, t, a0); p1 = P(r, t, a1)
            tris += _tri(c, p1, p0, nrm, nrm, nrm, (0, 0), (1, 0), (0, 1), color)
    if cap_end and profile[-1][0] > 1e-5:
        r, t = profile[-1]
        nrm = (0, 0, 1) if axis == 'z' else ((0, 1, 0) if axis == 'y' else (1, 0, 0))
        c = P(0.0, t, 0.0)
        for s in range(segs):
            a0 = s / float(segs) * 2.0 * math.pi
            a1 = (s + 1) / float(segs) * 2.0 * math.pi
            p0 = P(r, t, a0); p1 = P(r, t, a1)
            tris += _tri(c, p0, p1, nrm, nrm, nrm, (0, 0), (0, 1), (1, 0), color)
    return tris


def panel(center, width, height, thick=0.06, color=(1, 1, 1), yaw=0.0, vflip=False):
    """Sign board / door leaf: a thin slab whose front and back faces map the whole 0..1 UV.

    `yaw` turns the panel about Y; the panel faces local +Z.  The UVs are laid out so the
    image reads left-to-right for a viewer standing in front of it (u follows the viewer's
    right vector, v runs from 0 at the top edge to 1 at the bottom), not mirrored.
    """
    cx, cy, cz = center
    hw, hh, ht = width * 0.5, height * 0.5, thick * 0.5
    cyw, syw = math.cos(yaw), math.sin(yaw)
    nx, nz = syw, cyw          # panel normal (local +Z rotated by yaw)
    # viewer right vector for a face with normal (nx, 0, nz)
    rx, rz = nz, -nx
    def P(r, u, d):            # r = along viewer right, u = up, d = along normal
        return (cx + rx * r + nx * d, cy + u, cz + rz * r + nz * d)
    tris = []
    n0 = (nx, 0.0, nz)
    n1 = (-nx, 0.0, -nz)
    fv0, fv1 = (1.0, 0.0) if vflip else (0.0, 1.0)   # top / bottom v
    # front (+normal)
    tris += _quad(P(-hw, -hh, ht), P(hw, -hh, ht), P(hw, hh, ht), P(-hw, hh, ht), n0,
                  (0, fv0), (1, fv0), (1, fv1), (0, fv1), color)
    # back (-normal): mirrored so it also reads left-to-right from behind
    tris += _quad(P(hw, -hh, -ht), P(-hw, -hh, -ht), P(-hw, hh, -ht), P(hw, hh, -ht), n1,
                  (0, fv0), (1, fv0), (1, fv1), (0, fv1), color)
    # thin edges (flat UV, just to close the silhouette)
    def edge(a, b, c, d, n):
        tris.extend(_quad(a, b, c, d, n, (0, 0), (1, 0), (1, 1), (0, 1), color))
    top = (0.0, 1.0, 0.0); bot = (0.0, -1.0, 0.0)
    edge(P(-hw, hh, ht), P(hw, hh, ht), P(hw, hh, -ht), P(-hw, hh, -ht), top)
    edge(P(-hw, -hh, -ht), P(hw, -hh, -ht), P(hw, -hh, ht), P(-hw, -hh, ht), bot)
    edge(P(hw, -hh, ht), P(hw, -hh, -ht), P(hw, hh, -ht), P(hw, hh, ht), (rx, 0.0, rz))
    edge(P(-hw, -hh, -ht), P(-hw, -hh, ht), P(-hw, hh, ht), P(-hw, hh, -ht), (-rx, 0.0, -rz))
    return tris


def dome(center, radius, height, segs=18, rings=8, color=(1, 1, 1), uvscale=1.0, pinch=0.0,
         base_y=None, mat=None):
    """Revolved dome (spherical cap with an optional onion pinch) standing on `center`.

    `radius` is the base radius, `height` the distance from the base to the apex.
    `pinch` > 0 bulges the flanks outward below the apex (0 = plain hemisphere-ish cap,
    0.35 = onion dome).  `mat` optionally overrides the colour of the lowest `base_y`
    fraction of the profile (a painted drum band) with a tuple (colour, frac).
    UVs are in metres around the circumference and up the profile so tiled glazes repeat
    cleanly and the seam closes at the back of the dome.
    """
    cx, cy, cz = center
    circ = 2.0 * math.pi * radius
    # profile: (r, y) from base to apex
    prof = []
    for k in range(rings + 1):
        a = (k / float(rings)) * (math.pi * 0.5)
        r = radius * (math.cos(a) ** 0.82)
        y = height * (math.sin(a) ** 1.0)
        if pinch > 0.0:
            bulge = pinch * radius * math.sin(min(1.0, k / float(rings) * 1.6) * math.pi) * (1.0 - k / float(rings))
            r += bulge
            y = height * (k / float(rings)) ** 0.92
        prof.append((max(0.0, r), y))
    # arc length along the profile for the v coordinate
    acc = [0.0]
    for k in range(1, len(prof)):
        dr = prof[k][0] - prof[k - 1][0]
        dy = prof[k][1] - prof[k - 1][1]
        acc.append(acc[-1] + math.hypot(dr, dy))
    tris = []
    # outward normals from the profile tangent: n = (dy, -dr) rotated into (r, y) space
    nrm_list = []
    for k in range(len(prof)):
        k0 = max(0, k - 1); k1 = min(len(prof) - 1, k + 1)
        dr = prof[k1][0] - prof[k0][0]
        dy = prof[k1][1] - prof[k0][1]
        ln = math.hypot(dr, dy) or 1.0
        nr = dy / ln; ny = -dr / ln
        if ny < 0.0 and k == len(prof) - 1: ny = 0.0
        nrm_list.append((nr, ny if k > 0 else 0.0))
    nrm_list[0] = (1.0, 0.0)
    def P(k, s):
        r, y = prof[k]
        a = 2.0 * math.pi * s / segs
        return (cx + math.cos(a) * r, cy + y, cz + math.sin(a) * r)
    def N(k, s):
        nr, ny = nrm_list[k]
        a = 2.0 * math.pi * s / segs
        return _norm((math.cos(a) * nr, ny, math.sin(a) * nr))
    def col(k):
        if mat is not None and k <= int(mat[1] * rings):
            return mat[0]
        return color
    for k in range(rings):
        for s in range(segs):
            s2 = (s + 1) % segs
            p00 = P(k, s); p01 = P(k, s2); p10 = P(k + 1, s); p11 = P(k + 1, s2)
            u0 = (s / float(segs)) * circ * uvscale
            u1 = ((s + 1) / float(segs)) * circ * uvscale
            v0 = acc[k] * uvscale; v1 = acc[k + 1] * uvscale
            n00 = N(k, s); n01 = N(k, s2); n10 = N(k + 1, s); n11 = N(k + 1, s2)
            c = col(k)
            if prof[k + 1][0] < 1e-5:
                # apex triangle fan
                tris += _tri(p00, p10, p01, n00, n10, n01, (u0, v0), (u0, v1), (u1, v0), c)
            else:
                tris += _tri(p00, p10, p11, n00, n10, n11, (u0, v0), (u0, v1), (u1, v1), c)
                tris += _tri(p00, p11, p01, n00, n11, n01, (u0, v0), (u1, v1), (u1, v0), c)
    return tris


def tube(p0, p1, radius, segs=12, color=(1, 1, 1), uvscale=1.0, cap=True):
    """Hollow ring / cylinder sleeve between two points (used for sight windows, rails)."""
    dx, dy, dz = p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]
    ln = math.sqrt(dx * dx + dy * dy + dz * dz)
    if ln < 1e-6:
        return []
    return cyl(p0, p1, radius, radius, segs, color, uvscale, caps=cap)
