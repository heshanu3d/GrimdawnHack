#!/usr/bin/env bash
# Build gda — shared business core + three UI flavors, x86 and x64.
#
#   gda.imgui.x86/x64.dll    everything in-game (Dear ImGui HUD + panel)
#   gda.winform.x86/x64.dll  external WinForms panel + in-game ImGui HUD
#   gda.wpf.x86/x64.dll      external WPF panel + in-game ImGui HUD
#   gda.winform.ui.dll       AnyCPU managed panel (csc.exe from the framework)
#   gda.wpf.ui.dll           AnyCPU managed panel (csc.exe + WPF references)
#   gd_injector-x86/x64.exe
#
# Usage: bash build.sh [x86|x64|all|imgui|winform|wpf|managed|injector]
set -euo pipefail

MINGW="${MINGW:-/d/SDK/llvm-mingw/llvm-mingw-20260616-ucrt-x86_64}"
DIR="$(cd "$(dirname "$0")" && pwd)"
SRC="$DIR/src"
MH="$DIR/third_party/minhook"
IMGUI="$DIR/third_party/imgui"
WHAT="${1:-all}"

CC_X86="$MINGW/bin/i686-w64-mingw32-gcc.exe"
CC_X64="$MINGW/bin/x86_64-w64-mingw32-gcc.exe"
CXX_X86="$MINGW/bin/i686-w64-mingw32-g++.exe"
CXX_X64="$MINGW/bin/x86_64-w64-mingw32-g++.exe"
CSC="C:/Windows/Microsoft.NET/Framework64/v4.0.30319/csc.exe"
NETDIR="C:/Windows/Microsoft.NET/Framework64/v4.0.30319"
WPFDIR="$NETDIR/WPF"

MH_C="third_party/minhook/src/buffer.c third_party/minhook/src/hook.c third_party/minhook/src/trampoline.c"
IMGUI_CXX="third_party/imgui/imgui.cpp third_party/imgui/imgui_draw.cpp third_party/imgui/imgui_tables.cpp third_party/imgui/imgui_widgets.cpp third_party/imgui/backends/imgui_impl_win32.cpp third_party/imgui/backends/imgui_impl_dx9.cpp third_party/imgui/backends/imgui_impl_dx11.cpp"

cd "$DIR"

# ---- common C objects: core (+ flavor glue) + MinHook, C compiler always ----
compile_c_objects() {   # $1=arch  $2=objdir  $3...=extra C sources
  local arch="$1" objdir="$2"; shift 2
  local cc hde
  if [ "$arch" = x86 ]; then cc="$CC_X86"; hde=hde32; else cc="$CC_X64"; hde=hde64; fi
  mkdir -p "$objdir"
  local cobjs=()
  for f in "$SRC/gda_core.c" "$@" $MH_C "$MH/src/hde/$hde.c"; do
    local o="$objdir/c_$(basename "${f%.*}").o"
    "$cc" -c -O2 -Wall -I"$SRC" -I"$MH/include" -I"$MH/src" "$f" -o "$o"
    cobjs+=("$o")
  done
  echo "${cobjs[@]}"
}

build_imgui() { # $1 = arch
  local arch="$1" cxx out objdir
  if [ "$arch" = x86 ]; then cxx="$CXX_X86"; out="$DIR/gda.imgui.x86.dll"; objdir="$DIR/.build/imgui-x86"
  else cxx="$CXX_X64"; out="$DIR/gda.imgui.x64.dll"; objdir="$DIR/.build/imgui-x64"; fi
  local cobjs
  cobjs="$(compile_c_objects "$arch" "$objdir" "$SRC/gda_ui_imgui_app.c")"
  "$cxx" -shared -O2 -Wall -std=c++17 -Wno-unknown-pragmas \
    -I"$SRC" -I"$MH/include" -I"$IMGUI" \
    "$SRC/gda_ui_imgui.cpp" "$SRC/gda_imgui_overlay.cpp" \
    $IMGUI_CXX $cobjs \
    -o "$out" \
    -static -lkernel32 -luser32 -lgdi32 -limm32 -ldwmapi -lole32 -luuid \
    -ld3d9 -ld3d11 -ldxgi -ld3dcompiler -lcomctl32 \
    -Wl,--kill-at -Wl,-subsystem,windows
  echo "built: $out"
}

