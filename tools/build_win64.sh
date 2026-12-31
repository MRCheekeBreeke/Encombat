#!/usr/bin/env bash
# Cross-compile Encombat for Windows x64 (mingw-w64 target) using zig cc/c++.
# Requires: zig available as $ZIG or in PATH.
# Usage: ZIG=/path/to/zig bash tools/build_win64.sh
set -euo pipefail
ZIG="${ZIG:-zig}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/build-win64"
mkdir -p "$OUT"

CFLAGS="-O2 -I$ROOT/third_party -I$ROOT/third_party/lua -I$ROOT/src"
CXXFLAGS="-std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -I$ROOT/third_party -I$ROOT/third_party/lua -I$ROOT/src"
TARGET="x86_64-windows-gnu"

echo "== C libs =="
for f in miniz.c miniz_tdef.c miniz_tinfl.c; do
  "$ZIG" cc -target $TARGET $CFLAGS -c "$ROOT/third_party/$f" -o "$OUT/${f%.c}.o"
done
echo "== Lua =="
"$ZIG" c++ -target $TARGET $CXXFLAGS -DLUA_LIB -c "$ROOT/third_party/lua/onelua.cpp" -o "$OUT/onelua.o"
echo "== GL loader (wglGetProcAddress) =="
"$ZIG" c++ -target $TARGET $CXXFLAGS -c "$ROOT/third_party/gl_api.cpp" -o "$OUT/gl_api.o"
echo "== Core =="
for f in "$ROOT"/src/core/*.cpp; do
  b=$(basename "$f" .cpp)
  "$ZIG" c++ -target $TARGET $CXXFLAGS -c "$f" -o "$OUT/$b.o"
done
for f in main.cpp app_main.cpp server_main.cpp; do
  "$ZIG" c++ -target $TARGET $CXXFLAGS -c "$ROOT/src/$f" -o "$OUT/${f%.cpp}.o"
done
echo "== Windows resources (icon + version info) =="
if [ -f "$ROOT/data/art/encombat.ico" ]; then
  ( cd "$ROOT/tools" && "$ZIG" rc encombat.rc "$OUT/encombat.res" ) || echo "warning: zig rc failed; building without icon resource"
fi
RES_OBJ=""
[ -f "$OUT/encombat.res" ] && RES_OBJ="$OUT/encombat.res"
echo "== Link =="
"$ZIG" c++ -target $TARGET -O2 -mwindows -Wl,--subsystem,windows $(ls "$OUT"/*.o | grep -v server_main) $RES_OBJ \
  -o "$OUT/encombat.exe" -luser32 -lgdi32 -lopengl32 -lws2_32 -lshell32 -lwinmm
"$ZIG" c++ -target $TARGET -O2 $(ls "$OUT"/*.o | grep -v app_main) \
  -o "$OUT/encombat_server.exe" -luser32 -lgdi32 -lopengl32 -lws2_32 -lshell32 -lwinmm
ls -la "$OUT/encombat.exe" "$OUT/encombat_server.exe"
