# SpeedBreaker. GPL-3.0-or-later (see COPYING).
#
# Android: the unit tests (tests/) cross-built
# for android arm64 with the NDK's CMake toolchain, without the game (no
# ppc/ code, no renderer). scripts/android/build_tests.sh configures it;
# ctest runs each test on a phone over adb through scripts/android/adb_run.sh
# (CMAKE_CROSSCOMPILING_EMULATOR).
cmake_minimum_required(VERSION 3.20)
project(SpeedBreakerAndroidTests VERSION 0.1.7 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
get_filename_component(SB_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)

# fsr1_test's generated/fsr1_headers.inc, made as runtime/CMakeLists.txt makes it.
set(FSR1 ${SB_ROOT}/runtime/thirdparty/fsr1)
set(fsr1_inc "// Generated from runtime/thirdparty/fsr1 by scripts/android/CMakeLists.txt. Do not edit.\n")
foreach(name ffx_a ffx_fsr1)
    file(READ ${FSR1}/${name}.h fsr1_hex HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," fsr1_bytes "${fsr1_hex}")
    string(APPEND fsr1_inc "constexpr unsigned char k_${name}[] = { ${fsr1_bytes}0 };\n")
endforeach()
file(WRITE ${CMAKE_BINARY_DIR}/runtime/generated/fsr1_headers.inc "${fsr1_inc}")

enable_testing()
add_subdirectory(${SB_ROOT}/tests tests)
