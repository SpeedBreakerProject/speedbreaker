#!/bin/bash
# SpeedBreaker. GPL-3.0-or-later (see COPYING).
#
# The Android APK, built WITHOUT Gradle (nothing is downloaded): the
# installed SDK's android.jar, build-tools (aapt2, d8, zipalign, apksigner)
# and the JDK bundled with Android Studio. The game is libmain.so from
# scripts/android/build_game.sh (GAME_BUILD). Two kinds:
#
#   scripts/android/build_apk.sh               a TEST build (MODE=test, the default):
#       debuggable, signed with a local debug key, the package
#       local.speedbreaker.android.test ("SpeedBreaker Test"), so it installs
#       beside a release one -> build/android-apk/SpeedBreaker-debug.apk
#   MODE=release scripts/android/build_apk.sh  the RELEASE build, UNSIGNED:
#       the package io.github.speedbreakerproject.speedbreaker ("SpeedBreaker"),
#       not debuggable, versionName <version>-beta and versionCode
#       MAJOR*1000000 + MINOR*10000 + PATCH*100 + REBUILD, from the game
#       build's version (0.2.9 -> 20900; a rebuild of it, REBUILD=1, 20901;
#       0.2.10 -> 21000: Android installs an update only over a lower code)
#       -> build/android-apk/SpeedBreaker-android-arm64-unsigned.apk. It stops
#       before signing and prints the apksigner commands for the release key's
#       owner: this script never makes, reads or uses a release key.
#
# Both kinds:
#   1. aapt2 compiles and links scripts/android/app (manifest, theme), and
#      puts the license notices in assets/licenses (COPYING, NOTICE,
#      THIRD_PARTY_NOTICES.md, LICENSES/ and a README.txt), as the other
#      downloads carry them
#   2. javac compiles SDL3's own Java activity (SDL_SRC/android-project, the
#      same SDL release as libSDL3.so; a copy with patches/sdl/*.patch
#      applied, SDL_SRC itself unchanged) and SpeedBreakerActivity against
#      android.jar; d8 makes classes.dex
#   3. libSDL3.so and libmain.so, stripped, go in lib/arm64-v8a/ stored
#      (extractNativeLibs=false) and zipalign -P 16 page-aligns them; a test
#      build is then signed with DEBUG_KEYSTORE (made here once with keytool
#      if the file doesn't exist; keep it, as an update installs only over
#      an app signed with the same key)
#
# Refused: the package local.speedbreaker.android, always (the early
# development builds' own: a build of this script must never replace one).
# A test build: the release package (a debug-signed APK with its id would
# block the release APK's install). A release build: any local.* package,
# DEBUG_KEYSTORE or VERSION_NAME given; a game build that is dirty, not
# Release, of another version or commit than this tree's, or untagged
# (SB_RELEASE_TAG=v<version>; SB_UNTAGGED=1 packages one anyway, to check
# the packaging: never a release); uncommitted changes in scripts/android or
# patches/sdl; a home folder's path in the payload.
#
# SDK= (or ANDROID_HOME), BUILD_TOOLS=, PLATFORM=, JAVA_HOME=, NDK= (or
# ANDROID_NDK_HOME), SDL_SRC= and SB_ANDROID_DEPS= (default
# build/android-deps/SDL3-3.4.16 and build/android-deps/prefix, as
# scripts/android/build_deps.sh makes them), GAME_BUILD=, OUT= (a folder
# without a stage/ yet: nothing is cleared).
# A test build: DEBUG_KEYSTORE= (needed: a keystore file of your own),
# APP_ID=, APP_LABEL=, VERSION_NAME=. A release build: REBUILD= (0-99,
# default 0), VERSION_SUFFIX= (default -beta; empty: none),
# APK_SCAN_EXTRA="a|b" (more strings that mustn't be in it).
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
MODE=${MODE:-test}
SDK=${SDK:-${ANDROID_HOME:-$HOME/Library/Android/sdk}}
BUILD_TOOLS=${BUILD_TOOLS:-$SDK/build-tools/36.1.0}
PLATFORM=${PLATFORM:-$SDK/platforms/android-36}
JAVA_HOME=${JAVA_HOME:-"/Applications/Android Studio.app/Contents/jbr/Contents/Home"}
NDK=${NDK:-${ANDROID_NDK_HOME:-}}
SDL_SRC=${SDL_SRC:-$ROOT/build/android-deps/SDL3-3.4.16}
DEPS=${SB_ANDROID_DEPS:-$ROOT/build/android-deps/prefix}
GAME_BUILD=${GAME_BUILD:-$ROOT/build/android-game}
OUT=${OUT:-$ROOT/build/android-apk}
APP=$ROOT/scripts/android/app
STRIP=$NDK/toolchains/llvm/prebuilt/darwin-x86_64/bin/llvm-strip
JAR=$PLATFORM/android.jar
RELEASE_ID=io.github.speedbreakerproject.speedbreaker
export JAVA_HOME PATH="$JAVA_HOME/bin:$PATH"  # d8 and apksigner are java launchers
fail() { echo "build_apk.sh: $*" >&2; exit 1; }
[ -n "$NDK" ] && [ -x "$STRIP" ] || fail "no NDK (its llvm-strip): give NDK=<the NDK's folder> (or ANDROID_NDK_HOME)"
[ -f "$DEPS/lib/libSDL3.so" ] || fail "no libSDL3.so in $DEPS/lib: scripts/android/build_deps.sh, or SB_ANDROID_DEPS=<its prefix>"
[ -d "$SDL_SRC/android-project/app/src/main/java" ] || fail "no SDL Java in $SDL_SRC: scripts/android/build_deps.sh, or SDL_SRC=<SDL 3.4.16's source>"

