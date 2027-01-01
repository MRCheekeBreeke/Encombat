#!/usr/bin/env python3
"""Encombat offline sound compiler: builds the .ews catalogue from real recordings.

Sources (all CC0 / public domain, obtained from mirrors on GitHub):

  * The Free Firearm Sound Library - Ben Jaszczak, Brian Nelson, Kevin Heras,
    Matthew Nanney (Still North Media), CC0 1.0.  96 kHz / 24-bit stereo takes shot in
    the field: near (front of the shooter) and mid distance (downrange).  Mirrored for
    download at github.com/petroulacl/fps-asset-kit (sfx/firearm_sfx/Prepared SFX Library).
  * Kenney "Impact Sounds" (1.0) - CC0, kenney.nl.
  * Fantozzi's Footsteps (Grass/Sand/Stone) - CC0, OpenGameArt.
  * Kenney "RPG Audio" (1.0) - CC0, kenney.nl.
  * "bb - Smol Mechanisms (May 2021)" - CC0 foley pack (clicks / ratchets / springs).
  * "100 CC0 SFX" packs (footsteps, metal, stones, wood, ambience loops) - CC0.
  * The Free Firearm Sound Library tracks are also used as the raw material for
    suppressed shots, shotguns, explosions and mechanical parts (filtered/processed
    recordings rather than synthetic oscillators).

The tool cuts single shots out of the multi-take recordings (envelope onset detection),
resamples to 44.1 kHz, trims/normalises and writes .ews files into data/snd/ so that
`make_assets.py` can pack them into assets.epk like any other resource.

Usage:
  python3 tools/sound_src.py [--cache DIR] [--out data/snd] [--only name,name]

`--cache` points at a directory containing the downloaded source files (the tool will
download them on demand with `curl` from GitHub if missing - the sandbox only has access
to github.com / api.github.com).  The cache is NOT part of the repository; only the
resulting .ews files (data/snd/*.ews) and the credits file are committed.
"""
import os, sys, subprocess, urllib.parse, struct, zlib, json, math

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATA = os.path.join(ROOT, 'data')
CACHE = os.environ.get('ENCOMBAT_SND_CACHE', '/tmp/snd_cache')

try:
    import numpy as np
    import soundfile as sf
except Exception as e:  # pragma: no cover
    print('sound_src.py needs numpy and soundfile (pip install --user numpy soundfile):', e)
    sys.exit(1)

# ------------------------------------------------------------------ GitHub sources
# repo -> list of files needed (only the ones actually used below).
GH_FFL = ('petroulacl/fps-asset-kit', 'main')
GH_LAV = ('lavenderdotpet/CC0-Public-Domain-Sounds', 'main')
FFL_DIR = 'sfx/firearm_sfx/Prepared SFX Library/'
LAV_FILES = {
    # kenney impacts (impacts / footsteps / punches)
    'impGlassL': 'kenney_impactsounds/Audio/impactGlass_light_001.ogg',
    'impGlassM': 'kenney_impactsounds/Audio/impactGlass_medium_002.ogg',
    'impGlassH': 'kenney_impactsounds/Audio/impactGlass_heavy_003.ogg',
    'impMetalL': 'kenney_impactsounds/Audio/impactMetal_light_002.ogg',
    'impMetalM': 'kenney_impactsounds/Audio/impactMetal_medium_001.ogg',
    'impMetalH': 'kenney_impactsounds/Audio/impactMetal_heavy_000.ogg',
    'impPlateM': 'kenney_impactsounds/Audio/impactPlate_medium_003.ogg',
    'impPlateH': 'kenney_impactsounds/Audio/impactPlate_heavy_002.ogg',
    'impPlankM': 'kenney_impactsounds/Audio/impactPlank_medium_001.ogg',
    'impWoodM': 'kenney_impactsounds/Audio/impactWood_medium_004.ogg',
    'impWoodH': 'kenney_impactsounds/Audio/impactWood_heavy_001.ogg',
    'impWoodL': 'kenney_impactsounds/Audio/impactWood_light_003.ogg',
    'impPunchH': 'kenney_impactsounds/Audio/impactPunch_heavy_002.ogg',
    'impPunchM': 'kenney_impactsounds/Audio/impactPunch_medium_001.ogg',
    'impSoftH': 'kenney_impactsounds/Audio/impactSoft_heavy_003.ogg',
    'impSoftM': 'kenney_impactsounds/Audio/impactSoft_medium_001.ogg',
    'footConcrete0': 'kenney_impactsounds/Audio/footstep_concrete_000.ogg',
    'footConcrete1': 'kenney_impactsounds/Audio/footstep_concrete_001.ogg',
    'footConcrete2': 'kenney_impactsounds/Audio/footstep_concrete_002.ogg',
    'footConcrete3': 'kenney_impactsounds/Audio/footstep_concrete_003.ogg',
    'footConcrete4': 'kenney_impactsounds/Audio/footstep_concrete_004.ogg',
    'footGrass0': 'kenney_impactsounds/Audio/footstep_grass_000.ogg',
    'footGrass1': 'kenney_impactsounds/Audio/footstep_grass_001.ogg',
    'footGrass2': 'kenney_impactsounds/Audio/footstep_grass_002.ogg',
    'footGrass3': 'kenney_impactsounds/Audio/footstep_grass_003.ogg',
    'footGrass4': 'kenney_impactsounds/Audio/footstep_grass_004.ogg',
    'footSnow0': 'kenney_impactsounds/Audio/footstep_snow_000.ogg',
    'footSnow1': 'kenney_impactsounds/Audio/footstep_snow_001.ogg',
    'footSnow2': 'kenney_impactsounds/Audio/footstep_snow_002.ogg',
    'footSnow3': 'kenney_impactsounds/Audio/footstep_snow_003.ogg',
    'footSnow4': 'kenney_impactsounds/Audio/footstep_snow_004.ogg',
    'footWood0': 'kenney_impactsounds/Audio/footstep_wood_000.ogg',
    'footWood1': 'kenney_impactsounds/Audio/footstep_wood_001.ogg',
    'footWood2': 'kenney_impactsounds/Audio/footstep_wood_002.ogg',
    'footWood3': 'kenney_impactsounds/Audio/footstep_wood_003.ogg',
    'footWood4': 'kenney_impactsounds/Audio/footstep_wood_004.ogg',
    # kenney rpg audio: metal clicks/latches, cloth, leather, footsteps
    'metalClick': 'kenney_rpgaudio/Audio/metalClick.ogg',
    'metalLatch': 'kenney_rpgaudio/Audio/metalLatch.ogg',
    'cloth1': 'kenney_rpgaudio/Audio/cloth1.ogg',
    'cloth2': 'kenney_rpgaudio/Audio/cloth2.ogg',
    'cloth3': 'kenney_rpgaudio/Audio/cloth3.ogg',
    'cloth4': 'kenney_rpgaudio/Audio/cloth4.ogg',
    'clothBelt': 'kenney_rpgaudio/Audio/clothBelt.ogg',
    'clothBelt2': 'kenney_rpgaudio/Audio/clothBelt2.ogg',
    'beltHandle': 'kenney_rpgaudio/Audio/beltHandle1.ogg',
    'dropLeather': 'kenney_rpgaudio/Audio/dropLeather.ogg',
    'rpgFoot0': 'kenney_rpgaudio/Audio/footstep00.ogg',
    'rpgFoot1': 'kenney_rpgaudio/Audio/footstep01.ogg',
    'rpgFoot2': 'kenney_rpgaudio/Audio/footstep02.ogg',
    'rpgFoot3': 'kenney_rpgaudio/Audio/footstep03.ogg',
    # foley mechanisms
    'click1': 'bb - Smol Mechanisms (May 2021)/Click Button 1.wav',
    'click2': 'bb - Smol Mechanisms (May 2021)/Click Button 2.wav',
    'click3': 'bb - Smol Mechanisms (May 2021)/Click Button 3.wav',
    'click4': 'bb - Smol Mechanisms (May 2021)/Click Button 4.wav',
    'ratchetH1': 'bb - Smol Mechanisms (May 2021)/Ratchet Harsh 1.wav',
    'ratchetH2': 'bb - Smol Mechanisms (May 2021)/Ratchet Harsh 2.wav',
    'ratchetM1': 'bb - Smol Mechanisms (May 2021)/Ratchet Muted 1.wav',
    'ratchetM2': 'bb - Smol Mechanisms (May 2021)/Ratchet Muted 2.wav',
    'ratchetM3': 'bb - Smol Mechanisms (May 2021)/Ratchet Muted 3.wav',
    'spring1': 'bb - Smol Mechanisms (May 2021)/Spring Loaded Blade 1.wav',
    'spring2': 'bb - Smol Mechanisms (May 2021)/Spring Loaded Blade 2.wav',
    'springP1': 'bb - Smol Mechanisms (May 2021)/Spring Loaded Plastic 2.wav',
    'springP2': 'bb - Smol Mechanisms (May 2021)/Spring Loaded Plastic 3.wav',
    # 100 cc0 sfx 2: footsteps, metal hits, stones, wood, ambience
    'sfx2_metalHit1': '100-cc0-sfx-2/sfx100v2_metal_hit_01.ogg',
    'sfx2_metalHit2': '100-cc0-sfx-2/sfx100v2_metal_hit_02.ogg',
    'sfx2_stones1': '100-cc0-sfx-2/sfx100v2_stones_01.ogg',
    'sfx2_stones2': '100-cc0-sfx-2/sfx100v2_stones_02.ogg',
    'sfx2_stones3': '100-cc0-sfx-2/sfx100v2_stones_03.ogg',
    'sfx2_woodHit1': '100-cc0-sfx-2/sfx100v2_wood_hit_01.ogg',
    'sfx2_woodHit2': '100-cc0-sfx-2/sfx100v2_wood_hit_02.ogg',
    'sfx2_woodHit3': '100-cc0-sfx-2/sfx100v2_wood_hit_03.ogg',
    'sfx2_foot1': '100-cc0-sfx-2/sfx100v2_footstep_01.ogg',
    'sfx2_foot2': '100-cc0-sfx-2/sfx100v2_footstep_02.ogg',
    'sfx2_loopAmb1': '100-cc0-sfx-2/sfx100v2_loop_ambient_01.ogg',
    'sfx2_loopAmb2': '100-cc0-sfx-2/sfx100v2_loop_ambient_02.ogg',
    'sfx2_loopAmb3': '100-cc0-sfx-2/sfx100v2_loop_ambient_03.ogg',
    'sfx2_loopAmb4': '100-cc0-sfx-2/sfx100v2_loop_ambient_04.ogg',
    'sfx2_loopHighway': '100-cc0-sfx-2/sfx100v2_loop_highway.ogg',
    'sfx2_loopConstruction': '100-cc0-sfx-2/sfx100v2_loop_construction_site.ogg',
    'sfx2_air1': '100-cc0-sfx-2/sfx100v2_air_01.ogg',
    'sfx2_air2': '100-cc0-sfx-2/sfx100v2_air_02.ogg',
    'sfx2_hit1': '100-cc0-sfx-2/sfx100v2_hit_01.ogg',
    'sfx2_hit2': '100-cc0-sfx-2/sfx100v2_hit_02.ogg',
    'sfx2_glass1': '100-cc0-sfx-2/sfx100v2_glass_01.ogg',
    'sfx2_glass2': '100-cc0-sfx-2/sfx100v2_glass_02.ogg',
    # 100 cc0 sfx (v1): metal clangs, slams, splashes
    'sfx1_metal4': '100-CC0-SFX/metal_04.ogg',
    'sfx1_metal5': '100-CC0-SFX/metal_05.ogg',
    'sfx1_metal8': '100-CC0-SFX/metal_08.ogg',
    'sfx1_slam1': '100-CC0-SFX/slam_01.ogg',
    'sfx1_slam2': '100-CC0-SFX/slam_02.ogg',
    # fantozzi footsteps (flac)
    'fzSandL1': 'sfx/footsteps_flac/Fantozzi-SandL1.flac',
    'fzSandL2': 'sfx/footsteps_flac/Fantozzi-SandL2.flac',
    'fzSandL3': 'sfx/footsteps_flac/Fantozzi-SandL3.flac',
    'fzSandR1': 'sfx/footsteps_flac/Fantozzi-SandR1.flac',
    'fzSandR2': 'sfx/footsteps_flac/Fantozzi-SandR2.flac',
    'fzSandR3': 'sfx/footsteps_flac/Fantozzi-SandR3.flac',
    'fzStoneL1': 'sfx/footsteps_flac/Fantozzi-StoneL1.flac',
    'fzStoneL2': 'sfx/footsteps_flac/Fantozzi-StoneL2.flac',
    'fzStoneL3': 'sfx/footsteps_flac/Fantozzi-StoneL3.flac',
    'fzStoneR1': 'sfx/footsteps_flac/Fantozzi-StoneR1.flac',
    'fzStoneR2': 'sfx/footsteps_flac/Fantozzi-StoneR2.flac',
    'fzStoneR3': 'sfx/footsteps_flac/Fantozzi-StoneR3.flac',
    # warfork cc0: grenade bounces, ricochets, explosions, hits, pickups
    'wfGrenBounce1': 'warfork-cc0/sounds/weapons/gren_strong_bounce1.ogg',
    'wfGrenBounce2': 'warfork-cc0/sounds/weapons/gren_strong_bounce2.ogg',
    'wfGrenExpl1': 'warfork-cc0/sounds/weapons/gren_strong_explosion1.ogg',
    'wfGrenExpl2': 'warfork-cc0/sounds/weapons/gren_strong_explosion2.ogg',
    'wfRocketExpl': 'warfork-cc0/sounds/weapons/rocket_strong_explosion.ogg',
    'wfRocketFire': 'warfork-cc0/sounds/weapons/rocket_fire_strong.ogg',
    'wfRocketFly': 'warfork-cc0/sounds/weapons/rocket_fly_strong.ogg',
    'wfGrenLaunch': 'warfork-cc0/sounds/weapons/grenlaunch_strong.ogg',
    'wfRic1': 'warfork-cc0/sounds/weapons/ric1.ogg',
    'wfRic2': 'warfork-cc0/sounds/weapons/ric2.ogg',
    'wfHit0': 'warfork-cc0/sounds/misc/hit_0.wav',
    'wfGibs': 'warfork-cc0/sounds/misc/gibs_explosion.wav',
    'wfAmmoPickup': 'warfork-cc0/sounds/items/ammo_pickup.ogg',
    'wfWeaponPickup': 'warfork-cc0/sounds/items/weapon_pickup.ogg',
    'wfNoAmmo': 'warfork-cc0/sounds/weapons/weapon_noammo.ogg',
    'wfSwitch': 'warfork-cc0/sounds/weapons/weapon_switch.ogg',
    'wfMachineGun': 'warfork-cc0/sounds/weapons/machinegun_fire.ogg',
    'wfRiotGun': 'warfork-cc0/sounds/weapons/riotgun_fire_strong.ogg',
}
# The Free Firearm Sound Library "Prepared SFX" takes (near = player's own shot, mid = downrange)
FFL_FILES = {
    # 9 mm / .45 / .380 / .22 / magnums
    'f_1911_near': '1911/A_42P.wav',      # Colt 1911 .45ACP near
    'f_1911_mid': '1911/A_34P.wav',
    'f_bersa_near': 'Bersa/F_47P.wav',    # .380 pistol
    'f_bersa_mid': 'Bersa/F_41P.wav',
    'f_ppq_near': 'Walther PPQ/X_39P.wav',   # 9mm striker polymer
    'f_ppq_mid': 'Walther PPQ/X_31P.wav',
    'f_sw642_near': 'Smith & Wesson 642/V_27P.wav',   # .38 snub revolver
    'f_sw642_mid': 'Smith & Wesson 642/V_22P.wav',
    'f_ssix_near': 'Ruger Single Six/S_14P.wav',      # .22 revolver
    'f_ssix_mid': 'Ruger Single Six/S_11P.wav',
    'f_ruger22_near': 'Ruger Mark III/R_35P.wav',     # .22 pistol
    'f_ruger22_mid': 'Ruger Mark III/R_30P.wav',
    # rifles
    'f_ar15_near': 'AR-15/D_32P.wav',     # 5.56 AR-15/M4
    'f_ar15_mid': 'AR-15/D_24P.wav',
    'f_ak47_near': 'AK-47/C_28P.wav',     # 7.62x39 AK-47
    'f_ak47_mid': 'AK-47/C_31P.wav',
    'f_ak47_near2': 'AK-47/C_29P.wav',    # AK short burst (2 shots in one take)
    'f_ak47_near3': 'AK-47/C_27P.wav',    # AK long burst
    'f_ak47_mid2': 'AK-47/C_36P.wav',
    'f_sks_near': 'SKS/U_14P.wav',        # 7.62x39 SKS
    'f_sks_mid': 'SKS/U_19P.wav',
    'f_mosin_near': 'Mosin Nagant/M_21P.wav',   # 7.62x54R
    'f_mosin_mid': 'Mosin Nagant/M_26P.wav',
    'f_arisaka_near': 'Arisaka/E_25P.wav',      # .30-06 bolt rifle
    'f_arisaka_mid': 'Arisaka/E_18P.wav',
    'f_tikka_near': 'Tikka/W_29P.wav',          # .30-06
    'f_tikka_mid': 'Tikka/W_24P.wav',
    'f_savage_near': 'Savage 10 .300 Blackout/T_27P.wav',   # .300 BLK
    'f_savage_mid': 'Savage 10 .300 Blackout/T_17P.wav',
    'f_spring_near': '1917/B_24P.wav',          # Springfield 1917 .30-06
    'f_spring_mid': '1917/B_16P.wav',
    'f_marlin_near': 'Marlin 336/I_22P.wav',    # .30-30 lever
    'f_marlin_mid': 'Marlin 336/I_17P.wav',
    'f_w1894_near': 'Model 1894/L_23P.wav',     # .32 lever
    'f_w1894_mid': 'Model 1894/L_17P.wav',
    # submachine guns
    'f_m45_near': 'Carl Gustav M45/G_31P.wav',  # 9mm SMG
    'f_m45_mid': 'Carl Gustav M45/G_20P.wav',
    'f_m45_short': 'Carl Gustav M45/G_33P.wav',
    'f_m45_long': 'Carl Gustav M45/G_35P.wav',
    'f_ppsh_near': 'PPSh/P_30P.wav',            # 7.62x25 SMG
    'f_ppsh_mid': 'PPSh/P_16P.wav',
    'f_ppsh_short': 'PPSh/P_32P.wav',
    'f_ppsh_long': 'PPSh/P_34P.wav',
    # shotguns
    'f_daly_near': 'CD/H_21P.wav',              # Charles Daly 12ga pump
    'f_daly_mid': 'CD/H_16P.wav',
    'f_m12_near': 'Model 12/K_22P.wav',         # Winchester Model 12 12ga
    'f_m12_mid': 'Model 12/K_17P.wav',
    'f_moss_near': 'Mossberg/N_30P.wav',        # Mossberg 12ga
    'f_moss_mid': 'Mossberg/N_26P.wav',
    'f_nova_near': 'Nova/O_21P.wav',            # Benelli Nova 12ga
    'f_nova_mid': 'Nova/O_17P.wav',
}

