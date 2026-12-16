cmake_minimum_required(VERSION 3.22)
project(nes LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# The portable emulator core lives in the top-level src/ directory:
# android/app/src/main/cpp -> five levels up is nes-emulator/
set(CORE ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../src)

add_library(nes SHARED
    nes_jni.cpp
    ${CORE}/nes_cart.cpp
    ${CORE}/nes_cpu.cpp
    ${CORE}/nes_ppu.cpp
    ${CORE}/nes_apu.cpp
    ${CORE}/nes_bus.cpp
    ${CORE}/nes_cheat.cpp
    ${CORE}/nes_core.cpp)

target_include_directories(nes PRIVATE ${CORE})
target_compile_options(nes PRIVATE -O3 -fexceptions -frtti -Wall)
