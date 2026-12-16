#!/usr/bin/env bash
# build.sh — one-line build for the NES emulator.
#
#   ./build.sh            build ./nes (windowed) and ./nes-headless
#   ./build.sh --tests    also generate + run the test ROM suite
#
# The windowed frontend needs the GLFW *runtime* library (no dev headers
# required — it is loaded at runtime). If pkg-config finds the GLFW dev
# package, the binary is linked against it directly instead, which is the
# cleanest setup for Linux packagers.
set -e
cd "$(dirname "$0")"

CXX=${CXX:-g++}
CXXFLAGS="-std=c++17 -O2 -Wall -Wextra -Isrc"

CORE_SRC="src/nes_cart.cpp src/nes_cpu.cpp src/nes_ppu.cpp src/nes_apu.cpp
          src/nes_bus.cpp src/nes_cheat.cpp src/nes_core.cpp"

echo "building core objects..."
mkdir -p obj
for f in $CORE_SRC; do
    o="obj/$(basename "$f" .cpp).o"
    $CXX $CXXFLAGS -c "$f" -o "$o" &
done
wait

echo "building nes-headless..."
$CXX $CXXFLAGS -c src/nes_headless.cpp -o obj/nes_headless.o
$CXX obj/nes_cart.o obj/nes_cpu.o obj/nes_ppu.o obj/nes_apu.o obj/nes_bus.o \
     obj/nes_cheat.o obj/nes_core.o obj/nes_headless.o -o nes-headless

echo "building nes (windowed frontend)..."
if command -v pkg-config > /dev/null && pkg-config --exists glfw3; then
    echo "  -> GLFW dev package found: linking directly"
    $CXX $CXXFLAGS -DNES_HAVE_GLFW $(pkg-config --cflags glfw3) \
        -c src/nes_frontend.cpp -o obj/nes_frontend.o
    $CXX obj/nes_frontend.o obj/nes_cart.o obj/nes_cpu.o obj/nes_ppu.o \
         obj/nes_apu.o obj/nes_bus.o obj/nes_cheat.o obj/nes_core.o \
         $(pkg-config --libs glfw3) -o nes
else
    echo "  -> no GLFW dev package: using runtime dlopen (libglfw.so.3 etc.)"
    $CXX $CXXFLAGS -c src/nes_frontend.cpp -o obj/nes_frontend.o
    $CXX obj/nes_frontend.o obj/nes_cart.o obj/nes_cpu.o obj/nes_ppu.o \
         obj/nes_apu.o obj/nes_bus.o obj/nes_cheat.o obj/nes_core.o -o nes
fi

echo "done: ./nes (windowed) and ./nes-headless"

if [ "$1" = "--tests" ]; then
    python3 tools/make_test_roms.py
    ./tools/run_tests.sh
fi