# The game build's identity (runtime/report/build_info.cmake): info VERSION,
# COMMIT, DIRTY, TYPE, TAG.
INFO=$GAME_BUILD/runtime/generated/build_info.inc
info() { sed -n "s/^#define NFSMW_BUILD_$1 \"\{0,1\}\([^\"]*\)\"\{0,1\}\$/\1/p" "$INFO" 2>/dev/null || true; }
[ -f "$GAME_BUILD/runtime/libmain.so" ] || fail "no libmain.so in $GAME_BUILD/runtime: scripts/android/build_game.sh first (or GAME_BUILD=)"
GAME_VERSION=$(info VERSION)

case $MODE in
test)
    APP_ID=${APP_ID:-local.speedbreaker.android.test}
    APP_LABEL=${APP_LABEL:-SpeedBreaker Test}
    VERSION_NAME=${VERSION_NAME:-${GAME_VERSION:-0.0.0}-test}
    VERSION_CODE=1
    [ -n "${DEBUG_KEYSTORE:-}" ] || fail "a test build is signed with DEBUG_KEYSTORE=<a keystore file of yours> (made here if the file doesn't exist; keep it for updates)"
    [ "$APP_ID" != "$RELEASE_ID" ] || fail "a test build can't use the release package $RELEASE_ID (MODE=release)"
    ;;