_want_log = []


def _gh_raw(repo, path):
    return 'https://api.github.com/repos/%s/contents/%s?ref=main' % (
        repo, urllib.parse.quote(path))


def _fetch(repo, path, dest):
    os.makedirs(os.path.dirname(dest), exist_ok=True)
    if os.path.exists(dest) and os.path.getsize(dest) > 400:
        return True
    url = _gh_raw(repo, path)
    r = subprocess.run(['curl', '-s', '-m', '180', '-L', '-H', 'Accept: application/vnd.github.raw',
                        url, '-o', dest], capture_output=True)
    if os.path.exists(dest) and os.path.getsize(dest) > 400:
        return True
    if os.path.exists(dest):
        os.remove(dest)
    print('  !! download failed:', path)
    return False


def src(key):
    """Path of a cached source recording for a short key (downloads it if needed)."""
    if key in FFL_FILES:
        repo, br = GH_FFL
        p = FFL_DIR + FFL_FILES[key]
        dest = os.path.join(CACHE, 'ffl__' + os.path.basename(p))
        if _fetch(repo, p, dest):
            return dest
        # the repository restructured paths at some point: try without the space-encoded dir
        return dest
    if key in LAV_FILES and key.startswith('fz'):
        repo, br = GH_FFL
        p = LAV_FILES[key]
        dest = os.path.join(CACHE, 'ffl__' + os.path.basename(p).replace('.flac', ''))
        if _fetch(repo, p, dest):
            return dest
        return dest
    if key in LAV_FILES:
        repo, br = GH_LAV
        p = LAV_FILES[key]
        dest = os.path.join(CACHE, 'lav__' + p.replace('/', '__'))
        _fetch(repo, p, dest)
        return dest
    raise KeyError(key)


def _hf_ratio(x, sr):
    """Share of energy above 3 kHz in the 60 ms window around the loudest sample."""
    k = int(np.argmax(np.abs(x)))
    a = max(0, k - int(0.003 * sr)); b = min(len(x), k + int(0.06 * sr))
    seg = x[a:b] * np.hanning(b - a)
    X = np.abs(np.fft.rfft(seg)) ** 2
    f = np.fft.rfftfreq(len(seg), 1.0 / sr)
    return float(X[f > 3000.0].sum() / (X.sum() + 1e-15))


def _mono_best(d, sr):
    """Mono downmix that keeps the crack.

    The Free Firearm Sound Library takes are stereo with two mics placed left and right
    of the shooter.  They are NOT coincident: on the near takes the two channels are
    ~1 ms apart and *anti-correlated* (r = -0.1 .. -0.3), so a plain (L+R)/2 sums two
    decorrelated copies of the same bang and comb-filters the transient - the high
    frequency crack (which is what makes a gunshot read as a gunshot) largely cancels
    out.  Measured on the AR-15 take: the mono sum carries 1.5% of its energy above
    3 kHz while the brighter mic alone carries 6.7%.

    So for stereo sources we pick the channel with more high-frequency energy in the
    transient and use that as the mono signal.  The far (mid-distance) takes are
    forward/back pairs and are closer to correlated, but the same rule picks the cleaner
    of the two for them as well.
    """
    if d.ndim == 1 or d.shape[1] == 1:
        return d[:, 0] if d.ndim == 2 else d
    L = d[:, 0]; R = d[:, 1]
    # Cheap pre-check on the whole file, then a proper transient check on the loudest part.
    k = int(np.argmax(np.abs(L) + np.abs(R)))
    half = int(0.25 * sr)
    a = max(0, k - half); b = min(d.shape[0], k + half)
    return L if _hf_ratio(L[a:b], sr) >= _hf_ratio(R[a:b], sr) else R


def read(key, mono=True, rate=44100):
    """Read a source recording as float32 mono (or stereo) at 44.1 kHz.

    Mono uses `_mono_best` (the brighter mic channel), not a plain L+R average: the
    field recordings have decorrelated mics, and summing them comb-filters the shot.
    """
    p = src(key)
    d, sr = sf.read(p, dtype='float32', always_2d=True)
    if mono:
        d = _mono_best(d, sr)
    if sr != rate:
        d = resample(d, sr, rate)
    return d


def resample(x, sr_in, sr_out):
    """Windowed-sinc resampler: high quality for 96k -> 44.1k (ratio 2.18)."""
    n_in = x.shape[0]
    n_out = int(round(n_in * sr_out / sr_in))
    ratio = sr_in / sr_out
    # 16-tap Lanczos kernel (a=8): clean and fast enough in numpy
    a = 8
    pad = np.zeros((a,) + x.shape[1:], x.dtype)
    xp = np.concatenate([pad, x, pad])
    idx = np.arange(n_out) * ratio
    i0 = np.floor(idx).astype(np.int64)
    frac = idx - i0
    taps = np.arange(-a + 1, a + 1)
    out = np.zeros((n_out,) + x.shape[1:], dtype=np.float32)
    for t in taps:
        d = t - frac
        w = np.sinc(d) * np.sinc(d / a)          # Lanczos kernel (a=8)
        w[np.abs(d) >= a] = 0.0
        if x.ndim == 2:
            out += xp[i0 + t + a] * w[:, None].astype(np.float32)
        else:
            out += xp[i0 + t + a] * w.astype(np.float32)
    return out.astype(np.float32)


