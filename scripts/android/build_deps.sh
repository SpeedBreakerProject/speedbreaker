#!/bin/bash
# SpeedBreaker. GPL-3.0-or-later (see COPYING).
#
# scripts/android/build_deps.sh [deps folder]: the libraries the Android game
# (scripts/android/build_game.sh) and APK (build_apk.sh) are built with, for
# android arm64 (API 29) with the NDK. The deps folder (default
# build/android-deps, where the other scripts look by default) gets:
#   prefix/        SB_ANDROID_DEPS: SDL3 3.4.16 (libSDL3.so, which the APK
#                  carries, and the static library), glslang 16.6.0 (static,
#                  without its optimizer) and, in prefix/ffmpeg-xma/,
#                  FFmpeg-XMA (FFmpeg 7.1.1's XMA decoders with
#                  patches/ffmpeg, scripts/build_ffmpeg_xma.sh), static
#   SDL3-3.4.16/   SDL_SRC: SDL's source release, whose Java
#                  (android-project/) build_apk.sh compiles into the APK
#   downloads/     the three source archives (about 32 MB), each checked
#                  against its SHA-256 below; one already there is used as
#                  it is, so a copy put there beforehand builds offline
#   work/          the build folders and their logs (not needed afterwards)
# A folder that already has prefix/, SDL3-3.4.16/ or work/ is refused:
# nothing is overwritten (give a new folder to build again).
# Needs the NDK (NDK=, or ANDROID_NDK_HOME), CMake, Ninja, make and curl.
# FFmpeg's compilers are given by name, through PATH, so its libraries'
# configuration string names no folder of this machine.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
DEPS_ARG=${1:-$ROOT/build/android-deps}
NDK=${NDK:-${ANDROID_NDK_HOME:-}}
API=29
JOBS=${JOBS:-4}
fail() { echo "build_deps.sh: $*" >&2; exit 1; }
[ -n "$NDK" ] && [ -f "$NDK/build/cmake/android.toolchain.cmake" ] ||
    fail "no NDK: give NDK=<the NDK's folder> (or ANDROID_NDK_HOME); r30 is the one tested"
case $(uname -s) in
Darwin) HOST_TAG=darwin-x86_64 ;;
Linux) HOST_TAG=linux-x86_64 ;;
*) fail "an NDK host this script doesn't know: $(uname -s)" ;;
esac
TOOLCHAIN=$NDK/toolchains/llvm/prebuilt/$HOST_TAG/bin
[ -x "$TOOLCHAIN/aarch64-linux-android$API-clang" ] || fail "no aarch64-linux-android$API-clang in $TOOLCHAIN"

mkdir -p "$DEPS_ARG"
DEPS=$(cd "$DEPS_ARG" && pwd)
DL=$DEPS/downloads
WORK=$DEPS/work
PREFIX=$DEPS/prefix
for d in "$PREFIX" "$DEPS/SDL3-3.4.16" "$WORK"; do
    [ ! -e "$d" ] || fail "$d exists: build into a new folder (nothing here is overwritten)"
done

SDL3=SDL3-3.4.16.tar.gz
SDL3_URL=https://github.com/libsdl-org/SDL/releases/download/release-3.4.16/$SDL3
SDL3_SHA256=7322236cd12090c3eb40b9728be4d49c76f66ad17d04369584d4ecad5cf77c68
GLSLANG=glslang-16.6.0.tar.gz
GLSLANG_URL=https://github.com/KhronosGroup/glslang/archive/refs/tags/16.6.0.tar.gz
GLSLANG_SHA256=9c09b901149c729df745057dafa815278aaa101b84d2b6e14f16a42de52f97f2
FFMPEG=ffmpeg-7.1.1.tar.xz
FFMPEG_URL=https://ffmpeg.org/releases/$FFMPEG
FFMPEG_SHA256=733984395e0dbbe5c046abda2dc49a5544e7e0e1e2366bba849222ae9e3a03b1

# fetch <file> <url> <sha256>: into downloads/ unless it's there already, then checked.
fetch() {
    local file=$1 url=$2 sum=$3
    if [ ! -f "$DL/$file" ]; then
        curl -fL --retry 3 -o "$DL/$file.part" "$url"
        mv "$DL/$file.part" "$DL/$file"
    fi
    echo "$sum  $DL/$file" | shasum -a 256 -c - > /dev/null ||
        fail "$DL/$file isn't the expected file (SHA-256); delete it and run again"
}
mkdir -p "$DL"
[ -f "$DL/$FFMPEG" ] || [ ! -f "$ROOT/tools/ffmpeg-src/$FFMPEG" ] || cp "$ROOT/tools/ffmpeg-src/$FFMPEG" "$DL/"
fetch "$SDL3" "$SDL3_URL" "$SDL3_SHA256"
fetch "$GLSLANG" "$GLSLANG_URL" "$GLSLANG_SHA256"
fetch "$FFMPEG" "$FFMPEG_URL" "$FFMPEG_SHA256"

mkdir -p "$WORK" "$PREFIX"
trap 'echo "build_deps.sh: failed; the logs are in $WORK" >&2' ERR

# CMake projects: a Release build for android arm64 (API 29) installed into prefix/.
android_cmake() {  # android_cmake <source> <build> [options...]
    local src=$1 build=$2; shift 2
    cmake -S "$src" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a \
        -DANDROID_PLATFORM=android-$API -DCMAKE_INSTALL_PREFIX="$PREFIX" "$@" > "$build.configure.log" 2>&1
    ninja -C "$build" -j"$JOBS" install > "$build.build.log" 2>&1
}

echo "SDL3 3.4.16"
tar -xzf "$DL/$SDL3" -C "$DEPS"
android_cmake "$DEPS/SDL3-3.4.16" "$WORK/sdl3" -DSDL_SHARED=ON -DSDL_STATIC=ON -DSDL_TEST_LIBRARY=OFF -DSDL_EXAMPLES=OFF

echo "glslang 16.6.0"
tar -xzf "$DL/$GLSLANG" -C "$WORK"
android_cmake "$WORK/glslang-16.6.0" "$WORK/glslang" -DBUILD_SHARED_LIBS=OFF -DENABLE_OPT=OFF -DGLSLANG_TESTS=OFF \
    -DENABLE_GLSLANG_BINARIES=OFF -DGLSLANG_ENABLE_INSTALL=ON

echo "FFmpeg-XMA 7.1.1"
PATH="$TOOLCHAIN:$PATH" TMPDIR="$WORK" "$ROOT/scripts/build_ffmpeg_xma.sh" "$DL/$FFMPEG" "$PREFIX/ffmpeg-xma" \
    --enable-cross-compile --target-os=android --arch=aarch64 \
    --cc=aarch64-linux-android$API-clang --cxx=aarch64-linux-android$API-clang++ \
    --ar=llvm-ar --nm=llvm-nm --ranlib=llvm-ranlib --strip=llvm-strip

# Every library is for android arm64.
for lib in "$PREFIX"/lib/*.a "$PREFIX"/lib/libSDL3.so "$PREFIX"/ffmpeg-xma/lib/*.a; do
    machines=$("$TOOLCHAIN/llvm-readelf" -h "$lib" 2>/dev/null | awk '/Machine:/ {print $2}' | sort -u | tr '\n' ' ')
    [ "$machines" = "AArch64 " ] || fail "$lib isn't built for arm64 (${machines:-no ELF header})"
done
echo "done: SB_ANDROID_DEPS=$PREFIX SDL_SRC=$DEPS/SDL3-3.4.16 ($(du -sh "$PREFIX" | cut -f1) prefix; work/ can go)"
