#!/bin/bash
# Compiles the whole engine for Windows on Linux, with the compiler the launcher downloads (llvm-mingw 20260908), and says every error.
# To be run before each release: the Linux build takes headers from another C++ library, so a missing #include does not show there
# (v0.10.65 and v0.10.66 did not build on Windows for one).
#   bash tools/check_windows.sh [WORK FOLDER] [GENERATED FOLDER: with it ps2run.exe is built and linked too, about 25 minutes]
set -e
here=$(cd "$(dirname "$0")/.." && pwd); work=${1:-/tmp/rd-check-windows}; generated=$2
mkdir -p "$work/src"
(cd "$here/engine/ps2-native-recomp" && tar cf - --exclude=./build --exclude=./games --exclude=./generated --exclude=./tools/portable .) | tar xf - -C "$work/src"
cd "$work/src"; sh scripts/fetch_win_cross.sh > "$work/fetch.log" 2>&1 || { tail -5 "$work/fetch.log"; exit 1; }
t=$PWD/third_party
units=$generated
if [ -z "$units" ]; then units=$work/none; mkdir -p "$units"; [ -f "$units/none.cpp" ] || echo "// nothing" > "$units/none.cpp"; fi
cmake -S . -B "$work/build" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/mingw-cross.cmake" -DPS2_MINGW_ROOT="$t/llvm-mingw" -DCMAKE_BUILD_TYPE=Release \
  "-DCMAKE_CXX_FLAGS=-mavx2 -ffp-contract=off" "-DCMAKE_CXX_FLAGS_RELEASE=-O0 -DNDEBUG" -DPS2_GENERATED="$units" -DPS2_WGPU_DIR="$t/wgpu-native-win" \
  -DCMAKE_PREFIX_PATH="$t/sdl2" > "$work/cmake.log" 2>&1 || { tail -20 "$work/cmake.log"; exit 1; }
if [ -n "$generated" ]; then targets=ps2run; else targets="ps2runtime $(ninja -C "$work/build" -t targets all | grep -E '^CMakeFiles/ps2run\.dir.*obj:' | cut -d: -f1 | tr '\n' ' ')"; fi
if ninja -C "$work/build" -k 0 $targets > "$work/ninja.log" 2>&1; then echo "Windows: everything compiles ($(grep -c Building "$work/ninja.log") files)"
else grep -aE -A4 '^FAILED:|error:' "$work/ninja.log" | cut -c1-300; echo "Windows: DOES NOT BUILD (log: $work/ninja.log)"; exit 1; fi