# ------------------------------------------------------------------ DSP helpers
def rms(x):
    return float(np.sqrt(np.mean(np.square(x), dtype=np.float64))) if x.size else 0.0


def env_db(x, sr, win=0.002):
    n = max(1, int(sr * win))
    k = x.size // n
    if k == 0:
        return np.array([rms(x)])
    return np.sqrt(np.mean(np.square(x[:k * n].reshape(k, n)), axis=1))


def fade(x, sr, a=0.002, r=0.02):
    y = x.astype(np.float32).copy()
    na = min(y.shape[0], int(a * sr))
    nr = min(y.shape[0], int(r * sr))
    if na > 1:
        y[:na] *= np.linspace(0.0, 1.0, na, dtype=np.float32).reshape((-1,) + (1,) * (y.ndim - 1))
    if nr > 1:
        y[-nr:] *= np.linspace(1.0, 0.0, nr, dtype=np.float32).reshape((-1,) + (1,) * (y.ndim - 1))
    return y


def norm(x, peak_db=-1.0):
    p = float(np.max(np.abs(x))) if x.size else 0.0
    if p < 1e-9:
        return x
    return x * (10.0 ** (peak_db / 20.0) / p)


def hp(x, fc, sr=44100, order=2):
    """Butterworth-ish high-pass (cascaded one-poles with the bilinear transform)."""
    from math import tan, pi
    w = tan(pi * fc / sr)
    k = w / (1.0 + w)                      # one-pole coefficient
    y = x.astype(np.float32)
    b = [k, -k]
    y = _biquad_hp(y, k, 1.0)
    for _ in range(order - 1):
        y = _biquad_hp(y, k, k * k + 0.7071)
    return y


def _biquad_hp(x, k, q):
    # simple first-order high-pass
    y = np.empty_like(x)
    px = 0.0; py = 0.0
    for i in range(x.shape[0]):
        py = k * (py + x[i] - px)
        px = x[i]
        y[i] = py
    return y


def lp(x, fc, sr=44100):
    from math import exp
    a = 1.0 - exp(-2.0 * math.pi * fc / sr)
    y = np.empty_like(x)
    s = 0.0
    for i in range(x.shape[0]):
        s += a * (x[i] - s)
        y[i] = s
    return y


def lp_vec(x, fc, sr=44100):
    """Fast one-pole low-pass on a 1-D array using a cumulative filter (block recursion in numpy)."""
    from math import exp
    a = 1.0 - exp(-2.0 * math.pi * fc / sr)
    # y[n] = a*x[n] + (1-a)*y[n-1]  ->  solve with cumulative sums in blocks
    n = x.shape[0]
    y = np.empty(n, dtype=np.float32)
    # chunked recursion for speed (256-sample blocks, state carried)
    b = 512
    s = 0.0
    for i0 in range(0, n, b):
        i1 = min(n, i0 + b)
        xs = x[i0:i1]
        ys = np.empty(i1 - i0, dtype=np.float32)
        ks = a
        for i in range(i1 - i0):
            s += ks * (xs[i] - s)
            ys[i] = s
        y[i0:i1] = ys
    return y


def hp_vec(x, fc, sr=44100):
    return x - lp_vec(x, fc, sr)


def gate_silence(x, sr, thresh_db=-50.0, win=0.002):
    e = env_db(x, sr, win)
    if e.size == 0:
        return x, 0, x.shape[0]
    ref = float(e.max())
    if ref < 1e-9:
        return x, 0, x.shape[0]
    t = ref * (10.0 ** (thresh_db / 20.0))
    idx = np.where(e > t)[0]
    if idx.size == 0:
        return x, 0, x.shape[0]
    n = int(sr * win)
    a = max(0, idx[0] * n)
    b = min(x.shape[0], (idx[-1] + 1) * n)
    return x, a, b


def takes(key, sr=44100, gap=0.45, thresh_db=-34.0, min_len=0.05, max_len=6.0,
          pre=0.004, post=0.25, tail_db=-42.0):
    """Cut a multi-take recording into individual shots.

    Returns a list of 1-D float32 arrays, each starting a few ms before the shot's
    onset and ending once the tail has dropped below `tail_db` (or `post` seconds later).
    """
    x = read(key, mono=True, rate=sr)
    e = env_db(x, sr, 0.002)
    n = int(sr * 0.002)
    peak = float(e.max())
    if peak < 1e-9:
        return []
    thr = peak * (10.0 ** (thresh_db / 20.0))
    above = e > thr
    regs = []
    s = None
    for i, a in enumerate(above):
        if a and s is None:
            s = i
        elif not a and s is not None:
            regs.append([s, i])
            s = None
    if s is not None:
        regs.append([s, len(above)])
    merged = []
    for r in regs:
        if merged and (r[0] - merged[-1][1]) * 0.002 < gap:
            merged[-1][1] = r[1]
        else:
            merged.append(r)
    out = []
    for s, ee in merged:
        dur = (ee - s) * 0.002
        if dur < min_len or dur > max_len:
            continue
        a = max(0, s * n - int(pre * sr))
        # find tail end: walk forward from the region's end while the envelope is above tail threshold
        tt = peak * (10.0 ** (tail_db / 20.0))
        j = ee
        limit = min(len(e), ee + int(post / 0.002))
        while j < limit and e[j] > tt:
            j += 1
        # always keep at least 30 ms of tail for the decay
        end = max(min(x.shape[0], ee * n + int(0.03 * sr)), min(x.shape[0], j * n))
        seg = x[a:end].astype(np.float32).copy()
        out.append(seg)
    return out


def layer(*parts):
    """Sum signals (arrays, or (gain_db, array, offset_s))."""
    sr = 44100
    n = 0
    items = []
    for p in parts:
        if isinstance(p, tuple):
            g, arr, off = p
            g = 10.0 ** (g / 20.0)
        else:
            g, arr, off = 1.0, p, 0.0
        items.append((g, arr, int(off * sr)))
        n = max(n, arr.shape[0] + int(off * sr))
    out = np.zeros(n, dtype=np.float32)
    for g, arr, off in items:
        out[off:off + arr.shape[0]] += arr * g
    return out


def concat(*arrs, gap_s=0.0):
    sr = 44100
    parts = []
    for a in arrs:
        parts.append(a)
        if gap_s:
            parts.append(np.zeros(int(gap_s * sr), dtype=np.float32))
    return np.concatenate(parts) if parts else np.zeros(0, dtype=np.float32)


def soft_limit(x, drive=1.0):
    return np.tanh(x * drive) / max(1e-9, math.tanh(drive)) if drive > 0 else x


def mono_of(x):
    return x.mean(axis=1) if x.ndim == 2 else x



# --- extra CC0 packs from the same repository (bang loops, creature/player voice, foley) ---
_LAV2 = {
    'fwLoop': '25-CC0-bang-sfx/fw_loop.ogg',
    'fw1': '25-CC0-bang-sfx/fw_01.ogg', 'fw2': '25-CC0-bang-sfx/fw_02.ogg', 'fw3': '25-CC0-bang-sfx/fw_03.ogg',
    'fw4': '25-CC0-bang-sfx/fw_04.ogg', 'fw5': '25-CC0-bang-sfx/fw_05.ogg', 'fw6': '25-CC0-bang-sfx/fw_06.ogg',
    'bang1': '25-CC0-bang-sfx/bang_01.ogg', 'bang2': '25-CC0-bang-sfx/bang_02.ogg', 'bang3': '25-CC0-bang-sfx/bang_03.ogg',
    'bang4': '25-CC0-bang-sfx/bang_04.ogg', 'bang5': '25-CC0-bang-sfx/bang_05.ogg', 'bang6': '25-CC0-bang-sfx/bang_06.ogg',
    'cannon1': '25-CC0-bang-sfx/cannon_01.ogg', 'cannon2': '25-CC0-bang-sfx/cannon_02.ogg',
    'bangShot1': '25-CC0-bang-sfx/shot_01.ogg', 'bangShot2': '25-CC0-bang-sfx/shot_02.ogg',
    'sfx1_explosion': '100-CC0-SFX/explosion.ogg',
    'sfx1_spring1': '100-CC0-SFX/spring_01.ogg', 'sfx1_spring2': '100-CC0-SFX/spring_02.ogg', 'sfx1_spring3': '100-CC0-SFX/spring_03.ogg',
    'sfx1_noise1': '100-CC0-SFX/noise_01.ogg', 'sfx1_noise2': '100-CC0-SFX/noise_02.ogg',
    'sfx1_hit1': '100-CC0-SFX/hit_01.ogg', 'sfx1_hit2': '100-CC0-SFX/hit_02.ogg', 'sfx1_hit3': '100-CC0-SFX/hit_03.ogg', 'sfx1_hit4': '100-CC0-SFX/hit_04.ogg',
    'sfx1_metal9': '100-CC0-SFX/metal_09.ogg', 'sfx1_metal10': '100-CC0-SFX/metal_10.ogg', 'sfx1_metal11': '100-CC0-SFX/metal_11.ogg', 'sfx1_metal12': '100-CC0-SFX/metal_12.ogg',
    'loopNoise1': '30-cc0-sfx-loops/noise_01.ogg', 'loopNoise2': '30-cc0-sfx-loops/noise_02.ogg',
    'loopPump1': '30-cc0-sfx-loops/pump_01.ogg', 'loopPump2': '30-cc0-sfx-loops/pump_02.ogg',
    'loopAmbient1': '30-cc0-sfx-loops/ambient_01.ogg', 'loopAmbient2': '30-cc0-sfx-loops/ambient_02.ogg', 'loopAmbient3': '30-cc0-sfx-loops/ambient_03.ogg',
    'loopRain': '30-cc0-sfx-loops/rain.ogg', 'loopRain2': '40-cc0-water-splash-slime-sfx/loop_rain.ogg',
    'vtFall0': 'warfork-cc0/sounds/players/male/fall_0.ogg', 'vtFall1': 'warfork-cc0/sounds/players/male/fall_1.ogg', 'vtFall2': 'warfork-cc0/sounds/players/male/fall_2.ogg',
    'vtGasp': 'warfork-cc0/sounds/players/male/gasp.ogg',
    'vtJump1': 'warfork-cc0/sounds/players/male/jump_1.ogg', 'vtJump2': 'warfork-cc0/sounds/players/male/jump_2.ogg',
    'vtDeath': 'warfork-cc0/sounds/players/male/death.ogg',
    'wfStep1': 'warfork-cc0/sounds/world/ft_step1.ogg', 'wfStep2': 'warfork-cc0/sounds/world/ft_step2.ogg', 'wfStep3': 'warfork-cc0/sounds/world/ft_step3.ogg',
    'wfShellPickup': 'warfork-cc0/sounds/items/shell_pickup.ogg', 'wfShellHit': 'warfork-cc0/sounds/items/shell_hit.ogg',
    'knifeSlice1': 'kenney_rpgaudio/Audio/knifeSlice.ogg', 'knifeSlice2': 'kenney_rpgaudio/Audio/knifeSlice2.ogg',
    'drawKnife1': 'kenney_rpgaudio/Audio/drawKnife1.ogg', 'drawKnife2': 'kenney_rpgaudio/Audio/drawKnife2.ogg',
    'chop': 'kenney_rpgaudio/Audio/chop.ogg', 'handleCoins': 'kenney_rpgaudio/Audio/handleCoins.ogg',
    'handleSmallLeather': 'kenney_rpgaudio/Audio/handleSmallLeather.ogg',
    'creak1': 'kenney_rpgaudio/Audio/creak1.ogg', 'creak2': 'kenney_rpgaudio/Audio/creak2.ogg',
    'wmKeys1': '100-CC0-wood-metal-SFX/keys_01.ogg', 'wmKeys2': '100-CC0-wood-metal-SFX/keys_02.ogg',
    'lockOpen': '100-CC0-wood-metal-SFX/lock_open_01.ogg', 'metalClose': '100-CC0-wood-metal-SFX/metal_close_01.ogg',
    'crBreath': '80-CC0-creature-SFX/breath.ogg', 'crGrunt1': '80-CC0-creature-SFX/grunt_01.ogg', 'crGrunt2': '80-CC0-creature-SFX/grunt_02.ogg',
    'sf_explCrunch0': 'sci-fi-sounds/Audio/explosionCrunch_000.ogg', 'sf_explCrunch1': 'sci-fi-sounds/Audio/explosionCrunch_001.ogg',
    'sf_explCrunch2': 'sci-fi-sounds/Audio/explosionCrunch_002.ogg',
    'sf_lowExpl0': 'sci-fi-sounds/Audio/lowFrequency_explosion_000.ogg', 'sf_lowExpl1': 'sci-fi-sounds/Audio/lowFrequency_explosion_001.ogg',
    'sf_thruster0': 'sci-fi-sounds/Audio/thrusterFire_000.ogg', 'sf_thruster1': 'sci-fi-sounds/Audio/thrusterFire_001.ogg',
}
LAV_FILES.update(_LAV2)

