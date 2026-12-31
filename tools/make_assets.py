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

def synth_sound(kind, seed=1):
    rnd = random.Random(seed)
    n = 44100
    out = []
    if kind == 'gunshot':
        n = int(0.55 * n)
        for i in range(n):
            t = i / n
            env = math.exp(-t * 22)
            crack = (rnd.uniform(-1,1) * math.exp(-t*60))
            body = math.sin(2*math.pi*(95 - 50*t)*i/44100) * math.exp(-t*12)
            tail = rnd.uniform(-1,1) * math.exp(-t*7) * 0.18
            out.append((crack*0.75 + body*0.55 + tail*0.4) * 24000)
    elif kind == 'suppressed':
        n = int(0.25 * n)
        for i in range(n):
            t = i / n
            s = (rnd.uniform(-1,1)*math.exp(-t*45) + math.sin(2*math.pi*130*i/44100)*math.exp(-t*25)*0.4)
            out.append(s * 11000)
    elif kind == 'explosion':
        n = int(1.8 * n)
        for i in range(n):
            t = i / n
            boom = math.sin(2*math.pi*(55-35*t)*i/44100) * math.exp(-t*3.5)
            noise = rnd.uniform(-1,1) * math.exp(-t*2.8)
            out.append((boom*0.7 + noise*0.6) * 26000)
    elif kind == 'flashbang':
        n = int(1.2 * n)
        for i in range(n):
            t = i / n
            ring = math.sin(2*math.pi*3200*i/44100) * math.exp(-t*6)
            crack = rnd.uniform(-1,1) * math.exp(-t*35)
            out.append((crack*0.8 + ring*0.25) * 22000)
    elif kind == 'pickup':
        n = int(0.18 * n)
        for i in range(n):
            t = i / n
            freq = 620 + 420 * t
            out.append(math.sin(2*math.pi*freq*i/44100) * math.exp(-t*18) * 10000)
    elif kind == 'melee':
        n = int(0.3 * n)
        for i in range(n):
            t = i / n
            whoosh = rnd.uniform(-1,1) * math.sin(min(1, t*3.3)*math.pi) * 0.7
            thump = math.sin(2*math.pi*110*i/44100) * math.exp(-((t-0.18)*18)**2)
            out.append((whoosh + thump) * 14000)
    else:
        for i in range(int(0.1*n)):
            out.append(rnd.uniform(-1,1)*math.exp(-i/(n*0.03))*8000)
    return make_ews(out)

# ------------------------------------------------------------------ .emd
def make_emd(submeshes):
    """submeshes: list of (verts, texName) where verts = [v0,v1,...], v=(p,n,uv,c)."""
    out = bytearray(b'ENCEMD1')
    out += struct.pack('<I', len(submeshes))
    for verts, tex in submeshes:
        texb = tex.encode()
        out += struct.pack('<III', len(verts), len(verts), len(texb))
        out += texb
        for p, n, uv, c in verts:
            out += struct.pack('<11f', p[0],p[1],p[2], n[0],n[1],n[2], uv[0],uv[1], c[0],c[1],c[2])
        for i in range(len(verts)):
            out += struct.pack('<I', i)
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
    """Build distinct weapon silhouettes per weapon class (offline, saved as .emd)."""
    col = (0.28,0.30,0.32)
    dark = (0.12,0.13,0.14)
    grip = (0.18,0.17,0.16)
    tris = []
    def add(c, s, color=col): tris.extend(box_tris(c, s, color, 2.0))
    if cls == 'pistol':
        add((0,0,0), (0.05,0.09,0.26)); add((0,-0.09,0.08), (0.04,0.14,0.07), grip)
        add((0,0.02,-0.16), (0.03,0.03,0.08), dark)
    elif cls == 'machine_pistol':
        add((0,0,0), (0.055,0.11,0.36)); add((0,-0.10,0.10), (0.045,0.16,0.07), grip)
        add((0,-0.09,-0.10), (0.035,0.15,0.05), dark); add((0,0.03,-0.22), (0.025,0.025,0.10), dark)
    elif cls == 'pdw':
        add((0,0,0), (0.06,0.12,0.48)); add((0,-0.11,0.14), (0.04,0.16,0.06), grip)
        add((0,-0.10,-0.10), (0.04,0.18,0.08), dark); add((0,0.06,-0.02), (0.035,0.045,0.18), dark)
        add((0,0.02,-0.30), (0.03,0.03,0.14), dark)
    elif cls == 'assault_rifle':
        add((0,0,0), (0.065,0.11,0.66)); add((0,-0.11,0.20), (0.045,0.16,0.07), grip)
        add((0,-0.10,-0.16), (0.05,0.22,0.09), dark); add((0,0.08,-0.02), (0.04,0.055,0.24), dark)
        add((0,0.01,-0.42), (0.035,0.035,0.22), dark); add((0,0.02,0.30), (0.05,0.09,0.18), grip)
    elif cls == 'shotgun':
        add((0,0.02,0), (0.07,0.10,0.72)); add((0,-0.07,0.24), (0.06,0.08,0.26), grip)
        add((0,0.10,-0.10), (0.05,0.04,0.42), dark); add((0,0.01,-0.44), (0.04,0.04,0.20), dark)
    elif cls == 'sniper':
        add((0,0,0), (0.06,0.10,0.92)); add((0,-0.10,0.22), (0.04,0.15,0.06), grip)
        add((0,0.11,-0.04), (0.055,0.065,0.36), dark); add((0,0.01,-0.60), (0.03,0.03,0.32), dark)
        add((0,-0.04,0.34), (0.04,0.12,0.24), grip)
    elif cls == 'lmg':
        add((0,0,0), (0.09,0.14,0.82)); add((0,-0.13,0.22), (0.05,0.16,0.07), grip)
        add((0,-0.13,-0.12), (0.12,0.20,0.18), dark); add((0,0.09,-0.04), (0.05,0.05,0.26), dark)
        add((0,0.01,-0.52), (0.045,0.045,0.24), dark); add((0,-0.04,0.36), (0.06,0.12,0.24), grip)
    elif cls == 'launcher':
        add((0,0,0), (0.12,0.12,0.95), (0.25,0.29,0.22)); add((0,-0.12,0.14), (0.05,0.16,0.07), grip)
        add((0,0,-0.50), (0.14,0.14,0.12), dark); add((0,0,0.48), (0.14,0.14,0.12), dark)
    return make_emd([(tris, 'tex/metal.etx')])

