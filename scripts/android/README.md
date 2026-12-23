# Building SpeedBreaker for Android

Android is a beta. These steps build the APK the way the release's is built: on a Mac with
Apple silicon, without Gradle or Android Studio's build system (nothing is downloaded by the
build itself). Building on Linux should work the same way with the NDK's Linux tools, but hasn't
been tried.

The release APK is built from this repository at the release's tag, and these steps make the same
kind of APK. One built and signed by you is a separate app as far as Android is concerned: it can't
update the release's APK, or be updated by it (see [Signing](#4-a-release-apk-unsigned-and-signing-it)).

## What you need

- Everything the Mac build needs for [Building from source](../../README.md#building-from-source)
  steps 1 and 2 (`scripts/setup_tools.sh`, your disc's `default.xex` and XenonRecomp, which writes
  `ppc/`; `ppc-pal-es/` too if you want the Spanish disc). You don't need the Mac build itself.
- **Android NDK r30**, the one tested: unpacked anywhere, given to the scripts as `NDK=` (or
  `ANDROID_NDK_HOME`).
- **The Android SDK** with **build-tools 36.1.0** (aapt2, d8, zipalign, apksigner) and
  **platform android-36**, in `~/Library/Android/sdk` (Android Studio's place; `SDK=` or
  `ANDROID_HOME` for another).
- **A JDK**: the scripts use the one inside Android Studio
  (`/Applications/Android Studio.app/Contents/jbr/Contents/Home`); `JAVA_HOME=` for another.
- CMake, Ninja, make and curl.

The APK is for arm64 phones and tablets with Android 10 (API 29) or later and Vulkan 1.2.

## 1. The Android libraries

```sh
NDK=/path/to/android-ndk-r30 scripts/android/build_deps.sh
```

This downloads SDL3 3.4.16, glslang 16.6.0 and FFmpeg 7.1.1 (about 32 MB, each checked against its
SHA-256) into `build/android-deps/downloads`, and builds them for android arm64 into
`build/android-deps/prefix` (FFmpeg only for its XMA decoders, with `patches/ffmpeg`, as
`scripts/build_ffmpeg_xma.sh` builds it everywhere). SDL's source stays in
`build/android-deps/SDL3-3.4.16`: its Java code goes into the APK. A few minutes. Give another
folder as the argument to build elsewhere; the other scripts then need `SB_ANDROID_DEPS=<folder>/prefix`
and `SDL_SRC=<folder>/SDL3-3.4.16`. `build/android-deps/work` can be deleted afterwards.

## 2. The game

```sh
NDK=/path/to/android-ndk-r30 scripts/android/build_game.sh
```

The game as `build/android-game/runtime/libmain.so` (Release; `BUILD=` for another folder, `JOBS=`
for the number of jobs). With `ppc-pal-es/` there, the Spanish disc's code is linked too.

## 3. A test APK

```sh
NDK=/path/to/android-ndk-r30 DEBUG_KEYSTORE=~/speedbreaker-debug.keystore scripts/android/build_apk.sh
adb install -r build/android-apk/SpeedBreaker-debug.apk
```

`build/android-apk/SpeedBreaker-debug.apk`: the package `local.speedbreaker.android.test`, named
"SpeedBreaker Test" on the phone, debuggable, and signed with the debug key in `DEBUG_KEYSTORE`
(made there the first time if the file doesn't exist; keep it, because Android installs an update
only over an app signed with the same key). It installs beside the release app without touching
it. `OUT=` builds into another folder, which must not have a `stage/` folder yet: nothing is
cleared.

The game itself isn't in the APK. On the phone, the installer asks for your disc image (an `.iso`
anywhere the Files app reaches) and installs the game from it, as on the other platforms.

## 4. A release APK, unsigned, and signing it

```sh
NDK=/path/to/android-ndk-r30 SB_RELEASE_TAG=v<version> BUILD=build/android-v<version> scripts/android/build_game.sh
NDK=/path/to/android-ndk-r30 MODE=release GAME_BUILD=build/android-v<version> OUT=build/android-v<version>-apk scripts/android/build_apk.sh
```

`MODE=release` makes `SpeedBreaker-android-arm64-unsigned.apk`: the package
`io.github.speedbreakerproject.speedbreaker` ("SpeedBreaker"), not debuggable, `versionName`
`<version>-beta` and a `versionCode` from the version (0.2.9 is 20900). It refuses a game build
that isn't Release, has uncommitted changes, is of another commit or version than the tree, or
wasn't built with the release tag (`SB_RELEASE_TAG`, which must match `project()`'s version in
CMakeLists.txt; `SB_UNTAGGED=1` packages one anyway, to check the packaging, never for a release),
and an APK with a home folder's path in it.

It stops before signing: the script never makes, reads or uses a release key. It prints the
`apksigner sign` command for your own key, then the checks (`apksigner verify --print-certs`, the
alignment) and the checksum. Your key signs every later version of your APK: Android installs an
update only over an app signed with the same key, so keep it and back it up.

## Tests

The unit tests, cross-built and run on a phone over adb (USB debugging on):

```sh
NDK=/path/to/android-ndk-r30 scripts/android/build_tests.sh build
scripts/android/build_tests.sh push     # the files the tests read, to /data/local/tmp/sb-scope
scripts/android/build_tests.sh test     # ctest, each test run on the phone by adb_run.sh
scripts/android/build_tests.sh clean    # removes /data/local/tmp/sb-scope from the phone
```

`ADB=` names the adb to use (default: the one on the PATH). The shadow PCF GLSL checks don't run on a
phone. `scripts/android/instr_tests.sh` runs the recompiler's instruction tests the same way.