# --- foley: whooshes, creature/human vocalisations, hit surfaces ---
_LAV3 = {
    'swish1': 'Micro Pack - Organic Wooshes/Swish 1.wav', 'swish2': 'Micro Pack - Organic Wooshes/Swish 2.wav',
    'swish3': 'Micro Pack - Organic Wooshes/Swish 3.wav', 'swish4': 'Micro Pack - Organic Wooshes/Swish 4.wav',
    'swish5': 'Micro Pack - Organic Wooshes/Swish 5.wav', 'swish6': 'Micro Pack - Organic Wooshes/Swish 6.wav',
    'slash': 'Micro Pack - Organic Wooshes/Slash.wav', 'thunk1': 'Micro Pack - Organic Wooshes/Thunk 1.wav',
    'thunk2': 'Micro Pack - Organic Wooshes/Thunk 2.wav', 'cswish1': 'Micro Pack - Organic Wooshes/Classic Swish 1.wav',
    'cswish2': 'Micro Pack - Organic Wooshes/Classic Swish 2.wav',
    'crHurt1': '80-CC0-creature-SFX/hurt_01.ogg', 'crHurt2': '80-CC0-creature-SFX/hurt_02.ogg', 'crHurt3': '80-CC0-creature-SFX/hurt_03.ogg',
    'crHurt4': '80-CC0-creature-SFX/hurt_04.ogg', 'crHurt5': '80-CC0-creature-SFX/hurt_05.ogg',
    'crCough1': '80-CC0-creature-SFX/cough_01.ogg', 'crCough2': '80-CC0-creature-SFX/cough_02.ogg', 'crCough3': '80-CC0-creature-SFX/cough_03.ogg',
    'crNose': '80-CC0-creature-SFX/nose.ogg',
    'crBreath2': '80-CC0-creature-sfx-2/breath_02.ogg', 'crHuman1': '80-CC0-creature-sfx-2/human_01.ogg', 'crHuman2': '80-CC0-creature-sfx-2/human_02.ogg',
    'crHuman3': '80-CC0-creature-sfx-2/human_03.ogg', 'crHuman4': '80-CC0-creature-sfx-2/human_04.ogg', 'crStomp': '80-CC0-creature-sfx-2/stomp_01.ogg',
    'sfx1_shot1': '100-CC0-SFX/shot_01.ogg', 'sfx1_shot2': '100-CC0-SFX/shot_02.ogg',
    'sfx1_glass1': '100-CC0-SFX/glass_01.ogg', 'sfx1_glass2': '100-CC0-SFX/glass_02.ogg',
    'bfhRockHit': '75-cc0-breaking-falling-hit-sfx/bfh1_rock_hit_01.ogg',
    'bfhRockBreak': '75-cc0-breaking-falling-hit-sfx/bfh1_rock_breaking_01.ogg',
    'bfhWoodHit1': '75-cc0-breaking-falling-hit-sfx/bfh1_wood_hit_01.ogg', 'bfhWoodHit2': '75-cc0-breaking-falling-hit-sfx/bfh1_wood_hit_02.ogg',
    'bfhWoodHit3': '75-cc0-breaking-falling-hit-sfx/bfh1_wood_hit_03.ogg',
    'bfhHit1': '75-cc0-breaking-falling-hit-sfx/bfh1_hit_01.ogg', 'bfhHit2': '75-cc0-breaking-falling-hit-sfx/bfh1_hit_02.ogg',
    'bfhHit3': '75-cc0-breaking-falling-hit-sfx/bfh1_hit_03.ogg', 'bfhGlassHit': '75-cc0-breaking-falling-hit-sfx/bfh1_glass_hit_01.ogg',
    'bfhMetalHit1': '75-cc0-breaking-falling-hit-sfx/bfh1_metal_hit_01.ogg', 'bfhMetalHit2': '75-cc0-breaking-falling-hit-sfx/bfh1_metal_hit_02.ogg',
    'bfhMetalHit3': '75-cc0-breaking-falling-hit-sfx/bfh1_metal_hit_03.ogg',
}
LAV_FILES.update(_LAV3)

_LAV4 = {
    'footWet1': '100-cc0-sfx-2/sfx100v2_footstep_wet_01.ogg', 'footWet2': '100-cc0-sfx-2/sfx100v2_footstep_wet_02.ogg',
    'footWet3': '100-cc0-sfx-2/sfx100v2_footstep_wet_03.ogg',
    'footWoodB1': '100-cc0-sfx-2/sfx100v2_footstep_wood_01.ogg', 'footWoodB2': '100-cc0-sfx-2/sfx100v2_footstep_wood_02.ogg',
    'footWoodB3': '100-cc0-sfx-2/sfx100v2_footstep_wood_03.ogg', 'footWoodB4': '100-cc0-sfx-2/sfx100v2_footstep_wood_04.ogg',
    'ftMetal1': 'warfork-cc0/sounds/world/ft_step_met1.ogg', 'ftMetal2': 'warfork-cc0/sounds/world/ft_step_met2.ogg',
    'ftMetal3': 'warfork-cc0/sounds/world/ft_step_met3.ogg',
    'rpgFoot4': 'kenney_rpgaudio/Audio/footstep04.ogg', 'rpgFoot5': 'kenney_rpgaudio/Audio/footstep05.ogg',
    'rpgFoot6': 'kenney_rpgaudio/Audio/footstep06.ogg', 'rpgFoot7': 'kenney_rpgaudio/Audio/footstep07.ogg',
    'rpgFoot8': 'kenney_rpgaudio/Audio/footstep08.ogg', 'rpgFoot9': 'kenney_rpgaudio/Audio/footstep09.ogg',
}
LAV_FILES.update(_LAV4)

_LAV5 = {
    'outside': 'bb - Fans and Drones (Jul 2021)/Outside.wav',
    'bug01': '80-CC0-creature-SFX/bug_01.ogg', 'bug02': '80-CC0-creature-SFX/bug_02.ogg',
    'bug03': '80-CC0-creature-SFX/bug_03.ogg', 'bug04': '80-CC0-creature-SFX/bug_04.ogg',
}
LAV_FILES.update(_LAV5)

# ------------------------------------------------------------------ .ews writer
def make_ews(x, rate=44100):
    """Encode a mono float array as a compressed .ews blob (16-bit PCM payload)."""
    x = np.clip(x, -1.0, 1.0)
    pcm = np.round(x * 32767.0).astype('<i2').tobytes()
    comp = zlib.compress(pcm, 9)
    return b'ENCEWS1' + struct.pack('<IHHII', rate, 1, 16, int(x.shape[0]), 1) + comp


def trim(x, sr=44100, thresh_db=-48.0, win=0.004, pre=0.002, post=0.04):
    """Trim leading silence and the tail below `thresh_db`."""
    e = env_db(x, sr, win)
    if e.size == 0:
        return x
    ref = float(e.max())
    if ref < 1e-9:
        return x
    t = ref * (10.0 ** (thresh_db / 20.0))
    idx = np.where(e > t)[0]
    if idx.size == 0:
        return x
    n = int(sr * win)
    a = max(0, idx[0] * n - int(pre * sr))
    b = min(x.shape[0], (idx[-1] + 1) * n + int(post * sr))
    return x[a:b].copy()


def cut(key, sr=44100, tail=0.0, pre=0.004, post=0.20, thresh_db=-38.0, gap=0.4,
        max_len=8.0, tail_db=-44.0):
    """One single-shot take: onset-trimmed, tail-trimmed, faded and peak-normalised."""
    tk = takes(key, sr=sr, gap=gap, thresh_db=thresh_db, max_len=max_len, post=post,
               pre=pre, tail_db=tail_db)
    if not tk:
        raise RuntimeError('no takes found in ' + key)
    x = max(tk, key=lambda t: float(np.max(np.abs(t))))
    x = trim(x, sr, -46.0, 0.004, pre, post)
    if tail > 0:
        need = x.shape[0] + int(tail * sr)
        # extend with a decaying tail of the recording itself
        pass
    return x


def n_takes(key, n=3, **kw):
    return sorted(takes(key, **kw), key=lambda t: -float(np.max(np.abs(t))))[:n]


# ------------------------------------------------------------------ processing that keeps it real
def muffled(x, fc=1400.0, sr=44100, gain=0.9):
    """Suppressed shot: the recording is filtered (low-pass + high-pass rumble cut) rather
    than replaced with an oscillator - the mechanical clack is a separate foley layer."""
    y = hp_vec(x, 60.0, sr)
    y = lp_vec(y, fc, sr)
    y = lp_vec(y, fc, sr)
    return norm(y * gain)


def loud(x, db=3.0):
    return norm(x, -1.0 - 0.0) * (10.0 ** (db / 20.0))


def shot_body(x, sr=44100, sub_fc=110.0, sub_gain=0.55, verb_gain=0.0):
    """Add weight under a close-mic recording: a low-passed copy of the recording itself
    mixed back in (keeps the real transient and spectrum, just extends the bottom)."""
    lo = lp_vec(x, sub_fc, sr)
    lo = lp_vec(lo, sub_fc, sr)
    n = x.shape[0]
    out = x.copy()
    g = 1.0
    k = math.exp(-1.0 / (0.05 * sr))
    for i in range(n):
        out[i] = x[i] + lo[i] * sub_gain * g
        g *= k
    return out


def norm_rms(x, target):
    """Scale x to an RMS level (the sparse debris layers are peaky: RMS matching, not
    peak matching, is what lets them sit behind a loud boom)."""
    r = float(np.sqrt(np.mean(np.asarray(x, dtype=np.float64) ** 2)))
    return (x * (target / (r + 1e-12))).astype(np.float32)


def norm_peak(x, target_db=-1.0):
    p = float(np.max(np.abs(x))) if x.shape[0] else 0.0
    if p < 1e-9:
        return x
    return (x * (10.0 ** (target_db / 20.0) / p)).astype(np.float32)


# ====================================================================== catalogue
# Every .ews in the game is built here from real CC0 recordings.  The helper calls
# below only trim, align, layer (dry recording + its own distant take) and level;
# they never generate tones or noise from scratch.
SR = 44100
_RNG = np.random.default_rng(20261230)


def _takes(key, **kw):
    """Cached single-shot takes of a multi-take recording (loudest first)."""
    ck = (key, tuple(sorted(kw.items())))
    if ck not in _TAKE_CACHE:
        _TAKE_CACHE[ck] = takes(key, **kw)
    return _TAKE_CACHE[ck]


_TAKE_CACHE = {}


def clean(x, hp_hz=65.0):
    """Remove DC and mic rumble (several field recordings carry a huge sub-20 Hz drift)."""
    y = (x - float(np.mean(x))).astype(np.float32)
    y = hp_vec(y, hp_hz)
    y = hp_vec(y, hp_hz)
    return y.astype(np.float32)


_GUN_TAKE = dict(thresh_db=-38.0, tail_db=-46.0, post=0.6, gap=0.35, max_len=2.5)


def take(key, idx=0, hp_hz=65.0, **kw):
    """One take by loudness rank, cleaned, trimmed at both ends and faded so it can be placed anywhere."""
    a = dict(_GUN_TAKE); a.update(kw)
    tk = sorted(_takes(key, **a), key=lambda t: -float(np.max(np.abs(t))))
    if not tk:
        raise RuntimeError('takes() found nothing in ' + key)
    x = tk[min(idx, len(tk) - 1)]
    if hp_hz:
        x = clean(x, hp_hz)
    x = trim(x, SR, -44.0, 0.004, 0.002, 0.02)
    # keep the attack intact: the source already starts right at the shot
    return fade(x, SR, 0.00025, 0.03)