build_managed() {  # $1 = flavor (winform|wpf), $2 = arch
  local flavor="$1" arch="$2" cxx cc out objdir ui_dll hde
  if [ "$arch" = x86 ]; then cxx="$CXX_X86"; cc="$CC_X86"; hde=hde32
  else cxx="$CXX_X64"; cc="$CC_X64"; hde=hde64; fi
  out="$DIR/gda.$flavor.$arch.dll"
  objdir="$DIR/.build/$flavor-$arch"
  ui_dll="gda.$flavor.ui.dll"
  # core + MinHook objects (C compiler), then the managed glue compiled once
  # with the flavor's assembly name baked in
  mkdir -p "$objdir"
  local cobjs=()
  for f in "$SRC/gda_core.c" "$SRC/gda_clr_host.c" $MH_C "$MH/src/hde/$hde.c"; do
    local o="$objdir/c_$(basename "${f%.*}").o"
    "$cc" -c -O2 -Wall -I"$SRC" -I"$MH/include" -I"$MH/src" "$f" -o "$o"
    cobjs+=("$o")
  done
  "$cc" -c -O2 -Wall -I"$SRC" -DGDA_MANAGED_UI="\"$ui_dll\"" \
    "$SRC/gda_ui_managed.c" -o "$objdir/c_gda_ui_managed.o"
  cobjs+=("$objdir/c_gda_ui_managed.o")
  "$cxx" -shared -O2 -Wall -std=c++17 -Wno-unknown-pragmas \
    -I"$SRC" -I"$MH/include" -I"$IMGUI" \
    "$SRC/gda_ui_imgui.cpp" "$SRC/gda_imgui_overlay.cpp" \
    $IMGUI_CXX "${cobjs[@]}" \
    -o "$out" \
    -static -lkernel32 -luser32 -lgdi32 -limm32 -ldwmapi -lole32 -luuid \
    -ld3d9 -ld3d11 -ldxgi -ld3dcompiler -lcomctl32 \
    -Wl,--kill-at -Wl,-subsystem,windows
  echo "built: $out (UI: $ui_dll)"
}

build_managed_ui() {   # compile the C# panels with the system csc.exe
  [ -x "$CSC" ] || { echo "error: csc.exe not found at $CSC" >&2; exit 1; }
  "$CSC" -nologo -target:library -optimize+ -warn:0 \
    -out:"gda.winform.ui.dll" \
    -r:"$NETDIR/System.dll" -r:"$NETDIR/System.Drawing.dll" \
    -r:"$NETDIR/System.Windows.Forms.dll" \
    "src\gda_winform_ui.cs"
  echo "built: $DIR/gda.winform.ui.dll"
  "$CSC" -nologo -target:library -optimize+ -warn:0 \
    -out:"gda.wpf.ui.dll" \
    -r:"$NETDIR/System.dll" \
    -r:"$WPFDIR/WindowsBase.dll" -r:"$WPFDIR/PresentationCore.dll" \
    -r:"$WPFDIR/PresentationFramework.dll" -r:"$NETDIR/System.Xaml.dll" \
    "src\gda_wpf_ui.cs"
  echo "built: $DIR/gda.wpf.ui.dll"
}

build_injector() {  # $1 = arch
  local arch="$1" cxx out
  if [ "$arch" = x86 ]; then cxx="$CXX_X86"; out="$DIR/gd_injector-x86.exe"
  else cxx="$CXX_X64"; out="$DIR/gd_injector-x64.exe"; fi
  "$cxx" -O2 -Wall -std=c++17 -I"$SRC" "$SRC/gd_injector.cpp" -o "$out" \
    -static -municode -lkernel32
  echo "built: $out"
}

case "$WHAT" in
  x86)      build_imgui x86; build_managed winform x86; build_managed wpf x86
            build_injector x86 ;;
  x64)      build_imgui x64; build_managed winform x64; build_managed wpf x64
            build_injector x64 ;;
  imgui)    build_imgui x86; build_imgui x64 ;;
  winform)  build_managed_ui; build_managed winform x86; build_managed winform x64 ;;
  wpf)      build_managed_ui; build_managed wpf x86; build_managed wpf x64 ;;
  managed)  build_managed_ui
            build_managed winform x86; build_managed winform x64
            build_managed wpf x86; build_managed wpf x64 ;;
  injector) build_injector x86; build_injector x64 ;;
  all)      build_imgui x86; build_imgui x64
            build_managed_ui
            build_managed winform x86; build_managed winform x64
            build_managed wpf x86; build_managed wpf x64
            build_injector x86; build_injector x64 ;;
  *) echo "usage: bash build.sh [x86|x64|all|imgui|winform|wpf|managed|injector]"; exit 1 ;;
esac