release)
    [ -z "${DEBUG_KEYSTORE:-}" ] || fail "a release build is never signed here, least of all with a debug key: unset DEBUG_KEYSTORE"
    [ -z "${VERSION_NAME:-}" ] || fail "a release build's version is the game build's: unset VERSION_NAME"
    APP_ID=${APP_ID:-$RELEASE_ID}
    APP_LABEL=${APP_LABEL:-SpeedBreaker}
    case $APP_ID in local.*) fail "a release build can't use a local.* package ($APP_ID)" ;; esac
    VERSION=$(sed -n 's/^project(SpeedBreaker VERSION \([0-9][0-9.]*\) .*/\1/p' "$ROOT/CMakeLists.txt")
    [ -n "$VERSION" ] || fail "no version in CMakeLists.txt's project()"
    [ "$GAME_VERSION" = "$VERSION" ] || fail "the game build ($INFO) is v${GAME_VERSION:-?}, CMakeLists.txt says $VERSION: build it again"
    [ "$(info DIRTY)" = 0 ] || fail "the game build was built with uncommitted changes (NFSMW_BUILD_DIRTY $(info DIRTY))"
    [ "$(info TYPE)" = Release ] || fail "the game build is a $(info TYPE) build, not Release"
    HEAD=$(git -C "$ROOT" rev-parse HEAD 2>/dev/null) || fail "$ROOT isn't a git checkout: a release APK is built from its tagged commit"
    COMMIT=$(info COMMIT)
    [ -n "$COMMIT" ] && [ "${HEAD#"$COMMIT"}" != "$HEAD" ] || fail "the game build is of commit ${COMMIT:-?}, this tree is at ${HEAD:0:12}"
    [ -z "$(git -C "$ROOT" status --porcelain -- scripts/android patches/sdl)" ] || fail "uncommitted changes in scripts/android or patches/sdl"
    TAG=$(info TAG)
    [ -z "$TAG" ] || [ "$TAG" = "v$VERSION" ] || fail "the game build is tagged $TAG, not v$VERSION"
    if [ -z "$TAG" ]; then
        [ "${SB_UNTAGGED:-0}" = 1 ] || fail "the game build has no release tag: SB_RELEASE_TAG=v$VERSION scripts/android/build_game.sh into a new BUILD= (SB_UNTAGGED=1: an APK to check, never a release)"
        echo "build_apk.sh: warning: an untagged game build (SB_UNTAGGED=1): not for release" >&2
    fi
    IFS=. read -r MAJOR MINOR PATCH <<<"$VERSION"
    REBUILD=${REBUILD:-0}
    re='^[0-9]{1,2}$'
    [[ $REBUILD =~ $re ]] || fail "REBUILD is 0-99 (a rebuild of the same version), not '$REBUILD'"
    [ "$MINOR" -le 99 ] && [ "$PATCH" -le 99 ] && [ "$MAJOR" -le 2000 ] || fail "v$VERSION doesn't fit the version code's MAJOR*1000000 + MINOR*10000 + PATCH*100"
    VERSION_CODE=$(( MAJOR * 1000000 + MINOR * 10000 + PATCH * 100 + 10#$REBUILD ))
    [ -n "${VERSION_SUFFIX+set}" ] || VERSION_SUFFIX=-beta
    VERSION_NAME=$VERSION$VERSION_SUFFIX
    ;;
*) fail "MODE is test or release, not '$MODE'" ;;
esac
[ "$APP_ID" != local.speedbreaker.android ] || fail "the package local.speedbreaker.android is never built here (a test build: local.speedbreaker.android.test)"
re='^[a-z][a-z0-9_]*(\.[a-z][a-z0-9_]*)+$'
[[ $APP_ID =~ $re ]] || fail "'$APP_ID' isn't a package name"
re='^[A-Za-z0-9 ]+$'
[[ $APP_LABEL =~ $re ]] || fail "APP_LABEL: letters, digits and spaces only"
echo "build_apk.sh: $MODE build: $APP_ID (\"$APP_LABEL\") $VERSION_NAME, versionCode $VERSION_CODE; game build $GAME_BUILD (v${GAME_VERSION:-?} $(info COMMIT))"

[ -e "$OUT/stage" ] && fail "$OUT/stage exists: give a new OUT="
mkdir -p "$OUT/stage/res" "$OUT/stage/classes" "$OUT/stage/dex" "$OUT/stage/apk/lib/arm64-v8a" "$OUT/stage/assets/licenses"

# 1. Resources, manifest and the license notices (the package and label as
#    asked; the activity's class keeps its name). A test build is made
#    debuggable here (aapt2 --debug-mode: the test tools' run-as); the
#    manifest itself never is.
sed -e "s/android:label=\"SpeedBreaker\"/android:label=\"$APP_LABEL\"/g" "$APP/AndroidManifest.xml" > "$OUT/stage/AndroidManifest.xml"
L=$OUT/stage/assets/licenses
cp "$ROOT/COPYING" "$ROOT/NOTICE" "$ROOT/THIRD_PARTY_NOTICES.md" "$L/"
cp -R "$ROOT/LICENSES" "$L/LICENSES"
cat > "$L/README.txt" <<EOF
SpeedBreaker v${GAME_VERSION:-?} for Android is free software under the GPL-3.0-or-later
(COPYING, NOTICE). What it is built from and with, and each license, is in
THIRD_PARTY_NOTICES.md and LICENSES/.

Built into this app, besides SpeedBreaker's own code and what THIRD_PARTY_NOTICES.md
lists as compiled into every platform: SDL3 (zlib; with HIDAPI and yuv2rgb,
BSD-3-Clause), as libSDL3.so and SDL's Java code in classes.dex; and in
libmain.so, statically linked, glslang (its own list, LICENSES/glslang.txt), the
Vulkan and SPIRV headers, and FFmpeg's XMA decoders (LGPL-2.1-or-later).

Source: https://github.com/SpeedBreakerProject/speedbreaker (tag v${GAME_VERSION:-?}), and the
LGPL parts' complete source in that release's third-party source archive.
EOF
DEBUG_MODE=
[ "$MODE" = test ] && DEBUG_MODE=--debug-mode
"$BUILD_TOOLS/aapt2" compile --dir "$APP/res" -o "$OUT/stage/res.zip"
"$BUILD_TOOLS/aapt2" link -I "$JAR" --manifest "$OUT/stage/AndroidManifest.xml" -o "$OUT/stage/base.apk" \
  --min-sdk-version 29 --target-sdk-version 36 --version-code "$VERSION_CODE" --version-name "$VERSION_NAME" --replace-version \
  --rename-manifest-package "$APP_ID" $DEBUG_MODE -A "$OUT/stage/assets" "$OUT/stage/res.zip"

# 2. Java -> dex. SDL's Java with SpeedBreaker's changes (each patch in
#    patches/sdl says what and why, and what to do on an SDL update), applied
#    to a copy in the stage. One that doesn't apply (another SDL release)
#    stops the build.
SDL_JAVA=$OUT/stage/sdl/android-project/app/src/main/java
mkdir -p "$(dirname "$SDL_JAVA")"
cp -R "$SDL_SRC/android-project/app/src/main/java" "$SDL_JAVA"
for p in "$ROOT"/patches/sdl/*.patch; do
    [ -e "$p" ] || continue
    patch -s -p1 --forward -d "$OUT/stage/sdl" < "$p" || fail "$p doesn't apply to $SDL_SRC's Java (another SDL release?): see the patch's notes"
done
JAVA_SOURCES=$(find "$SDL_JAVA" "$APP/java" -name '*.java')
"$JAVA_HOME/bin/javac" -nowarn -Xlint:-options -source 8 -target 8 -bootclasspath "$JAR" -classpath "$JAR" \
  -d "$OUT/stage/classes" $JAVA_SOURCES
"$BUILD_TOOLS/d8" --release --min-api 29 --lib "$JAR" --output "$OUT/stage/dex" $(find "$OUT/stage/classes" -name '*.class')

# 3. Native libraries, stored, page-aligned.
cp "$DEPS/lib/libSDL3.so" "$OUT/stage/apk/lib/arm64-v8a/"
"$STRIP" --strip-unneeded -o "$OUT/stage/apk/lib/arm64-v8a/libmain.so" "$GAME_BUILD/runtime/libmain.so"
"$STRIP" --strip-unneeded "$OUT/stage/apk/lib/arm64-v8a/libSDL3.so"
cp "$OUT/stage/dex/classes.dex" "$OUT/stage/apk/"
cp "$OUT/stage/base.apk" "$OUT/stage/unaligned.apk"
(cd "$OUT/stage/apk" && zip -q -X "$OUT/stage/unaligned.apk" classes.dex && zip -q -X -0 -r "$OUT/stage/unaligned.apk" lib)
"$BUILD_TOOLS/zipalign" -f -P 16 4 "$OUT/stage/unaligned.apk" "$OUT/stage/aligned.apk"

# What aapt2 reads in it: the package, version and debuggable flag asked for.
badging() {
    local apk=$1 debuggable=$2 b
    b=$("$BUILD_TOOLS/aapt2" dump badging "$apk")
    grep -q "^package: name='$APP_ID' versionCode='$VERSION_CODE' versionName='$VERSION_NAME'" <<<"$b" \
        || fail "$apk: aapt2 reads $(grep '^package:' <<<"$b"), not $APP_ID $VERSION_CODE $VERSION_NAME"
    if [ "$debuggable" = yes ]; then
        grep -q '^application-debuggable' <<<"$b" || fail "$apk: a test build that isn't debuggable"
    else
        ! grep -q '^application-debuggable' <<<"$b" || fail "$apk: a release build that is debuggable"
    fi
}

if [ "$MODE" = test ]; then
    badging "$OUT/stage/aligned.apk" yes
    if [ ! -f "$DEBUG_KEYSTORE" ]; then
        mkdir -p "$(dirname "$DEBUG_KEYSTORE")"
        "$JAVA_HOME/bin/keytool" -genkeypair -keystore "$DEBUG_KEYSTORE" -storepass android -keypass android \
            -alias sbdebug -keyalg RSA -keysize 2048 -validity 3650 -dname "CN=SpeedBreaker Android debug" > /dev/null
    fi
    "$BUILD_TOOLS/apksigner" sign --ks "$DEBUG_KEYSTORE" --ks-pass pass:android \
        --ks-key-alias sbdebug --out "$OUT/SpeedBreaker-debug.apk" "$OUT/stage/aligned.apk"
    "$BUILD_TOOLS/apksigner" verify "$OUT/SpeedBreaker-debug.apk"
    "$BUILD_TOOLS/zipalign" -c -P 16 4 "$OUT/SpeedBreaker-debug.apk"
    ls -l "$OUT/SpeedBreaker-debug.apk"
    exit 0
fi

# Release: nothing personal in the payload (no home folder's path, which
# names the build machine's user), then the unsigned APK and how to sign it.
badging "$OUT/stage/aligned.apk" no
PATTERNS=(/Users/ /home/)
if [ -n "${APK_SCAN_EXTRA:-}" ]; then
    IFS='|' read -r -a EXTRA <<<"$APK_SCAN_EXTRA"
    PATTERNS+=("${EXTRA[@]}")
fi
HITS=0
for pattern in "${PATTERNS[@]}"; do
    [ -n "$pattern" ] || continue
    if found=$(LC_ALL=C grep -r -a -l -F -e "$pattern" "$OUT/stage/apk" "$OUT/stage/assets" "$OUT/stage/AndroidManifest.xml"); then
        echo "build_apk.sh: \"$pattern\" found in: ${found//$OUT\/stage\//}" >&2
        HITS=$((HITS + 1))
    fi
done
[ "$HITS" = 0 ] || fail "$HITS personal string(s) in the payload: not written"
UNSIGNED=$OUT/SpeedBreaker-android-arm64-unsigned.apk
SIGNED=$OUT/SpeedBreaker-android-arm64.apk
cp "$OUT/stage/aligned.apk" "$UNSIGNED"
"$BUILD_TOOLS/zipalign" -c -P 16 4 "$UNSIGNED"
ls -l "$UNSIGNED"
cat <<EOF

NOT SIGNED: a release APK is signed by the release key's owner, never here.
Sign it with the release key (never a debug key); apksigner asks for the
keystore's password (and the key's, if it has its own) itself:

  PATH="$JAVA_HOME/bin:\$PATH" "$BUILD_TOOLS/apksigner" sign \\
      --ks <release keystore> --ks-key-alias <key alias> --v4-signing-enabled false \\
      --out "$SIGNED" \\
      "$UNSIGNED"

Then check it (schemes v2 and v3, the certificate's SHA-256 for the release
notes; 16 KB-aligned libraries) and make its checksum:

  PATH="$JAVA_HOME/bin:\$PATH" "$BUILD_TOOLS/apksigner" verify --verbose --print-certs "$SIGNED"
  "$BUILD_TOOLS/zipalign" -c -P 16 4 "$SIGNED"
  (cd "$OUT" && shasum -a 256 SpeedBreaker-android-arm64.apk > SpeedBreaker-android-arm64.apk.sha256)
EOF
