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
def make_elvl(name, author, desc, sky, fog, flags, boxes, props, weapons, spawns, targets):
    strings = []
    def sid(s):
        if s not in strings: strings.append(s)
        return strings.index(s)
    body = bytearray()
    body += struct.pack('<III', sid(name), sid(author), sid(desc))
    body += struct.pack('<III', sky, fog, flags)
    body += struct.pack('<I', len(boxes))
    for pos, size, color, tex, mat, solid in boxes:
        body += struct.pack('<9f', *pos, *size, *color)
        body += struct.pack('<II', sid(tex), mat)
        body += struct.pack('<I', 1 if solid else 0)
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
    b += struct.pack('<II', 1, len(strings))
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

def wall(x, y, z, sx, sy, sz, tex='tex/concrete.etx', color=(0.65,0.66,0.67)):
    return ([(x,y,z),(sx,sy,sz),color,tex,0,1])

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
    # full arsenal placed on stands (all 68 weapons!)
    weapons = []
    all_names = [f'define' ] # filled below from lua names
    return boxes, props, weapons, [([0,1.7,32], 0.0), ([6,1.7,32], 0.0)], \
           [([-24,2.0,-36],[1.0,1.0],0), ([-18,2.0,-36],[1.0,1.0],0), ([-12,2.0,-36],[1.0,1.0],0),
            ([-6,2.0,-36],[1.0,1.0],0), ([0,2.0,-36],[1.0,1.0],0), ([6,2.0,-36],[1.0,1.0],0),
            ([12,2.0,-36],[1.0,1.0],0), ([18,2.0,-36],[1.0,1.0],0), ([24,2.0,-36],[1.0,1.0],0),
            ([-18,4.0,-30],[0.7,0.7],1), ([0,4.0,-30],[0.7,0.7],1), ([18,4.0,-30],[0.7,0.7],1)]

def level_night_proving_ground():
    boxes, props, _, spawns, targets = level_proving_ground()
    # darker palette + extra night lighting structures + cover
    boxes += [wall(10,1.2,10,8,2.4,2,'tex/metal.etx',(0.25,0.28,0.30)),
              wall(-10,1.2,10,8,2.4,2,'tex/metal.etx',(0.25,0.28,0.30))]
    return boxes, props, [], spawns, targets

def level_city_block():
    boxes = [ground(120, 120, 'tex/asphalt.etx', 1.0)]
    boxes += [wall(0,2,-60,120,4,1,'tex/brick.etx'), wall(0,2,60,120,4,1,'tex/brick.etx'),
              wall(-60,2,0,1,4,120,'tex/brick.etx'), wall(60,2,0,1,4,120,'tex/brick.etx')]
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
    # background skyline silhouettes (non-solid)
    for i in range(18):
        x = -55 + i*6.5
        h = 20 + (i*7)%35
        boxes.append(wall(x,h*0.5,-58,5,h,5,'tex/concrete.etx',(0.28,0.30,0.33)))
    # street cover: cars/barriers
    for z in (-35,-15,5,25,40):
        boxes.append(wall(-4+ (z%6), 0.6, z, 2.2, 1.2, 4.5, 'tex/metal.etx',(0.35,0.38,0.42)))
        boxes.append(wall(5-(z%4), 0.6, z+4, 2.2, 1.2, 4.5, 'tex/metal.etx',(0.3,0.33,0.37)))
    props = [([(x,0.5,z),(0.62,1.0,0.62),'models/barrel.emd','tex/metal.etx',12,0,2])
             for x,z in [(-20,-10),(-20,10),(20,-10),(20,10),(0,30)]]
    spawns = [([0,1.7,50], 0.0), ([4,1.7,50], 0.0)]
    targets = []
    return boxes, props, [], spawns, targets