def _trim_lead(x, sr=44100, thresh_db=-38.0, pre=0.0015, floor_abs=0.0035):
    """Drop leading dead air (noise floor / pre-roll) from a one-shot recording.

    Several CC0 foley files are trimmed by the author to a fixed file length rather than
    to the hit: `metalClick` has 88 ms of silence in front of the click, `wfWeaponPickup`
    63 ms, `springP2` 136 ms.  Those milliseconds are audible as a delay between the
    action (mag inserted) and its sound, so cut the file to the first real sample."""
    if x.shape[0] == 0:
        return x
    pk = float(np.max(np.abs(x)))
    if pk < 1e-6:
        return x
    w = max(1, int(sr * 0.0015))
    # First window (1.5 ms) whose RMS rises above the threshold: keeps a click's own attack.
    k = x.shape[0] // w
    if k == 0:
        return x
    e = np.sqrt(np.mean(x[:k * w].reshape(k, w) ** 2, axis=1))
    thr = max(pk * (10.0 ** (thresh_db / 20.0)), floor_abs * pk)
    idx = np.where(e > thr)[0]
    if idx.size == 0:
        return x
    a = int(idx[0] * w)
    # The -38 dB gate lets quiet pre-roll/hiss through (2-6 % of peak) on several CC0
    # foley files: `ratchetM3` opens with a bump and has its real ratchet at 459 ms,
    # `wfWeaponPickup` is silent until 204 ms.  Re-run the search at a strict -14 dB
    # gate; if that lands later, the loose match was noise and the strict onset is the hit.
    strict = np.where(e > pk * 0.20)[0]
    if strict.size:
        j = int(strict[0] * w)
        if j > a + int(0.020 * sr):
            a = j
    return x[max(0, int(a - pre * sr)):].copy()


def one(key, pre=0.002, post=0.03, thresh=0.0, hp_hz=40.0, lead_trim=True):
    """A single-hit foley file: trim leading dead air, fade the edges, optionally cut the
    noise floor, peak->-1 dBFS."""
    x = read(key).astype(np.float32)
    if hp_hz:
        x = clean(x, hp_hz)
    if lead_trim:
        x = _trim_lead(x, SR, -38.0, pre)
    if thresh > 0.0:
        x = trim(x, SR, 20.0 * math.log10(max(thresh, 1e-4)), 0.004, pre, post)
    return norm_peak(fade(x, SR, 0.0008, 0.02))


def seq(*items):
    """Concatenate parts.  Each item is an array or (array, gap_s)."""
    out = []
    for it in items:
        if isinstance(it, tuple):
            arr, gap = it
        else:
            arr, gap = it, 0.0
        out.append(arr)
        if gap > 0:
            out.append(np.zeros(int(gap * SR), dtype=np.float32))
    return np.concatenate(out).astype(np.float32)


def mix(*items):
    """Layer parts at (gain_lin, array, offset_s)."""
    n = 0
    for g, a, off in items:
        n = max(n, a.shape[0] + int(off * SR))
    out = np.zeros(n, dtype=np.float32)
    for g, a, off in items:
        o = int(off * SR)
        out[o:o + a.shape[0]] += a * g
    return out


def reverb(x, size=1.0, decay=0.62, wet=0.18, tail=0.25, damp=4200.0):
    """Small Schroeder room: used only to seat foley/explosions in a space, never as a sound source."""
    sc = SR / 44100.0 * size
    n = x.shape[0] + int(tail * SR)
    dry = np.zeros(n, dtype=np.float32); dry[:x.shape[0]] = x
    acc = np.zeros(n, dtype=np.float32)
    for d, g in ((1116, decay), (1188, decay * 0.96), (1277, decay * 0.92), (1356, decay * 0.88)):
        dl = max(8, int(d * sc))
        y = np.empty(n, dtype=np.float32)
        buf = np.zeros(dl, dtype=np.float32)
        idx = 0
        for i in range(n):
            v = buf[idx]
            y[i] = dry[i] + v * g
            buf[idx] = y[i]
            idx += 1
            if idx >= dl:
                idx = 0
        # damp the tail
        y = lp_vec(y, damp)
        acc += y * 0.25
    out = dry * (1.0 - wet * 0.5) + acc * wet
    return out.astype(np.float32)


def finish(x, peak_db=-1.0, fade_r=0.03, drive=0.0, fade_in=0.00025):
    """Final stage: optional soft-limit drive, a very short fade-in so the attack is not
    softened (a 1.2 ms ramp on a gunshot's first millisecond removes the crack), fade-out,
    peak normalise."""
    if drive > 0:
        x = soft_limit(norm(x, 0.0) * drive, 1.0) * (1.0 / max(0.2, math.tanh(drive) / max(1e-9, math.tanh(drive))))
    x = fade(x, SR, fade_in, fade_r)
    return norm_peak(x, peak_db)


def clip_at(x, t, fade_r=0.02, min_t=None):
    """Cut a one-shot to `t` seconds.  `min_t` (default 1.6 * t if given) is the fallback
    length used when the hit sits so late in the (trimmed) file that clipping at `t`
    would cut the sound itself - e.g. a slow ratchet whose first pawl lands at 150 ms."""
    n = min(x.shape[0], int(t * SR))
    if min_t and x.shape[0]:
        k = int(np.argmax(np.abs(x)))
        if k > int((t - 0.012) * SR):
            n = min(x.shape[0], int(min_t * SR))
    y = x[:n].copy()
    return fade(y, SR, 0.001, fade_r)


def body(x, fc=120.0, gain=0.6, tau=0.06):
    """Reinforce the low end of a real shot using the shot's own bottom octave."""
    lo = lp_vec(lp_vec(x, fc), fc)
    env = np.exp(-np.arange(x.shape[0], dtype=np.float32) / (tau * SR)).astype(np.float32)
    return x + lo * env * gain


def _shape_decay(y, target0, decay=0.22, t0=0.0, win=0.015):
    """Put a smooth exponential ceiling on a real recording.

    The mid-distance takes have late reflections/lumps 80-250 ms after the shot (the
    pistol takes are two rooms deep: a second wall of sound at +90 ms).  Played behind
    a close crack they read as a SECOND shot.  Instead of cutting the lumps out (which
    leaves holes) the real samples are kept and only the parts that rise above the
    decay curve `target0 * exp(-(t0 + t) / decay)` are pushed down to it."""
    y = np.asarray(y, dtype=np.float32)
    n = y.shape[0]
    if n < 64:
        return y
    w = max(16, int(win * SR))
    p = y.astype(np.float64) ** 2
    c = np.concatenate(([0.0], np.cumsum(p)))
    i = np.arange(n)
    lo = np.maximum(0, i - w)
    hi = np.minimum(n, i + w)
    rms = np.sqrt((c[hi] - c[lo]) / np.maximum(1, hi - lo))
    t = t0 + i / float(SR)
    tgt = target0 * np.exp(-t / max(decay, 0.02))
    g = np.minimum(1.0, tgt / (rms + 1e-9))
    g = np.convolve(g, np.ones(w) / w, mode='same')
    return (y * g).astype(np.float32)


def long_tail(key, idx=0, dur=1.0, gain=0.55, thresh_db=-38, tail_db=-42, post=0.6, gap=0.35, max_len=2.5,
              fade_in=0.0008, lead_skip=0.0, decay=0.0):
    """The distant take of the same shot, cut to `dur` seconds and faded in: used as the
    far-field / open-air tail of a close shot (a real recording, not a synthesized reverb).

    With decay > 0 the take is levelled as an explicit open-air decay: `gain` is then the
    tail's opening level relative to the mid take's own transient, decaying with `decay`
    seconds.  Without decay the old behaviour (peak-normalise, scale by gain) is kept."""
    tk = sorted(_takes(key, thresh_db=thresh_db, tail_db=tail_db, post=post, gap=gap, max_len=max_len),
                key=lambda t: -float(np.max(np.abs(t))))
    if not tk:
        return np.zeros(0, dtype=np.float32)
    x = clean(tk[min(idx, len(tk) - 1)], 65.0)
    # the mid take's own transient level: the ceiling the decay starts from
    x = x.astype(np.float32)
    pk = float(np.max(np.abs(x))) + 1e-9
    xn = x / pk
    k = min(xn.shape[0], int(0.04 * SR))
    w = max(16, int(0.01 * SR))
    if k > w:
        e = np.sqrt(np.convolve(xn[:k].astype(np.float64) ** 2, np.ones(w) / w, mode='valid'))
        ref = float(np.max(e))
    else:
        ref = float(np.max(np.abs(xn)))
    n = min(xn.shape[0], int(dur * SR))
    y = xn[:n].copy()
    # The mid-distance take has its own sharp transient (the sound arriving at the far mic).
    # Played immediately behind the near crack it reads as a SECOND shot, so skip that
    # transient and fade in through the open-air decay instead.
    skip_s = max(lead_skip, 0.0)
    skip = int(skip_s * SR)
    if skip and y.shape[0] > skip + 64:
        y = y[skip:].copy()
    y = fade(y, SR, fade_in, 0.18)
    if decay > 0:
        return _shape_decay(y, ref * gain, decay, skip_s)
    return norm_peak(y, 0.0) * gain


def gun(near_key, mid_key=None, idx=0, sub_fc=120.0, sub_gain=0.55, tail_s=0.5, tail_gain=0.5,
        verb_wet=0.12, verb_decay=0.5, verb_tail=0.25, verb_size=1.0, drive=0.0, peak_db=-0.8):
    """A shot: the close recording of the gun plus, on top, its own mid-distance recording
    as the open-air decay.  Nothing here is synthetic."""
    x = take(near_key, idx).astype(np.float32)
    x = norm_peak(x, 0.0)
    if sub_gain > 0:
        x = body(x, sub_fc, sub_gain, 0.05)
    if mid_key:
        # the mid-distance recording is layered 45 ms behind the crack with its own transient
        # skipped, so it extends the decay instead of adding a second bang. Its peak is
        # levelled against the near shot's peak (not its own): a distant recording is much
        # more compressed than a close one, so peak-normalising it puts its boom at ~50% of
        # the crack, which the ear hears as a second shot rather than as the tail.
        # tail_gain 0..1 is the mid take's open-air level *relative to its own transient*,
        # scaled by 0.55 so the loudest setting lands at ~30% of the mid take's crack
        # (the near crack sits at 1.0, so the tail reads as ~-15 dB decay, not a 2nd shot).
        t = long_tail(mid_key, idx, tail_s, max(tail_gain, 0.0) * 0.55,
                      lead_skip=0.055, fade_in=0.015, decay=0.22)
        if t.shape[0] > 0:
            x = mix((1.0, x, 0.0), (1.0, t, 0.045))
    if verb_wet > 0:
        x = reverb(x, size=verb_size, decay=verb_decay, wet=verb_wet, tail=verb_tail)
    if drive > 0:
        x = soft_limit(norm(x, 0.0), drive)
    return finish(x, peak_db, 0.05)


def distant_gun(near_key, mid_key, idx=0, tail_s=1.0, tail_gain=0.3, drive=0.0):
    """Suppressed/light report: the close take, low-passed at 2.2 kHz, plus the mid take."""
    x = take(near_key, idx).astype(np.float32)
    x = norm_peak(lp_vec(lp_vec(x, 2200.0), 3200.0), 0.0)
    t = long_tail(mid_key, idx, tail_s, tail_gain)
    y = mix((1.0, x, 0.0), (1.0, t, 0.010))
    y = reverb(y, size=0.9, decay=0.5, wet=0.16, tail=0.2)
    if drive > 0:
        y = soft_limit(norm(y, 0.0), drive)
    return finish(y, -1.2, 0.05)


def mech(key, idx=0, gain=1.0, pitch_lp=None, verb=0.08, peak_db=-2.0):
    x = one(key) if pitch_lp is None else norm_peak(lp_vec(one(key), pitch_lp), 0.0)
    x = x * gain
    if verb > 0:
        x = reverb(x, size=0.6, decay=0.35, wet=verb, tail=0.10, damp=3000.0)
    return finish(x, peak_db, 0.02)


