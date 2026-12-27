# Puzzles Android App

Modern Kotlin + Material 3 Android frontend powered by the C++20 puzzle engine via JNI (`libpuzzles.so`).

## Architecture

- **Native C++20 JNI bridge:** `../src/platform/android/android.hpp` and `../src/platform/android/android.cpp` implement `puzzles::DrawingBackend` and build all puzzles into a single `COMBINED` shared library (`libpuzzles.so`) via `../cmake/platforms/android.cmake`.
- **Android UI (Kotlin + Material 3):**
  - `GameChooserActivity` — searchable grid of all puzzles dynamically loaded from the native `gamelist[]`, with a global Dark Theme toggle.
  - `PuzzleActivity` & `PuzzleView` — offscreen `Bitmap` + `Canvas` rendering with blitter support, high-DPI scaling, touch/drag/long-press right-click gestures, optional on-screen soft-key bar (`request_keys()`), status bar, and automatic save/restore across lifecycle events.
  - **Recent Types (LRU):** Under **Type → Recent** (right before **Custom...**), stores up to 5 recently selected presets or custom configurations per game in `SharedPreferences`, formatted with human-readable labels (e.g. `13x13 Hexagon Hard`).
  - **Dark Theme:** Toggles both Material 3 DayNight UI and `Midend::set_dark_mode(bool)` perceptual OKLab dark palette transform across all games, persisted globally in `SharedPreferences`.
  - **Configuration & Preferences:** Supports Custom game settings (`CFG_SETTINGS`), Specific Game ID (`CFG_DESC`), Random Seed (`CFG_SEED`), and per-game Preferences (`CFG_PREFS`) saved to internal storage.

## Building

### Prerequisites
- Android Studio (Ladybug / 2024.2+) **or** Android SDK (API 35) + NDK (r26+) + CMake 3.22.1+
- JDK 17+

### Option 1: Android Studio
1. Open the `android/` directory in Android Studio.
2. Let Gradle sync (it automatically invokes `../CMakeLists.txt` via `externalNativeBuild` with `-std=c++20`).
3. Run the `app` configuration on an emulator or physical device.

### Option 2: Command Line
From `android/` (with Gradle installed or after generating a wrapper via `gradle wrapper`):

```bash
gradle assembleDebug
```

The debug APK is written to `android/app/build/outputs/apk/debug/app-debug.apk`.