def level_forest_mountain():
    boxes = [ground(160, 160, 'tex/grass.etx', 1.0)]
    boxes += [wall(0,2,-80,160,4,1,'tex/rock.etx',(0.45,0.48,0.42)),
              wall(0,2,80,160,4,1,'tex/rock.etx',(0.45,0.48,0.42)),
              wall(-80,2,0,1,4,160,'tex/rock.etx',(0.45,0.48,0.42)),
              wall(80,2,0,1,4,160,'tex/rock.etx',(0.45,0.48,0.42))]
    rnd = random.Random(2082)
    # mountain ridges (background and playable slopes)
    for i in range(14):
        x = -70 + i*11
        h = 12 + rnd.randint(0,22)
        boxes.append(wall(x, h*0.5-1, -62, 14, h, 12, 'tex/rock.etx', (0.42,0.44,0.39)))
    for i in range(10):
        z = -50 + i*12
        boxes.append(wall(68, 5+i*0.5, z, 16, 10+i, 12, 'tex/rock.etx', (0.40,0.43,0.38)))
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
    return boxes, props, [], [([0,1.7,55], 0.0), ([4,1.7,55], 0.0)], []

def level_winter_base():
    boxes = [ground(120, 120, 'tex/snow.etx', 1.0, -0.5)]
    boxes += [wall(0,2,-60,120,4,1,'tex/rock.etx',(0.75,0.80,0.85)),
              wall(0,2,60,120,4,1,'tex/rock.etx',(0.75,0.80,0.85)),
              wall(-60,2,0,1,4,120,'tex/rock.etx',(0.75,0.80,0.85)),
              wall(60,2,0,1,4,120,'tex/rock.etx',(0.75,0.80,0.85))]
    # icy mountain walls around
    for i in range(12):
        x = -55 + i*10
        boxes.append(wall(x,10,-56,12,20,10,'tex/ice.etx',(0.70,0.82,0.90)))
    for i in range(8):
        z = -45 + i*13
        boxes.append(wall(54,8,z,10,16,14,'tex/ice.etx',(0.70,0.82,0.90)))
        boxes.append(wall(-54,8,z,10,16,14,'tex/rock.etx',(0.60,0.65,0.70)))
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
    return boxes, props, [], [([0,1.7,45], 0.0), ([4,1.7,45], 0.0)], []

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

    # levels (.elvl)
    levels = {}
    def build_level(fname, name, desc, sky, fog, flags, builder):
        boxes, props, wps, spawns, targets = builder()
        assets['maps/'+fname+'.elvl'] = make_elvl(name, 'Encombat', desc, sky, fog, flags, boxes, props, wps, spawns, targets)
        levels[fname] = (len(boxes), len(props))
    build_level('proving_ground','Полигон','Огневой полигон: стенды, тир, мишени, укрытия',0x9aaab8,0x9aaab8,0, level_proving_ground)
    build_level('night_proving_ground','Ночной полигон','Ночной полигон: доступен ПНВ (клавиша N)',0x0b1218,0x0b1218,3, level_night_proving_ground)
    build_level('city_block','Участок города','Многоуровневый городской квартал с входимыми зданиями',0x8a97a3,0x8a97a3,0, level_city_block)
    build_level('forest_mountain','Лесной-горный ландшафт','Летний Кавказ: лес, горные склоны, укрытия',0x8fa8b8,0x8fa8b8,0, level_forest_mountain)
    build_level('winter_base','Военная база','Зимняя база в ледяных горах',0xb4c6d6,0xb4c6d6,0, level_winter_base)

    # populate proving ground with every weapon on the stands & in the range
    pg = assets['maps/proving_ground.elvl']
    # rebuild proving_ground with all 68 weapons placed on stands and tables
    boxes, props, _, spawns, targets = level_proving_ground()
    wps = []
    for i, wn in enumerate(wnames):
        row = i // 6; col = i % 6
        wps.append(([-28+col*10.0, 1.42+ (row//4)*0.4, 20 + (row%4)*1.4], wn, []))
    assets['maps/proving_ground.elvl'] = make_elvl('Полигон','Encombat','68 видов вооружения на стендах + тир с мишенями',0x9aaab8,0x9aaab8,0, boxes, props, wps, spawns, targets)
    boxes2, props2, _, spawns2, targets2 = level_night_proving_ground()
    assets['maps/night_proving_ground.elvl'] = make_elvl('Ночной полигон','Encombat','Ночной тир с ПНВ (N) и полным арсеналом',0x0b1218,0x0b1218,3, boxes2, props2, wps, spawns2, targets2)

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