def crate_model():
    return make_emd([(box_tris((0,0,0),(1,1,1),(0.9,0.9,0.9),1.0), 'tex/crate.etx')])

def barrel_model():
    return make_emd([(box_tris((0,0,0),(0.62,1.0,0.62),(0.9,0.9,0.9),1.0), 'tex/metal.etx')])

def soldier_model():
    tris = []
    tris += box_tris((0,1.50,0), (0.34,0.36,0.26), (0.8,0.8,0.8))  # head/helmet
    tris += box_tris((0,1.00,0), (0.52,0.68,0.30), (0.35,0.38,0.32))  # torso
    tris += box_tris((-0.16,0.42,0), (0.20,0.80,0.22), (0.25,0.27,0.24))
    tris += box_tris((0.16,0.42,0), (0.20,0.80,0.22), (0.25,0.27,0.24))
    tris += box_tris((-0.36,1.02,0), (0.16,0.62,0.18), (0.30,0.32,0.28))
    tris += box_tris((0.36,1.02,0), (0.16,0.62,0.18), (0.30,0.32,0.28))
    return make_emd([(tris, 'tex/metal.etx')])

# ------------------------------------------------------------------ .elvl
# Version 2 adds: sky panorama texture name, fog start/end, and a per-box flag bit
# "invisible" (bit 1) for solid boundary walls that must never be rendered.
def make_elvl(name, author, desc, sky, fog, flags, boxes, props, weapons, spawns, targets,
              sky_tex='tex/sky_day.etx', fog_start=70.0, fog_end=650.0, bounds=None):
    strings = []
    def sid(s):
        if s not in strings: strings.append(s)
        return strings.index(s)
    body = bytearray()
    body += struct.pack('<III', sid(name), sid(author), sid(desc))
    body += struct.pack('<III', sky, fog, flags)
    body += struct.pack('<I', sid(sky_tex))
    body += struct.pack('<ff', fog_start, fog_end)
    bmin, bmax = bounds if bounds else ((-100.0, -50.0, -100.0), (100.0, 200.0, 100.0))
    body += struct.pack('<6f', *bmin, *bmax)
    body += struct.pack('<I', len(boxes))
    for box in boxes:
        if len(box) == 7:
            pos, size, color, tex, mat, solid, visible = box
        else:
            pos, size, color, tex, mat, solid = box
            visible = True
        body += struct.pack('<9f', *pos, *size, *color)
        body += struct.pack('<II', sid(tex), mat)
        bflags = (1 if solid else 0) | (0 if visible else 2)
        body += struct.pack('<I', bflags)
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
    # string table is emitted after all ids have been assigned
    b = bytearray(b'ENCELVL1')
    b += struct.pack('<II', 2, len(strings))
    for s in strings:
        sb = s.encode(); b += struct.pack('<I', len(sb)) + sb
    b += body
    return bytes(b)