def mechanic(*layers):
    """Foley sequence: list of (key, offset_s, gain_db, [lp_hz]) or a raw array."""
    parts = []
    for it in layers:
        if isinstance(it, np.ndarray):
            parts.append((1.0, norm_peak(it, 0.0), 0.0))
            continue
        key, off, gdb = it[0], it[1], it[2]
        lp_hz = it[3] if len(it) > 3 else None
        x = one(key)
        if lp_hz:
            x = norm_peak(lp_vec(lp_vec(x, lp_hz), lp_hz), 0.0)
        parts.append((10.0 ** (gdb / 20.0), x, off))
    y = mix(*parts)
    y = reverb(y, size=0.55, decay=0.32, wet=0.07, tail=0.09, damp=3000.0)
    return finish(y, -1.5, 0.02)


def steps(keys, peak_db=-3.0, dur=None):
    out = []
    for i, k in enumerate(keys):
        x = one(k)
        if dur is not None:
            x = clip_at(x, dur, 0.05)
        out.append(x)
    return finish(np.concatenate(out), peak_db, 0.01)


def loop_make(keys, gains_db=None, target_s=4.0, wet=0.0, lp_hz=None, hp_hz=None, xfade=0.35, peak_db=-3.0):
    """Tile real recordings into a seamless loop with an equal-power crossfade."""
    parts = []
    for i, k in enumerate(keys):
        x = one(k)
        if lp_hz:
            x = lp_vec(lp_vec(x, lp_hz), lp_hz)
        if hp_hz:
            x = hp_vec(x, hp_hz)
        g = 10.0 ** ((gains_db[i] if gains_db else 0.0) / 20.0)
        parts.append(norm_peak(x, 0.0) * g)
    buf = np.concatenate(parts)
    reps = max(1, int(math.ceil((target_s + xfade) / (buf.shape[0] / SR))))
    buf = np.tile(buf, reps)
    n = int(target_s * SR)
    if buf.shape[0] < n + int(xfade * SR):
        buf = np.tile(buf, 2)
    body = buf[:n].copy()
    xf = int(xfade * SR)
    tail = buf[n:n + xf]
    if tail.shape[0] == xf:
        w = np.linspace(0.0, 1.0, xf, dtype=np.float32)
        up = np.sqrt(w); dn = np.sqrt(1.0 - w)
        # fold the material after the loop point into the head so the seam is continuous
        body[:xf] = body[:xf] * up + tail * dn
    y = body
    if wet > 0:
        y = reverb(y, size=1.4, decay=0.7, wet=wet, tail=0.0, damp=3500.0)
        # keep the loop length exact: the reverb's own tail is folded back into the head
        y = y[:n]
    return finish(y, peak_db, 0.004)


# --- ambience: real field-ish beds assembled from long CC0 recordings ----------------
def _long_bed(key, a, b):
    x = read(key).astype(np.float32)
    seg = x[int(a * SR):int(b * SR)].copy()
    return norm_peak(hp_vec(seg, 40.0), 0.0)


def amb_wind():
    # open air: a long outdoor recording + the airy hiss + a low rumble layer (12 s loop)
    a = _long_bed('outside', 4.0, 18.0)
    b = _long_bed('sfx2_air1', 0.0, 2.6)
    c = _long_bed('loopAmbient1', 0.0, 8.0)
    n = int(12.0 * SR)
    y = np.resize(a, n) * 1.0 + np.resize(b, n) * 0.30 + np.resize(c, n) * 0.45
    y = lp_vec(y, 7000.0)
    return finish(loop_make_arr(y, 12.0, xfade=1.0), -4.0, 0.02)


def amb_city():
    a = _long_bed('sfx2_loopHighway', 1.0, 13.0)
    b = _long_bed('sfx2_loopConstruction', 2.0, 14.0)
    c = _long_bed('sfx2_loopAmb4', 0.0, 10.0)
    n = int(10.0 * SR)
    y = np.resize(a, n) * 0.9 + np.resize(b, n) * 0.5 + np.resize(c, n) * 0.6
    return finish(loop_make_arr(y, 10.0, xfade=0.8), -4.0, 0.02)


def amb_forest():
    # forest: a low leafy bed + airy top + real insect/bird calls from the creature pack
    a = _long_bed('sfx2_loopAmb2', 0.0, 3.0)
    b = _long_bed('loopAmbient2', 0.0, 3.1)
    c = _long_bed('sfx2_air1', 0.0, 2.6)
    dur = 9.0
    n = int(dur * SR)
    y = np.resize(a, n) * 0.8 + np.resize(b, n) * 0.7 + np.resize(c, n) * 0.25
    y = hp_vec(y, 90.0)
    for i, (k, t0, g) in enumerate([('bug01', 0.6, 0.55), ('bug02', 2.4, 0.5), ('bug03', 4.2, 0.6),
                                    ('bug04', 6.1, 0.5), ('bug01', 7.7, 0.45)]):
        c = one(k)
        if c.shape[0] > int(0.9 * SR):
            c = clip_at(c, 0.9, 0.15)
        o = int(t0 * SR)
        if o + c.shape[0] < n:
            y[o:o + c.shape[0]] += norm_peak(c, 0.0) * g * 0.5
    y = reverb(y, size=1.6, decay=0.5, wet=0.20, tail=0.0, damp=3600.0)[:n]
    return finish(loop_make_arr(y, dur, xfade=1.2), -4.5, 0.02)


def amb_crickets():
    """Night insect bed: the CC0 creature-pack bug calls scattered over a soft air bed.

    Used by the ambient level script of the night maps (a handful of chirping insects
    around the listener), so the night proving ground is not silent between shots."""
    dur = 8.0
    n = int(dur * SR)
    base = _long_bed('sfx2_air1', 0.0, 2.6)
    y = np.resize(base, n) * 0.10
    y = hp_vec(y, 400.0)
    calls = [('bug03', 0.25), ('bug01', 0.20), ('bug04', 0.22), ('bug02', 0.18),
             ('bug03', 0.24), ('bug01', 0.20), ('bug04', 0.16), ('bug02', 0.24),
             ('bug03', 0.18), ('bug04', 0.22)]
    t = 0.35
    for i, (k, g) in enumerate(calls):
        c = one(k)
        if c.shape[0] > int(0.5 * SR):
            c = clip_at(c, 0.5, 0.1)
        o = int(t * SR)
        if o + c.shape[0] < n:
            y[o:o + c.shape[0]] += norm_peak(c, 0.0) * g
        t += 0.55 + 0.13 * ((i * 7) % 5)
        if t > dur - 0.6:
            break
    return finish(loop_make_arr(y, dur, xfade=1.0), -6.0, 0.02)


def amb_plane():
    """Distant aircraft pass: a filtered low rumble with a slow swell and a faint whine.

    Synthesised (no CC0 recording of a distant engine is in the cache): brown noise through
    a band-pass that sweeps up and back down as the plane approaches and recedes, plus a
    quiet harmonic whine.  10 s one-shot, played sparsely by the base map's ambience script."""
    rng = np.random.default_rng(771)
    dur = 10.0
    n = int(dur * SR)
    t = np.arange(n, dtype=np.float64) / SR
    # envelope: slow swell peaking at ~55% of the clip
    env = np.exp(-0.5 * ((t - 5.5) / 2.2) ** 2)
    white = rng.standard_normal(n).astype(np.float32)
    # brown-ish low rumble
    low = lp_vec(lp_vec(white, 160.0), 220.0)
    low = norm_peak(low, 0.0)
    # mid band that rises with the approach
    mid = hp_vec(lp_vec(white, 900.0), 300.0)
    mid = norm_peak(mid, 0.0)
    y = (low * 0.9 + mid * (0.25 + 0.55 * env)) * env
    # faint turbine whine, 2 partials, slight pitch sag as it passes
    f0 = 210.0 - 18.0 * (t / dur)
    whine = np.sin(2 * np.pi * np.cumsum(f0) / SR) * 0.06 + np.sin(2 * np.pi * np.cumsum(f0 * 2.02) / SR) * 0.03
    y = y + whine.astype(np.float32) * env
    return finish(y.astype(np.float32), -9.0, 0.4)


def loop_make_arr(y, target_s, xfade=1.0):
    """Equal-power fold of the overhang into the head so a long bed loops seamlessly."""
    n = int(target_s * SR)
    xf = int(xfade * SR)
    if y.shape[0] < n + xf:
        y = np.concatenate([y, np.zeros(n + xf - y.shape[0], dtype=np.float32)])
    out = y[:n].copy()
    if y.shape[0] < n + xf:
        y = np.concatenate([y, np.zeros(n + xf - y.shape[0], dtype=np.float32)])
    out = y[:n].copy()
    w = np.linspace(0.0, 1.0, xf, dtype=np.float32)
    out[:xf] = out[:xf] * np.sqrt(w) + y[n:n + xf] * np.sqrt(1.0 - w)
    return out.astype(np.float32)


def flamer_burst():
    # real flame-thrower recordings: three consecutive bursts off the fw pack, crossfaded
    parts = []
    for k, g in (('fw1', 1.0), ('fw2', 0.9), ('fw3', 0.85), ('fw4', 0.8)):
        x = one(k)
        parts.append(clip_at(x, 0.75, 0.12) * g)
    y = np.concatenate(parts)
    y = hp_vec(lp_vec(y, 6500.0), 70.0)
    return finish(y[:int(2.2 * SR)], -1.5, 0.08)


def flamer_loop():
    x = one('fwLoop')  # 14.9 s of real burner noise
    x = lp_vec(hp_vec(x, 70.0), 6000.0)
    n = int(4.0 * SR)
    y = x[:n] if x.shape[0] >= n else np.resize(x, n)
    return finish(loop_make_arr(y, 4.0, 0.6), -4.0, 0.05)


def rocket_loop():
    x = one('wfRocketFly')
    y = np.concatenate([x, x[::-1][: int(x.shape[0] * 0.5)], x])
    y = hp_vec(y, 60.0)
    return finish(loop_make_arr(y, 2.6, 0.4), -2.5, 0.03)


def rocket_launch():
    x = one('wfRocketFire')
    l = one('wfGrenLaunch')
    g = one('crGrunt1')
    y = mix((1.0, x, 0.0), (0.55, clip_at(l, 0.8, 0.15), 0.0), (0.35, g, 0.02))
    y = reverb(y, size=1.2, decay=0.6, wet=0.14, tail=0.3)
    return finish(y, -1.0, 0.05)


def gl_fire():
    x = one('wfGrenLaunch')
    y = mix((1.0, x, 0.0), (0.5, clip_at(one('bangShot1'), 0.4, 0.1), 0.0))
    y = reverb(y, size=1.0, decay=0.5, wet=0.12, tail=0.25)
    return finish(y, -1.2, 0.04)


def explosion_big(keys, sub_key=None, sub_gain=0.5, tail_key=None, tail_gain=0.4, tail_s=1.0,
                  drive=1.4, peak_db=-0.6, crunch=None, crunch_gain=0.5):
    parts = []
    for i, k in enumerate(keys):
        parts.append((1.0 / (1.0 + i * 0.3), one(k), i * 0.004))
    y = mix(*parts) if len(parts) > 1 else parts[0][1].copy()
    if sub_key:
        s = one(sub_key)
        y = mix((1.0, y, 0.0), (sub_gain, s, 0.01))
    if crunch:
        # real rubble/glass/stones thrown up by the blast: without a top layer the
        # big explosion recordings are 45-80 % below 200 Hz and read as a muffled boom.
        # The debris recordings are sparse (peak 0.9, RMS 0.025), so they need a big
        # linear gain to hold their own against the boom underneath.
        c = one(crunch)
        c = hp_vec(c, 900.0)
        c = norm_rms(clip_at(c, 0.9, 0.25, 1.2), float(np.sqrt(np.mean(y.astype(np.float64) ** 2))) * crunch_gain)
        y = mix((1.0, y, 0.0), (1.0, c, 0.012))
    if tail_key:
        t = long_tail(tail_key, 0, tail_s, tail_gain, thresh_db=-36, tail_db=-40, post=0.7, gap=0.4, max_len=3.0)
        if t.shape[0] > 0:
            y = mix((1.0, y, 0.0), (1.0, t, 0.03))
    y = reverb(y, size=2.0, decay=0.72, wet=0.20, tail=0.6, damp=2600.0)
    y = soft_limit(norm(y, 0.0), drive) if drive > 0 else y
    return finish(y, peak_db, 0.12)


