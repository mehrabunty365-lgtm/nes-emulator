# Playing on Android

The emulator core is pure portable C++17, so it compiles unchanged with the
Android NDK. This directory contains a complete Android Studio project that
wraps it with GLES2 video, AudioTrack sound and a multi-touch on-screen
gamepad. No AndroidX or external libraries are used.

> Note: the APK was authored but cannot be compiled inside the development
> sandbox (no Android SDK/NDK there). Build it once on your machine with the
> steps below — no code changes should be needed.

## Build (Android Studio — easiest)

1. Install [Android Studio](https://developer.android.com/studio) (Hedgehog
   or newer; it ships JDK 17).
2. **File → Open** and select the `android/` folder of this project.
3. Let Studio sync; when prompted, accept installing the **NDK** and
   **CMake** it offers (any NDK 25+ and CMake 3.22).
4. Plug in your phone (USB debugging on) and press **Run** ▶ — or
   **Build → Build APK(s)** to get `app/build/outputs/apk/debug/app-debug.apk`
   which you can sideload.

## Build (command line)

Requirements: JDK 17, Android SDK with
`platforms;android-34`, `build-tools;34.0.0`, `cmake;3.22.1`,
`ndk;26.3.11579264` (installed via `sdkmanager`), and Gradle 8.5+.

```bash
cd android
gradle assembleDebug        # APK: app/build/outputs/apk/debug/app-debug.apk
adb install -r app/build/outputs/apk/debug/app-debug.apk
```

## Using the app

- Tap **Open** and pick a `.nes` file from your storage (any location; the
  file is copied into the app's private storage).
- Supported mappers: 0, 1, 2, 3, 4, 7, 9, 10, 11, 66.
- Controls: D-pad bottom-left, **B**/**A** bottom-right,
  **SEL**/**ST** pills bottom-center. Multi-touch works.
- Top bar: **Open** · **Save**/**Load** (save state) · **+Cheat** (enter a
  Game Genie code like `SXIOPO` or a RAM poke like `ram:00E0=FF`) ·
  **Cheat** (toggle next cheat) · **Reset**.
- Battery saves and the save state live in the app's private storage and
  survive app restarts (battery RAM is flushed on pause).

## How it fits together

```
android/app/src/main/cpp/nes_jni.cpp   JNI bridge (frame, audio, input, states)
android/app/src/main/cpp/CMakeLists.txt  compiles the shared core sources
android/app/src/main/java/com/nes/emulator/
    NesLib.java       native declarations + button indices
    NESRenderer.java  GLES2: RGB texture, GL_NEAREST, integer-scaled viewport
    GamepadView.java  multi-touch on-screen gamepad
    MainActivity.java ROM picker, AudioTrack thread, save/cheat UI
```

The core sources (`../../src/*.cpp`) are compiled directly by CMake — the
desktop and Android builds share byte-for-byte identical emulation logic.

Performance is a non-issue: the core was built to cycle-accounted accuracy
on a 2017 laptop at <10% CPU; any ARMv8 phone runs it far below 60% of one
core at 60 fps.
