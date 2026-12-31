#!/usr/bin/env python3
"""Package the Windows x64 build into dist/encombat-win64.zip."""
import os, sys, zipfile
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
out_dir = os.path.join(root, 'dist')
os.makedirs(out_dir, exist_ok=True)
out = os.path.join(out_dir, 'encombat-win64.zip')
build = os.path.join(root, 'build-win64')
with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
    def add(path, arc):
        zf.write(path, arc)
    add(os.path.join(build, 'encombat.exe'), 'encombat-win64/encombat.exe')
    add(os.path.join(build, 'encombat_server.exe'), 'encombat-win64/encombat_server.exe')
    for base in ['assets.epk', 'CREDITS_sounds.txt', 'art', 'fonts', 'maps', 'scripts', 'music']:
        p = os.path.join(root, 'data', base)
        if os.path.isfile(p):
            add(p, 'encombat-win64/data/' + base)
        elif os.path.isdir(p):
            for dirpath, _, files in os.walk(p):
                for f in sorted(files):
                    full = os.path.join(dirpath, f)
                    rel = os.path.relpath(full, os.path.join(root, 'data')).replace(os.sep, '/')
                    add(full, 'encombat-win64/data/' + rel)
    zf.writestr('encombat-win64/README.txt', '''ENCOMBAT // 2082 - Windows x64 build (software renderer + GDI)
================================================================
encombat.exe        - game client (double-click to run)
encombat_server.exe - dedicated server (UDP 27015, console on stdin)

Usage:
  encombat.exe                     start in menu
  encombat.exe --gl                hardware OpenGL 3.3 renderer (default; falls back to
                                   the CPU renderer automatically if the driver cannot do 3.3)
  encombat.exe --software          force the CPU renderer (much slower, for old PCs/VMs)
  encombat.exe --data <dir>        data directory (default "data")
  encombat.exe --exec "map city_block"  run console command at start
  encombat.exe --windowed | --fullscreen | --borderless
  encombat.exe --width 1600 --height 900

Keys:
  W A S D move   Space jump   Shift sprint   C crouch   Z prone
  Mouse look / fire   RMB aim   R reload   E melee
  G frag   Q flashbang   F pickup / scavenge   N night vision (night maps)
  1 / 2 switch weapon   ~ console   F1 test maps   F3 FPS   Esc menu
  Console: `noclip` = free flight (W/S along view, Space up, Ctrl down, Shift faster)

Mouse: raw relative input (no Windows pointer acceleration). Sensitivity can be
tuned in data/config.ini:
  [input]
  sensitivity = 1.0        (0.1 .. 5.0)

Renderer notes: by default the game uses the hardware OpenGL 3.3 renderer. If the
driver cannot start it (no GL 3.3, GDI Generic fallback, shader failure) the game
automatically restarts the session on the built-in CPU rasteriser (GDI presentation)
and logs the reason to data/encombat.log. Use --software to force the CPU path, or
--gl to require the hardware path. data/config.ini [video] renderer = auto|gl|software.
''')
    # Windowless launchers: `start ""` detaches the GUI process, so no console window
    # is left hovering behind the game (the old run.bat kept a black cmd box open).
    zf.writestr('encombat-win64/run.bat', '@echo off\r\ncd /d "%~dp0"\r\nstart "" "encombat.exe" --data data %*\r\n')
    zf.writestr('encombat-win64/server.bat', '@echo off\r\ncd /d "%~dp0"\r\nencombat_server.exe --data data %*\r\n')
print('wrote', out, os.path.getsize(out), 'bytes')