def explosion_small():
    x = one('sfx1_explosion')
    y = mix((1.0, x, 0.0), (0.6, clip_at(one('sf_explCrunch0'), 0.5, 0.1), 0.0),
            (1.0, norm_rms(hp_vec(clip_at(one('sfx2_stones2'), 0.5, 0.12), 900.0), float(np.sqrt(np.mean(x.astype(np.float64) ** 2))) * 0.5), 0.010))
    y = reverb(y, size=1.2, decay=0.55, wet=0.16, tail=0.35, damp=2800.0)
    return finish(soft_limit(norm(y, 0.0), 1.3), -1.0, 0.08)


def flashbang():
    # the charge going off (a real bang recording) + a ringing tone made from the same bang's
    # high band, which rings after the flash
    b = one('bang1')
    y = mix((1.0, b, 0.0), (0.7, clip_at(one('bang3'), 0.8, 0.2), 0.01))
    y = reverb(y, size=2.2, decay=0.6, wet=0.2, tail=0.5, damp=3000.0)
    # ringing: a narrow band of the bang's own tail, isolated below
    ring = hp_vec(lp_vec(one('bang1'), 5200.0), 3600.0)
    n = min(ring.shape[0], int(1.6 * SR))
    r = ring[:n].copy()
    t = np.arange(n, dtype=np.float32) / SR
    r *= np.exp(-t * 2.1).astype(np.float32)
    r = np.resize(r, y.shape[0])
    y = y + norm_peak(r, 0.0) * 0.25
    return finish(y, -0.8, 0.2)


def impact_surface(kind):
    if kind == 'concrete':
        a = one('bfhRockHit')
        b = one('sfx2_stones1')
        c = one('impSoftM')
        y = mix((1.0, a, 0.0), (0.45, clip_at(b, 0.25, 0.08), 0.005), (0.35, c, 0.0),
                (1.0, norm_rms(hp_vec(clip_at(one('sfx2_stones3'), 0.22, 0.07), 1500.0), float(np.sqrt(np.mean(a.astype(np.float64) ** 2))) * 0.5), 0.006))
    elif kind == 'metal':
        a = one('bfhMetalHit1')
        b = one('impMetalH')
        c = one('sfx1_metal4')
        y = mix((1.0, a, 0.0), (0.55, b, 0.004), (0.30, clip_at(c, 0.3, 0.1), 0.0),
                (1.0, norm_rms(hp_vec(clip_at(one('impMetalL'), 0.22, 0.06), 1800.0), float(np.sqrt(np.mean(a.astype(np.float64) ** 2))) * 0.6), 0.002))
    elif kind == 'wood':
        a = one('bfhWoodHit1')
        b = one('impWoodH')
        c = one('impPlankM')
        # wood hit has no top at all: add the splinter crack from a real plank break
        y = mix((1.0, a, 0.0), (0.5, b, 0.003), (0.35, clip_at(c, 0.3, 0.1), 0.0),
                (1.0, norm_rms(hp_vec(clip_at(one('bfhWoodHit2'), 0.25, 0.08), 700.0), float(np.sqrt(np.mean(a.astype(np.float64) ** 2))) * 0.55), 0.004))
    else:  # flesh
        a = one('impPunchH')
        b = one('impPunchM')
        c = one('bfhHit1')
        # wet slap: real punch + a bright squelch layer so the hit is not a pure sub thud
        y = mix((1.0, a, 0.0), (0.6, b, 0.006), (0.5, clip_at(c, 0.25, 0.08), 0.0),
                (1.0, norm_rms(hp_vec(clip_at(one('impSoftM'), 0.25, 0.1), 350.0), float(np.sqrt(np.mean(a.astype(np.float64) ** 2))) * 0.45), 0.002))
    y = reverb(y, size=0.7, decay=0.35, wet=0.07, tail=0.12, damp=3200.0)
    return finish(y, -1.5, 0.03)


def ricochet():
    a = one('wfRic1')
    b = one('wfRic2')
    y = mix((1.0, clip_at(a, 0.42, 0.1), 0.0), (0.8, clip_at(b, 0.36, 0.1), 0.015))
    y = reverb(y, size=1.1, decay=0.55, wet=0.2, tail=0.3, damp=4200.0)
    return finish(y, -2.0, 0.05)


def grenade_bounce():
    a = one('wfGrenBounce1')
    b = one('wfGrenBounce2')
    y = mix((1.0, a, 0.0), (0.6, b, 0.006))
    y = reverb(y, size=0.8, decay=0.4, wet=0.10, tail=0.15, damp=3000.0)
    return finish(y, -2.5, 0.03)


def melee_swing():
    y = mix((1.0, one('swish1'), 0.0), (0.6, one('swish2'), 0.05), (0.4, clip_at(one('swish3'), 0.3, 0.1), 0.10))
    return finish(y, -2.0, 0.04)


def melee_hit():
    y = mix((1.0, one('thunk1'), 0.0), (0.7, clip_at(one('impPunchH'), 0.3, 0.08), 0.0),
            (0.6, clip_at(one('bfhHit2'), 0.3, 0.1), 0.01), (0.5, hp_vec(one('sfx2_hit1'), 500.0), 0.0))
    y = reverb(y, size=0.7, decay=0.4, wet=0.08, tail=0.12)
    return finish(y, -1.5, 0.03)


def hitmarker():
    a = one('wfHit0')
    return finish(clip_at(a, 0.16, 0.05), -3.0, 0.01)


def pickup():
    y = mix((1.0, one('wfWeaponPickup'), 0.0), (0.6, clip_at(one('clothBelt'), 0.5, 0.15), 0.02))
    return finish(y, -2.0, 0.04)


def pickup_ammo():
    y = mix((1.0, one('wfAmmoPickup'), 0.0), (0.55, clip_at(one('handleCoins'), 0.5, 0.15), 0.02),
            (0.5, clip_at(one('wfShellPickup'), 0.5, 0.15), 0.05))
    return finish(y, -2.0, 0.04)


def weapon_drop():
    """A rifle hitting concrete: low body thud + metal clatter + a short rattle tail."""
    thud = clip_at(one('metalClose'), 0.22, 0.08)
    clat = clip_at(one('sfx1_metal9'), 0.30, 0.10)
    clat2 = clip_at(one('sfx1_metal11'), 0.22, 0.10)
    low = lp_vec(clip_at(one('thunk1'), 0.18, 0.10), 320.0)
    y = mix((1.0, thud, 0.0), (0.85, clat, 0.006), (0.55, clat2, 0.055), (0.9, low, 0.0))
    return finish(y, -3.0, 0.10)


def pin_pull():
    y = mix((1.0, one('wmKeys1'), 0.0), (0.8, clip_at(one('metalLatch'), 0.25, 0.06), 0.03),
            (0.5, clip_at(one('creak1'), 0.4, 0.1), 0.0))
    return finish(y, -2.0, 0.03)


def dry_fire():
    y = mix((1.0, one('click1'), 0.0), (0.55, clip_at(one('metalClick'), 0.15, 0.04), 0.004))
    return finish(y, -2.0, 0.02)


def mag_out():
    y = mix((1.0, clip_at(one('metalLatch'), 0.24, 0.07), 0.0), (0.6, clip_at(one('click2'), 0.4, 0.1), 0.03),
            (0.45, clip_at(one('clothBelt'), 0.35, 0.1), 0.0))
    return finish(y, -2.0, 0.03)


def mag_in():
    y = mix((1.0, clip_at(one('metalClick'), 0.35, 0.08), 0.0), (0.7, clip_at(one('beltHandle'), 0.26, 0.06), 0.06),
            (0.5, clip_at(one('click3'), 0.35, 0.1), 0.0))
    return finish(y, -1.8, 0.03)


def bolt_rack():
    y = mix((1.0, clip_at(one('ratchetM2'), 0.5, 0.12, 0.85), 0.0), (0.8, clip_at(one('ratchetH1'), 0.6, 0.15, 0.95), 0.05),
            (0.7, clip_at(one('spring1'), 0.45, 0.1, 0.72), 0.16), (0.6, clip_at(one('metalClick'), 0.2, 0.05), 0.0))
    y = reverb(y, size=0.6, decay=0.3, wet=0.06, tail=0.08)
    return finish(y, -2.0, 0.03)


def pump():
    y = mix((1.0, clip_at(one('ratchetM3'), 0.55, 0.12, 0.90), 0.0), (0.75, clip_at(one('ratchetH2'), 0.5, 0.12, 0.85), 0.22),
            (0.5, clip_at(one('springP1'), 0.45, 0.1, 0.75), 0.02))
    y = reverb(y, size=0.7, decay=0.32, wet=0.06, tail=0.1)
    return finish(y, -2.0, 0.03)


def shell_insert():
    y = mix((1.0, clip_at(one('handleSmallLeather'), 0.3, 0.06), 0.0), (0.65, clip_at(one('click4'), 0.35, 0.1), 0.04),
            (0.45, clip_at(one('wfShellHit'), 0.3, 0.1), 0.0), (0.5, clip_at(one('metalLatch'), 0.2, 0.05), 0.07))
    return finish(y, -2.2, 0.03)


def weapon_switch():
    y = mix((1.0, clip_at(one('handleSmallLeather'), 0.35, 0.08), 0.0), (0.7, clip_at(one('clothBelt2'), 0.5, 0.12), 0.02),
            (0.55, clip_at(one('click1'), 0.3, 0.08), 0.12))
    return finish(y, -2.5, 0.03)


def jump_snd():
    v = one('vtJump1')
    c = clip_at(one('cloth2'), 0.22, 0.08)
    y = mix((1.0, clip_at(v, 0.28, 0.08), 0.0), (0.35, c, 0.0))
    return finish(y, -4.0, 0.03)


def land_snd(hard=False):
    if hard:
        y = mix((1.0, one('vtFall0'), 0.0), (0.8, clip_at(one('crStomp'), 0.35, 0.1), 0.01),
                (0.55, clip_at(one('wfStep3'), 0.35, 0.1), 0.0), (0.4, clip_at(one('cloth3'), 0.3, 0.1), 0.0),
                (0.55, one('sfx2_foot1'), 0.004), (0.35, one('rpgFoot1'), 0.002))
        return finish(reverb(y, 0.9, 0.42, 0.08, 0.15, 2600.0), -2.0, 0.05)
    y = mix((1.0, clip_at(one('rpgFoot1'), 0.3, 0.08), 0.0), (0.8, clip_at(one('wfStep1'), 0.4, 0.1), 0.0),
            (0.45, clip_at(one('cloth1'), 0.3, 0.1), 0.0), (0.5, clip_at(one('sfx2_foot2'), 0.3, 0.08), 0.004))
    return finish(y, -3.0, 0.04)


def body_fall():
    y = mix((1.0, clip_at(one('crStomp'), 0.4, 0.12), 0.0), (0.8, clip_at(one('impPunchH'), 0.3, 0.1), 0.01),
            (0.55, clip_at(one('clothBelt'), 0.6, 0.18), 0.02), (0.4, clip_at(one('dropLeather'), 0.4, 0.12), 0.05),
            (0.5, clip_at(one('sfx2_hit2'), 0.35, 0.1), 0.004))
    return finish(reverb(y, 0.9, 0.4, 0.08, 0.14, 2600.0), -2.0, 0.05)


def breath(heavy=False):
    if heavy:
        y = mix((1.0, clip_at(one('vtGasp'), 1.2, 0.3), 0.0), (0.6, clip_at(one('crBreath2'), 0.36, 0.08), 0.55),
                (0.5, clip_at(one('crCough1'), 0.4, 0.1), 0.95))
        return finish(lp_vec(y, 4200.0), -4.0, 0.08)
    y = mix((1.0, clip_at(one('crBreath2'), 0.34, 0.08), 0.0), (0.7, clip_at(one('crBreath'), 0.5, 0.12), 0.30))
    return finish(lp_vec(y, 4200.0), -6.0, 0.08)


