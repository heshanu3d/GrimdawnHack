#!/usr/bin/env bash
# Build gda — 32-bit AND/OR 64-bit GDAssistant reimplementation DLL.
# Usage: bash build.sh [x86|x64|all]     (default: all)
# Output: gda_x86.dll / gda_x64.dll next to this script.
set -e
MINGW="/d/SDK/llvm-mingw/llvm-mingw-20260616-ucrt-x86_64"
DIR="$(dirname "$0")"
SRC="$DIR/src"
MH="$DIR/third_party/minhook"
ARCH="${1:-all}"

build_one() {
  local triplet="$1" out="$2"
  "$MINGW/bin/${triplet}-gcc.exe" -shared -O2 -Wall \
    -I"$SRC" -I"$MH/include" -I"$MH/src" \
    "$SRC/dllmain.c" \
    "$MH/src/buffer.c" \
    "$MH/src/hook.c" \
    "$MH/src/trampoline.c" \
    "$MH/src/hde/hde32.c" \
    "$MH/src/hde/hde64.c" \
    -o "$out" \
    -static -lkernel32 -luser32 -lgdi32 -lcomctl32 \
    -Wl,--kill-at \
    -Wl,-subsystem,windows
  echo "built: $out"
  "$MINGW/bin/llvm-objdump.exe" -p "$out" 2>/dev/null | grep -i "machine" | head -1 || true
}

case "$ARCH" in
  x86) build_one i686-w64-mingw32   "$DIR/gda_x86.dll" ;;
  x64) build_one x86_64-w64-mingw32 "$DIR/gda_x64.dll" ;;
  all) build_one i686-w64-mingw32   "$DIR/gda_x86.dll"
       build_one x86_64-w64-mingw32 "$DIR/gda_x64.dll" ;;
  *) echo "usage: bash build.sh [x86|x64|all]"; exit 1 ;;
esac