# ------------------------------------------------------------------ Lua definitions
def write_lua():
    os.makedirs(os.path.join(DATA, 'scripts'), exist_ok=True)
    attach = [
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
    with open(os.path.join(DATA,'scripts','attachments.lua'),'w') as f:
        f.write('-- Encombat attachment catalog (moddable)\n')
        for name,cat,slot,spread,recoil,ads,vel,mag,zoom,therm,sup,ub in attach:
            suppressed = 1 if cat == 'suppressor' else 0
            thermal = 1 if cat == 'thermal' else 0
            f.write(f'define_attach("{name}", "category={cat};slot={slot};spread={spread};recoil={recoil};ads_time={ads};velocity={vel};mag={mag};zoom={zoom};thermal={thermal};suppressed={suppressed};underbarrel={ub};model=models/attach.emd;texture=tex/metal.etx")\n')

    muzzles = 'sup_tac1,sup_tac2,sup_long,sup_heavy,sup_sub,sup_silence,fh_a2,fh_vortex,fh_phantom,comp_flat,comp_metro,comp_dark'
    optics = 'rd_eotech,rd_aimpoint,rd_micro,holo_x,holo_sight,prism_4x,prism_6x,hyb_1x4,therm_t1,therm_t2'
    mags = 'ext_1,ext_2,ext_drum'
    grips = 'grip_vert,grip_horiz'
    ubs = 'ub_shotgun,ub_gl40,ub_flamer'

    weapons = [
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
    with open(os.path.join(DATA,'scripts','weapons.lua'),'w') as f:
        f.write('-- Encombat 2082 arsenal: 68 fictional weapons (moddable)\n')
        for row in weapons:
            name, cls, cal, vel, mass, mag, spread, ads, recoil, rpm, auto = row[:11]
            explosive = len(row) > 11 and row[11]
            radius = row[12] if len(row) > 12 else 0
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
            d = (f'class={cls};caliber={cal};velocity={vel};mass={mass};mag={mag};spread={spread};'
                 f'ads_spread={ads};recoil={recoil};rpm={rpm};auto={1 if auto else 0};'
                 f'pellets={pellets};damage={dmg};ammo={ammo};reload={1.8 if cls!="sniper" else 2.6};'
                 f'muzzle={muzzles};optic={optics};ext_mag={mags};grip={grips};underbarrel={ubs};'
                 f'sound=snd/gunshot.ews;model=models/weapon_{cls}.emd;texture=tex/metal.etx')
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

def wall(x, y, z, sx, sy, sz, tex='tex/concrete.etx', color=(0.65,0.66,0.67), mat=0, solid=1, visible=True):
    return ([(x,y,z),(sx,sy,sz),color,tex,mat,solid,visible])


def deco(x, y, z, sx, sy, sz, tex='tex/concrete.etx', color=(0.65,0.66,0.67)):
    """Visible, non-solid decorative box (backdrop buildings, distant mountains, terrain)."""
    return ([(x,y,z),(sx,sy,sz),color,tex,0,0])


# ------------------------------------------------------------------ world extents (v2 levels)
def _visible_box(box):
    """Unpack a level box; returns (pos, size, visible)."""
    if len(box) == 7:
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


def level_proving_ground():
    boxes = [ground(80, 80, 'tex/asphalt.etx')]
    # perimeter walls
    boxes += [wall(0,2,-40,80,4,1), wall(0,2,40,80,4,1), wall(-40,2,0,1,4,80), wall(40,2,0,1,4,80)]
    # shooting range lanes from z=-10 to z=-38, separators and booths
    for x in (-24,-12,0,12,24):
        boxes.append(wall(x, 1.2, -25, 0.5, 2.4, 28, 'tex/concrete.etx', (0.6,0.6,0.6)))
    for x in (-18,-6,6,18):
        boxes.append(wall(x, 1.0, -8, 5, 2.0, 3, 'tex/metal.etx', (0.45,0.48,0.5)))
    # weapon stands area (z=10..30)
    for x in (-28,-18,-8,2,12,22):
        boxes.append(wall(x, 0.6, 20, 3.0, 1.2, 1.2, 'tex/metal.etx', (0.35,0.38,0.4)))
        boxes.append(wall(x, 1.3, 20, 0.25, 1.4, 0.25, 'tex/metal.etx', (0.25,0.27,0.28)))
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
    # Surrounding training camp (decorative, non-solid looks: far barracks, hangars, water tower)
    camp = []
    for i, (x, z, w, d, h) in enumerate([(-78, -70, 26, 16, 9), (-44, -86, 30, 14, 12), (8, -94, 40, 18, 8),
                                          (62, -78, 24, 22, 14), (96, -40, 20, 34, 10), (-96, -30, 22, 30, 11),
                                          (-92, 44, 30, 18, 7), (90, 40, 26, 20, 9), (40, 92, 36, 16, 10)]):
        camp.append(deco(x, h * 0.5, z, w, h, d, 'tex/concrete.etx', (0.42, 0.45, 0.48)))
        camp.append(deco(x, h + 0.5, z, w * 1.04, 1.0, d * 1.04, 'tex/metal.etx', (0.32, 0.35, 0.38)))
    # watch towers
    for (x, z) in [(-64, -52), (64, -52), (-64, 52), (64, 52)]:
        camp.append(deco(x, 7, z, 3, 14, 3, 'tex/metal.etx', (0.36, 0.38, 0.4)))
        camp.append(deco(x, 14.4, z, 6, 0.8, 6, 'tex/metal.etx', (0.4, 0.42, 0.44)))
    # distant tree line + hills (very far back; fades into fog)
    rnd = random.Random(77)
    for i in range(46):
        ang = i / 46.0 * math.pi * 2
        dist = 150 + rnd.uniform(0, 60)
        x = math.sin(ang) * dist; z = math.cos(ang) * dist
        if abs(x) < 45 and abs(z) < 45: continue
        h = rnd.uniform(14, 34)
        camp.append(deco(x, h * 0.5, z, rnd.uniform(24, 50), h, rnd.uniform(24, 50), 'tex/rock.etx', (0.30, 0.36, 0.30)))
    bounds = ((-40.0, -50.0, -40.0), (40.0, 240.0, 40.0))
    boxes, props, weapons, spawns, targets = wrap_level(boxes, props, weapons, spawns, targets, bounds, extra_boxes=camp)
    return boxes, props, weapons, spawns, targets

def level_night_proving_ground():
    boxes, props, _, spawns, targets = level_proving_ground()
    # darker palette + extra night lighting structures + cover
    boxes += [wall(10,1.2,10,8,2.4,2,'tex/metal.etx',(0.25,0.28,0.30)),
              wall(-10,1.2,10,8,2.4,2,'tex/metal.etx',(0.25,0.28,0.30))]
    return boxes, props, [], spawns, targets

def level_city_block():
    boxes = [ground(120, 120, 'tex/asphalt.etx', 1.0)]
    # The old 4 m brick box around the block is replaced by invisible boundary walls; the
    # visible edge is a low kerb, and the city continues beyond it (see skyline below).
    boxes += [wall(0,0.3,-59.5,120,0.6,0.6,'tex/concrete.etx',(0.60,0.60,0.58)),
              wall(0,0.3,59.5,120,0.6,0.6,'tex/concrete.etx',(0.60,0.60,0.58)),
              wall(-59.5,0.3,0,0.6,0.6,120,'tex/concrete.etx',(0.60,0.60,0.58)),
              wall(59.5,0.3,0,0.6,0.6,120,'tex/concrete.etx',(0.60,0.60,0.58))]
    # sidewalks
    for x in (-22,22):
        boxes.append(wall(x,0.1,0,10,0.2,110,'tex/concrete.etx',(0.62,0.62,0.6)))
    # enterable multi-storey buildings with doorways and floors
    for bx,bz in [(-34,-20),(-34,20),(34,-20),(34,20)]:
        # front/back walls with doorway gap (two segments + lintel)
        for side in (-1,1):
            z = bz + side * 12
            boxes.append(wall(bx-5,6,z,6,12,1,'tex/brick.etx',(0.55,0.50,0.48)))
            boxes.append(wall(bx+5,6,z,6,12,1,'tex/brick.etx',(0.55,0.50,0.48)))
            boxes.append(wall(bx,10.5,z,4,3,1,'tex/brick.etx',(0.55,0.50,0.48)))
        boxes.append(wall(bx-12,6,bz,1,12,24,'tex/brick.etx',(0.5,0.46,0.44)))
        boxes.append(wall(bx+12,6,bz,1,12,24,'tex/brick.etx',(0.5,0.46,0.44)))
        # floors + roof
        for fy in (0.1, 4.0, 8.0, 12.1):
            boxes.append(wall(bx,fy,bz,24,0.3,24,'tex/concrete.etx',(0.55,0.55,0.55)))
        # interior stairs / cover
        boxes.append(wall(bx-6,1.0,bz,3,2,3,'tex/crate.etx',(0.7,0.65,0.55)))
        boxes.append(wall(bx+4,5.0,bz+4,3,2,3,'tex/crate.etx',(0.7,0.65,0.55)))
        boxes.append(wall(bx-4,9.0,bz-4,3,2,3,'tex/crate.etx',(0.7,0.65,0.55)))
    # Distant city blocks outside the playable square: asphalt aprons continue the streets
    # and rows of buildings + towers fill the horizon (visible, non-solid decoration).
    decor = []
    for (x, z, w, d) in [(-90, 0, 60, 118), (90, 0, 60, 118), (0, -90, 120, 60), (0, 90, 120, 60)]:
        decor.append(deco(x, -0.55, z, w, 1.0, d, 'tex/asphalt.etx', (0.50, 0.52, 0.55)))
    rnd = random.Random(2082)
    def skyline_ring(radius, count, hmin, hmax):
        for i in range(count):
            ang = (i + rnd.uniform(-0.25, 0.25)) / count * math.pi * 2
            r = radius + rnd.uniform(-8, 14)
            x = math.sin(ang) * r; z = math.cos(ang) * r
            w = rnd.uniform(10, 22); d = rnd.uniform(10, 22)
            h = rnd.uniform(hmin, hmax)
            shade = 0.26 + rnd.uniform(0, 0.10)
            decor.append(deco(x, h * 0.5, z, w, h, d, 'tex/concrete.etx', (shade, shade + 0.02, shade + 0.05)))
            # roof block / antenna
            decor.append(deco(x, h + 0.8, z, w * 0.55, 1.6, d * 0.55, 'tex/metal.etx', (shade * 0.85, shade * 0.85, shade * 0.9)))
    skyline_ring(96, 26, 18, 64)
    skyline_ring(150, 30, 30, 110)
    skyline_ring(215, 26, 40, 150)
    # street lamps around the block (tall thin poles with a warm head)
    for i in range(16):
        ang = i / 16.0 * math.pi * 2
        x = math.sin(ang) * 72; z = math.cos(ang) * 72
        decor.append(deco(x, 4.5, z, 0.35, 9.0, 0.35, 'tex/metal.etx', (0.25, 0.27, 0.3)))
        decor.append(deco(x, 9.1, z, 1.2, 0.35, 1.2, 'tex/metal.etx', (0.85, 0.75, 0.45)))
    # street cover: cars/barriers
    for z in (-35,-15,5,25,40):
        boxes.append(wall(-4+ (z%6), 0.6, z, 2.2, 1.2, 4.5, 'tex/metal.etx',(0.35,0.38,0.42)))
        boxes.append(wall(5-(z%4), 0.6, z+4, 2.2, 1.2, 4.5, 'tex/metal.etx',(0.3,0.33,0.37)))
    props = [([(x,0.5,z),(0.62,1.0,0.62),'models/barrel.emd','tex/metal.etx',12,0,2])
             for x,z in [(-20,-10),(-20,10),(20,-10),(20,10),(0,30)]]
    spawns = [([0,1.7,50], 0.0), ([4,1.7,50], 0.0)]
    targets = []
    boxes, props, wps, spawns, targets = wrap_level(boxes, props, [], spawns, targets,
                                                    ((-60.0, -50.0, -60.0), (60.0, 260.0, 60.0)))
    boxes += decor
    return boxes, props, wps, spawns, targets

def level_forest_mountain():
    boxes = [ground(160, 160, 'tex/grass.etx', 1.0)]
    # Invisible boundary walls replace the old 4 m rock box; the visible forest and mountain
    # ranges continue far past the playable square. Surrounding terrain plane below.
    boxes += [deco(0, -0.6, 0, 900, 1.0, 900, 'tex/grass.etx', (0.32, 0.46, 0.26))]
    rnd = random.Random(2082)
    # mountain ridges: playable edge slopes (close) plus a far ring of big peaks
    for i in range(14):
        x = -70 + i*11
        h = 12 + rnd.randint(0,22)
        boxes.append(wall(x, h*0.5-1, -62, 14, h, 12, 'tex/rock.etx', (0.42,0.44,0.39)))
    for i in range(10):
        z = -50 + i*12
        boxes.append(wall(68, 5+i*0.5, z, 16, 10+i, 12, 'tex/rock.etx', (0.40,0.43,0.38)))
    for i in range(18):
        x = -150 + i*18
        h = 46 + rnd.randint(0, 46)
        boxes.append(deco(x, h*0.5-2, -112 - rnd.uniform(0, 22), 34, h, 22, 'tex/rock.etx', (0.36,0.38,0.35)))
    for i in range(16):
        z = -120 + i*18
        h = 40 + rnd.randint(0, 40)
        boxes.append(deco(126 + rnd.uniform(0, 20), h*0.5-2, z, 24, h, 34, 'tex/rock.etx', (0.37,0.40,0.36)))
        boxes.append(deco(-126 - rnd.uniform(0, 20), h*0.5-2, z, 24, h, 34, 'tex/rock.etx', (0.37,0.40,0.36)))
    for i in range(18):
        x = -150 + i*18
        h = 38 + rnd.randint(0, 40)
        boxes.append(deco(x, h*0.5-2, 116 + rnd.uniform(0, 22), 34, h, 22, 'tex/rock.etx', (0.36,0.38,0.35)))
    # outer forest belt: trees scattered over the surrounding terrain (decorative)
    for i in range(150):
        ang = rnd.uniform(0, math.pi * 2)
        dist = rnd.uniform(86, 210)
        x = math.sin(ang) * dist; z = math.cos(ang) * dist
        if abs(x) < 82 and abs(z) < 82: continue
        h = rnd.uniform(9, 17)
        boxes.append(deco(x, h*0.4, z, 0.9, h*0.8, 0.9, 'tex/wood.etx', (0.30,0.22,0.15)))
        boxes.append(deco(x, h*0.95, z, rnd.uniform(4.5, 7.5), h*0.5, rnd.uniform(4.5, 7.5), 'tex/grass.etx', (0.18,0.32,0.15)))
    # trees (trunk + canopy as simple boxes)
    for i in range(70):
        x = rnd.uniform(-60,60); z = rnd.uniform(-52,55)
        if abs(x) < 8 and z > 20: continue
        h = rnd.uniform(6,12)
        boxes.append(wall(x, h*0.4, z, 0.7, h*0.8, 0.7, 'tex/wood.etx', (0.30,0.22,0.15)))
        boxes.append(wall(x, h*0.9, z, rnd.uniform(2.5,4.0), h*0.45, rnd.uniform(2.5,4.0), 'tex/grass.etx', (0.20,0.34,0.16)))
    # rocks & bunkers
    for i in range(20):
        x = rnd.uniform(-55,55); z = rnd.uniform(-45,45)
        if abs(x) < 6 and z > 20: continue
        s = rnd.uniform(1.5,4.0)
        boxes.append(wall(x, s*0.35, z, s, s*0.7, s*0.8, 'tex/rock.etx', (0.44,0.45,0.43)))
    boxes.append(wall(-12,1.5,-10,8,3,6,'tex/concrete.etx',(0.55,0.55,0.53)))
    boxes.append(wall(14,1.5,-25,6,3,8,'tex/concrete.etx',(0.55,0.55,0.53)))
    props = [([(x,0.5,z),(0.62,1.0,0.62),'models/barrel.emd','tex/metal.etx',12,0,2])
             for x,z in [(-10,-8),(12,-22),(0,15)]]
    spawns = [([0,1.7,55], 0.0), ([4,1.7,55], 0.0)]
    boxes, props, wps, spawns, targets = wrap_level(boxes, props, [], spawns, [], ((-80.0, -50.0, -80.0), (80.0, 260.0, 80.0)))
    return boxes, props, wps, spawns, targets

def level_winter_base():
    boxes = [ground(120, 120, 'tex/snow.etx', 1.0, -0.5)]
    # Outer snowfield continues the terrain far past the base; invisible walls bound play.
    boxes += [deco(0, -0.6, 0, 900, 1.0, 900, 'tex/snow.etx', (0.80, 0.86, 0.92))]
    # ice ridges and rock walls ring the valley well outside the playable base
    rnd = random.Random(2082)
    for i in range(24):
        ang = i / 24.0 * math.pi * 2 + rnd.uniform(-0.08, 0.08)
        r = 92 + rnd.uniform(0, 26)
        x = math.sin(ang) * r; z = math.cos(ang) * r
        h = rnd.uniform(26, 62)
        tex = 'tex/ice.etx' if rnd.random() < 0.6 else 'tex/rock.etx'
        col = (0.70, 0.82, 0.90) if tex == 'tex/ice.etx' else (0.60, 0.65, 0.70)
        boxes.append(deco(x, h * 0.5 - 1, z, rnd.uniform(18, 30), h, rnd.uniform(18, 30), tex, col))
    for i in range(20):
        ang = i / 20.0 * math.pi * 2 + rnd.uniform(-0.1, 0.1)
        r = 165 + rnd.uniform(0, 40)
        x = math.sin(ang) * r; z = math.cos(ang) * r
        h = rnd.uniform(60, 130)
        boxes.append(deco(x, h * 0.5 - 2, z, rnd.uniform(30, 48), h, rnd.uniform(30, 48), 'tex/ice.etx', (0.74, 0.84, 0.92)))
    # distant fuel tanks / antenna masts on the periphery (decor)
    for (x, z) in [(-78, -20), (-78, 26), (78, -30), (76, 18), (10, 84)]:
        boxes.append(deco(x, 3.5, z, 7, 7, 7, 'tex/metal.etx', (0.48, 0.54, 0.60)))
        boxes.append(deco(x, 8.0, z, 0.8, 3.0, 0.8, 'tex/metal.etx', (0.42, 0.46, 0.5)))
    # base compound: enterable barracks + hangar + watchtowers
    for bx,bz in [(-20,10),(20,10)]:
        for side in (-1,1):
            z = bz + side*10
            boxes.append(wall(bx-4,4,z,8,8,1,'tex/concrete.etx',(0.72,0.76,0.80)))
            boxes.append(wall(bx+4,4,z,8,8,1,'tex/concrete.etx',(0.72,0.76,0.80)))
            boxes.append(wall(bx,7,z,4,2,1,'tex/concrete.etx',(0.72,0.76,0.80)))
        boxes.append(wall(bx-10,4,bz,1,8,20,'tex/concrete.etx',(0.72,0.76,0.80)))
        boxes.append(wall(bx+10,4,bz,1,8,20,'tex/concrete.etx',(0.72,0.76,0.80)))
        boxes.append(wall(bx,8.1,bz,20,0.3,20,'tex/metal.etx',(0.55,0.62,0.68)))
    # hangar
    boxes.append(wall(0,5,-22,26,10,1,'tex/metal.etx',(0.52,0.58,0.62)))
    boxes.append(wall(-13,5,-14,1,10,18,'tex/metal.etx',(0.52,0.58,0.62)))
    boxes.append(wall(13,5,-14,1,10,18,'tex/metal.etx',(0.52,0.58,0.62)))
    boxes.append(wall(0,10,-14,26,0.4,18,'tex/metal.etx',(0.52,0.58,0.62)))
    # watchtowers
    for x in (-32,32):
        boxes.append(wall(x,4,-4,3,8,3,'tex/metal.etx',(0.45,0.50,0.55)))
        boxes.append(wall(x,8.2,-4,5,0.4,5,'tex/metal.etx',(0.45,0.50,0.55)))
    # perimeter sandbag/concrete barriers
    for z in range(-40,45,10):
        boxes.append(wall(-38,0.7,z,1.5,1.4,6,'tex/concrete.etx',(0.7,0.72,0.75)))
        boxes.append(wall(38,0.7,z,1.5,1.4,6,'tex/concrete.etx',(0.7,0.72,0.75)))
    props = [([(x,0.5,z),(0.62,1.0,0.62),'models/barrel.emd','tex/metal.etx',12,0,2])
             for x,z in [(-8,5),(8,5),(-8,-5),(8,-5),(0,25)]]
    spawns = [([0,1.7,45], 0.0), ([4,1.7,45], 0.0)]
    boxes, props, wps, spawns, targets = wrap_level(boxes, props, [], spawns, [], ((-60.0, -50.0, -60.0), (60.0, 260.0, 60.0)))
    return boxes, props, wps, spawns, targets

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
    def emit(name, fn):
        p = os.path.join(src_dir, name)
        if os.path.exists(p): return
        buf = bytearray(N*N*4)
        for y in range(N):
            for x in range(N):
                u, v = (x+0.5)/N*2-1, (y+0.5)/N*2-1
                r, g, b, a = fn(u, v, x, y)
                i = (y*N+x)*4
                buf[i:i+4] = bytes((int(max(0,min(255,r))),int(max(0,min(255,g))),int(max(0,min(255,b))),int(max(0,min(255,a)))))
        write_png(p, N, N, buf)
    emit('smoke.png', lambda u,v,x,y: (
        190,190,195, 255 * max(0, 1-(u*u+v*v))**1.6 * (0.78+0.22*math.sin(x*0.45)*math.cos(y*0.37))))
    emit('fire.png', lambda u,v,x,y: (
        255, 80+170*max(0,1-(u*u+v*v)), 20, 255*max(0,1-(u*u+v*v))**1.2))
    emit('flash.png', lambda u,v,x,y: (
        255, 250, 210, 255*max(0,1-(u*u+v*v))**0.7))
    emit('spark.png', lambda u,v,x,y: (
        255, 230, 140, 255*max(0,1-math.sqrt(u*u+v*v))**2.5))
    emit('blood.png', lambda u,v,x,y: (
        130, 8, 8, 255*max(0,1-(u*u+v*v)*1.4)**1.3*(0.7+0.3*math.sin(x*0.7+y*0.5))))
    def target_fn(u,v,x,y):
        d = math.sqrt(u*u+v*v)
        if abs(d-0.92) < 0.04 or abs(d-0.62) < 0.035 or abs(d-0.32) < 0.03 or d < 0.12:
            return (175,25,20,255)
        return (235,232,220,255)
    emit('target.png', target_fn)
    # Bullet-hole / surface-mark decals (deterministic procedural sprites, no photos needed).
    def hole_fn(u, v, x, y):
        d = math.sqrt(u*u + v*v)
        ang = math.atan2(v, u)
        jag = 1.0 + 0.16*math.sin(ang*5 + 0.7) + 0.09*math.sin(ang*9)
        edge = 0.78 * jag
        if d < edge*0.55:
            return (14, 13, 12, 255)
        if d < edge:
            k = (d - edge*0.55) / (edge*0.45)
            c = 30 + 55*k
            return (c, c*0.96, c*0.9, 255*(1.0 - 0.25*k))
        if d < edge + 0.14:
            k = 1.0 - (d - edge) / 0.14
            return (120, 118, 112, 130*k)
        return (0, 0, 0, 0)
    emit('decal_hole.png', hole_fn)
    def decal_material(base_r, base_g, base_b):
        def fn(u, v, x, y):
            d = math.sqrt(u*u + v*v)
            ang = math.atan2(v, u)
            jag = 1.0 + 0.14*math.sin(ang*4 + 1.1) + 0.08*math.sin(ang*7)
            edge = max(0.0, 0.80 * jag - d)
            if edge <= 0.0:
                return (0, 0, 0, 0)
            core = d < 0.30
            n = 0.86 + 0.14*math.sin(x*0.9)*math.cos(y*0.7)
            a = 210 * min(1.0, edge / 0.25)
            if core: return (base_r*0.22, base_g*0.22, base_b*0.22, a)
            return (base_r*0.55*n, base_g*0.55*n, base_b*0.55*n, a*0.8)
        return fn
    emit('decal_concrete.png', decal_material(205, 202, 192))
    emit('decal_metal.png', decal_material(190, 196, 204))
    emit('decal_wood.png', decal_material(170, 130, 88))

# ------------------------------------------------------------------ main build
def main():
    out = sys.argv[sys.argv.index('--out')+1] if '--out' in sys.argv else DATA
    os.makedirs(out, exist_ok=True)
    for sub in ('maps','snd','models','tex','scripts','art','fonts'):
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
        'tex/decal_hole.etx':'decal_hole.png', 'tex/decal_concrete.etx':'decal_concrete.png',
        'tex/decal_metal.etx':'decal_metal.png', 'tex/decal_wood.etx':'decal_wood.png',
    }
    assets = {}
    for dest, src in tex_sources.items():
        p = os.path.join(src_dir, src)
        if os.path.exists(p):
            assets[dest] = make_etx_from_png(p, 256)
        else:
            print('missing texture source:', src)
            alt = os.path.join(src_dir, 'concrete.png')
            assets[dest] = make_etx_from_png(alt, 256) if os.path.exists(alt) else make_etx(4,4,bytearray([128,128,128,255]*16))

    # sky panoramas (.etx, 512x256 equirectangular)
    assets['tex/sky_day.etx'] = make_sky_etx('day', seed=11)
    assets['tex/sky_dusk.etx'] = make_sky_etx('dusk', seed=23)
    assets['tex/sky_night.etx'] = make_sky_etx('night', seed=31)
    assets['tex/sky_winter.etx'] = make_sky_etx('winter', seed=41)
    assets['tex/sky_forest.etx'] = make_sky_etx('forest', seed=53)

    # sounds (.ews offline synthesis)
    for k, seed in [('gunshot',1),('suppressed',2),('explosion',3),('flashbang',4),('pickup',5),('melee',6)]:
        assets['snd/'+k+'.ews'] = synth_sound(k, seed)

    # models (.emd offline-built)
    for cls in ('pistol','machine_pistol','pdw','assault_rifle','shotgun','sniper','lmg','launcher'):
        assets['models/weapon_'+cls+'.emd'] = weapon_model(cls)
    assets['models/crate.emd'] = crate_model()
    assets['models/barrel.emd'] = barrel_model()
    assets['models/soldier.emd'] = soldier_model()
    assets['models/attach.emd'] = make_emd([(box_tris((0,0,0),(0.04,0.04,0.12)), 'tex/metal.etx')])

    # levels (.elvl version 2: sky panorama, fog range, playable bounds, invisible walls)
    levels = {}
    # Per-level sky + fog settings (fogEnd large: the world extends far beyond the play area)
    level_meta = {
        'proving_ground':       dict(sky='tex/sky_day.etx',    fog_start=90.0, fog_end=760.0),
        'night_proving_ground': dict(sky='tex/sky_night.etx',  fog_start=40.0, fog_end=420.0),
        'city_block':           dict(sky='tex/sky_dusk.etx',   fog_start=110.0, fog_end=900.0),
        'forest_mountain':      dict(sky='tex/sky_forest.etx', fog_start=120.0, fog_end=1100.0),
        'winter_base':          dict(sky='tex/sky_winter.etx', fog_start=140.0, fog_end=1200.0),
    }
    def build_level(fname, name, desc, sky, fog, flags, builder):
        boxes, props, wps, spawns, targets = builder()
        meta = level_meta[fname]
        bmin, bmax = level_bounds(boxes)
        assets['maps/'+fname+'.elvl'] = make_elvl(name, 'Encombat', desc, sky, fog, flags, boxes, props, wps, spawns, targets,
                                                  sky_tex=meta['sky'], fog_start=meta['fog_start'], fog_end=meta['fog_end'],
                                                  bounds=(bmin, bmax))
        levels[fname] = (len(boxes), len(props))

    # populate proving ground with every weapon on the stands & in the range
    boxes, props, _, spawns, targets = level_proving_ground()
    wps = []
    for i, wn in enumerate(wnames):
        row = i // 6; col = i % 6
        wps.append(([-28+col*10.0, 1.42+ (row//4)*0.4, 20 + (row%4)*1.4], wn, []))
    bmin, bmax = level_bounds(boxes)
    meta = level_meta['proving_ground']
    assets['maps/proving_ground.elvl'] = make_elvl('Полигон','Encombat','76 видов вооружения на стендах + тир с мишенями',0x9aaab8,0x9aaab8,0, boxes, props, wps, spawns, targets,
                                                    sky_tex=meta['sky'], fog_start=meta['fog_start'], fog_end=meta['fog_end'], bounds=(bmin, bmax))
    levels['proving_ground'] = (len(boxes), len(props))
    boxes2, props2, _, spawns2, targets2 = level_night_proving_ground()
    bmin2, bmax2 = level_bounds(boxes2)
    meta = level_meta['night_proving_ground']
    assets['maps/night_proving_ground.elvl'] = make_elvl('Ночной полигон','Encombat','Ночной тир с ПНВ (N) и полным арсеналом',0x0b1218,0x0b1218,3, boxes2, props2, wps, spawns2, targets2,
                                                           sky_tex=meta['sky'], fog_start=meta['fog_start'], fog_end=meta['fog_end'], bounds=(bmin2, bmax2))
    levels['night_proving_ground'] = (len(boxes2), len(props2))
    build_level('city_block','Участок города','Многоуровневый городской квартал с входимыми зданиями',0x8a97a3,0x8a97a3,0, level_city_block)
    build_level('forest_mountain','Лесной-горный ландшафт','Летний Кавказ: лес, горные склоны, укрытия',0x8fa8b8,0x8fa8b8,0, level_forest_mountain)
    build_level('winter_base','Военная база','Зимняя база в ледяных горах',0xb4c6d6,0xb4c6d6,0, level_winter_base)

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