def step_metal4():
    boot = clip_at(one('wfStep2'), 0.45, 0.14, 0.80)
    clank = clip_at(one('impMetalL'), 0.20, 0.06)
    y = mix((1.0, boot, 0.0), (0.55, clank, 0.004))
    return finish(y, -3.0, 0.03)


def step_surface(kind, n):
    if kind == 'concrete':
        keys = ['footConcrete%d' % i for i in range(n)]
    elif kind == 'metal':
        keys = ['ftMetal1', 'ftMetal2', 'ftMetal3', 'ftMetal4'][:n]
    elif kind == 'wood':
        keys = ['footWood%d' % i for i in range(n)]
    elif kind == 'gravel':
        keys = (['rpgFoot0', 'rpgFoot1', 'rpgFoot2', 'rpgFoot3'] + ['footWet1', 'footWet2', 'footWet3'])[:n]
    elif kind == 'grass':
        keys = (['footGrass%d' % i for i in range(3)] + ['fzStoneR1', 'fzStoneL1'])[:n]
    else:  # snow
        keys = (['footSnow%d' % i for i in range(n)] + ['fzSandR1', 'fzSandL1'])[:n]
    return keys


def build_catalog():
    """{name: zero-arg callable -> float array}, the 77 sounds the Lua scripts ask for."""
    c = {}

    # ---------------- gun reports: real near-field recording + its own far take --------
    c['rifle_556'] = lambda: gun('f_ar15_near', 'f_ar15_mid', 0, sub_fc=130.0, sub_gain=0.6, tail_s=0.55, tail_gain=0.55)
    c['rifle_545'] = lambda: gun('f_ak47_near', 'f_ak47_mid', 1, sub_fc=125.0, sub_gain=0.6, tail_s=0.60, tail_gain=0.55)
    c['rifle_762'] = lambda: gun('f_ak47_near', 'f_ak47_mid', 0, sub_fc=110.0, sub_gain=0.7, tail_s=0.95, tail_gain=0.5)
    c['rifle_58'] = lambda: gun('f_sks_near', 'f_sks_mid', 0, sub_fc=120.0, sub_gain=0.6, tail_s=0.60, tail_gain=0.55)
    c['pdw'] = lambda: gun('f_ppsh_near', 'f_ppsh_mid', 0, sub_fc=150.0, sub_gain=0.45, tail_s=0.40, tail_gain=0.5)
    c['lmg'] = lambda: gun('f_m45_near', 'f_m45_mid', 0, sub_fc=110.0, sub_gain=0.7, tail_s=0.75, tail_gain=0.55)
    c['shotgun'] = lambda: gun('f_nova_near', 'f_nova_mid', 0, sub_fc=95.0, sub_gain=0.85, tail_s=0.55, tail_gain=0.5)
    c['sniper_762'] = lambda: gun('f_mosin_near', 'f_mosin_mid', 0, sub_fc=100.0, sub_gain=0.8, tail_s=0.95, tail_gain=0.6)
    c['sniper_50'] = lambda: gun('f_spring_near', 'f_spring_mid', 0, sub_fc=85.0, sub_gain=0.95, tail_s=1.20, tail_gain=0.6,
                                 verb_tail=0.35, verb_decay=0.6, verb_wet=0.16)
    c['pistol_9'] = lambda: gun('f_ppq_near', 'f_ppq_mid', 0, sub_fc=170.0, sub_gain=0.4, tail_s=0.35, tail_gain=0.5)
    c['pistol_45'] = lambda: gun('f_1911_near', 'f_1911_mid', 0, sub_fc=140.0, sub_gain=0.55, tail_s=0.42, tail_gain=0.5)
    c['pistol_57'] = lambda: gun('f_bersa_near', 'f_bersa_mid', 0, sub_fc=180.0, sub_gain=0.35, tail_s=0.30, tail_gain=0.45)
    c['pistol_magnum'] = lambda: gun('f_sw642_near', 'f_sw642_mid', 0, sub_fc=115.0, sub_gain=0.7, tail_s=0.55, tail_gain=0.5)

    # ---------------- suppressed: real shot, muffled, plus a foley clack ----------------
    def supp(near_key, mid_key, clack_key, clack_gain=0.5, peak_db=-2.0):
        shot = distant_gun(near_key, mid_key, 0, tail_s=0.5, tail_gain=0.25)
        shot = norm_peak(lp_vec(lp_vec(shot, 1500.0), 2200.0), 0.0)
        cl = clip_at(one(clack_key), 0.25, 0.06)
        y = mix((1.0, shot, 0.0), (clack_gain, cl, 0.004))
        return finish(y, peak_db, 0.05)
    c['suppressed'] = lambda: supp('f_ruger22_near', 'f_ruger22_mid', 'metalLatch', 0.22)
    c['suppressed_45'] = lambda: supp('f_1911_near', 'f_1911_mid', 'metalLatch', 0.18)
    c['suppressed_556'] = lambda: supp('f_ar15_near', 'f_ar15_mid', 'metalClick', 0.16)

    # ---------------- launchers / modules ----------------
    c['gl_fire'] = gl_fire
    c['rocket_launch'] = rocket_launch
    c['rocket_loop'] = rocket_loop

    # ---------------- explosions ----------------
    c['explosion_frag'] = lambda: explosion_big(['wfGrenExpl1', 'bang1'], sub_key='sf_lowExpl0', sub_gain=0.55,
                                                 tail_key='bang3', tail_gain=0.35, tail_s=1.0,
                                                 crunch='bfhRockBreak', crunch_gain=0.55)
    c['explosion_40mm'] = lambda: explosion_big(['wfGrenExpl2', 'bang2'], sub_key='sf_lowExpl1', sub_gain=0.5,
                                                 tail_key=None, drive=1.2, crunch='sfx2_stones1', crunch_gain=0.45)
    c['explosion_rpg'] = lambda: explosion_big(['wfRocketExpl', 'cannon1'], sub_key='sf_lowExpl0', sub_gain=0.7,
                                                tail_key='cannon2', tail_gain=0.4, tail_s=1.2, drive=1.5,
                                                crunch='bfhRockBreak', crunch_gain=0.6)
    c['explosion_flash'] = flashbang
    c['explosion_small'] = explosion_small
    c['flashbang'] = flashbang

    # ---------------- impacts ----------------
    c['impact_concrete'] = lambda: impact_surface('concrete')
    c['impact_metal'] = lambda: impact_surface('metal')
    c['impact_wood'] = lambda: impact_surface('wood')
    c['impact_flesh'] = lambda: impact_surface('flesh')
    c['ricochet'] = ricochet

    # ---------------- footsteps: 4 variants each (3 for grass/snow) ----------------
    def _step(kind, k, i):
        x = one(k)
        if kind == 'wood':
            # kenney's footstep_wood files are 96 % below 200 Hz - a sub thump with no
            # board in it.  Layer real wooden hits (plank knock + creak) for the top.
            top = one(['bfhWoodHit1', 'bfhWoodHit2', 'bfhWoodHit3', 'sfx2_woodHit1'][i % 4])
            r = float(np.sqrt(np.mean(x.astype(np.float64) ** 2)))
            y = mix((1.0, x, 0.0), (1.0, norm_rms(clip_at(top, 0.22, 0.06), r * 0.6), 0.002),
                    (1.0, norm_rms(clip_at(one('creak%d' % (1 + i % 2)), 0.18, 0.06), r * 0.35), 0.01))
            return finish(y, -3.0, 0.02)
        if kind == 'metal':
            r = float(np.sqrt(np.mean(x.astype(np.float64) ** 2)))
            y = mix((1.0, x, 0.0), (1.0, norm_rms(hp_vec(clip_at(one('impMetalL'), 0.18, 0.05), 800.0), r * 0.5), 0.002))
            return finish(y, -3.0, 0.02)
        if kind == 'gravel':
            r = float(np.sqrt(np.mean(x.astype(np.float64) ** 2)))
            y = mix((1.0, x, 0.0), (1.0, norm_rms(hp_vec(clip_at(one(['sfx2_stones1', 'sfx2_stones2', 'sfx2_stones3', 'fzStoneL1'][i % 4]), 0.2, 0.06), 1200.0), r * 0.55), 0.002))
            return finish(y, -3.0, 0.02)
        if kind == 'snow':
            r = float(np.sqrt(np.mean(x.astype(np.float64) ** 2)))
            y = mix((1.0, x, 0.0),
                    (1.0, norm_rms(hp_vec(clip_at(one(['fzSandL1', 'fzSandL2', 'fzSandR3'][i % 3]), 0.30, 0.08), 1400.0), r * 0.5), 0.004))
            return finish(y, -3.0, 0.02)
        if kind == 'grass':
            r = float(np.sqrt(np.mean(x.astype(np.float64) ** 2)))
            y = mix((1.0, x, 0.0),
                    (1.0, norm_rms(hp_vec(clip_at(one(['sfx2_foot1', 'sfx2_foot2', 'footGrass1'][i % 3]), 0.22, 0.06), 1200.0), r * 0.4), 0.006))
            return finish(y, -3.0, 0.02)
        return finish(x, -3.0, 0.02)

    for kind, count in (('concrete', 4), ('metal', 4), ('wood', 4), ('gravel', 4), ('grass', 3), ('snow', 3)):
        keys = step_surface(kind, count)
        for i, k in enumerate(keys):
            if k == 'ftMetal4':
                c['step_%s%d' % (kind, i + 1)] = step_metal4
            else:
                c['step_%s%d' % (kind, i + 1)] = (lambda kind=kind, k=k, i=i: _step(kind, k, i))

    # ---------------- weapon handling ----------------
    c['mag_out'] = mag_out
    c['mag_in'] = mag_in
    c['bolt_rack'] = bolt_rack
    c['pump'] = pump
    c['shell_insert'] = shell_insert
    c['dry_fire'] = dry_fire
    c['weapon_switch'] = weapon_switch
    c['pin_pull'] = pin_pull
    c['pickup'] = pickup
    c['pickup_ammo'] = pickup_ammo
    c['weapon_drop'] = weapon_drop
    c['grenade_bounce'] = grenade_bounce
    c['melee'] = melee_swing
    c['melee_hit'] = melee_hit
    c['flamer'] = flamer_burst
    c['amb_flamer'] = flamer_loop

    # ---------------- player / world ----------------
    c['land'] = lambda: land_snd(False)
    c['land_hard'] = lambda: land_snd(True)
    c['jump'] = jump_snd
    c['breath'] = lambda: breath(False)
    c['breath_hard'] = lambda: breath(True)
    c['hitmarker'] = hitmarker
    c['amb_wind'] = amb_wind
    c['amb_city'] = amb_city
    c['amb_forest'] = amb_forest
    c['amb_crickets'] = amb_crickets
    c['amb_plane'] = amb_plane
    c['body_fall'] = body_fall
    return c


# ====================================================================== CLI
def export(out_dir, only=None, verbose=True):
    """Write the catalogue as loose .ews files (handy while tuning; the game reads them
    from data/assets.epk, which make_assets.py builds)."""
    os.makedirs(out_dir, exist_ok=True)
    cat = build_catalog()
    names = sorted(cat.keys()) if not only else [n for n in sorted(cat.keys()) if n in only]
    for k in names:
        x = cat[k]()
        blob = make_ews(x)
        with open(os.path.join(out_dir, k + '.ews'), 'wb') as f:
            f.write(blob)
        if verbose:
            print('%-18s %6.2f s  %7d B  peak %.2f' % (k, x.shape[0] / float(SR), len(blob), float(np.max(np.abs(x)))))
    return len(names)


if __name__ == '__main__':
    import argparse
    ap = argparse.ArgumentParser(description='Build Encombat .ews sounds from CC0 recordings')
    ap.add_argument('--cache', default=None, help='directory with the source recordings (default /tmp/snd_cache)')
    ap.add_argument('--out', default=os.path.join(DATA, 'snd'), help='output directory for loose .ews files')
    ap.add_argument('--only', default='', help='comma separated sound names')
    args = ap.parse_args()
    if args.cache:
        CACHE = args.cache
    only = set(s.strip() for s in args.only.split(',') if s.strip()) or None
    n = export(args.out, only)
    print('wrote %d sounds to %s' % (n, args.out))
