# Keep all JNI entry points and C++ -> Kotlin callbacks on NativeBridge
-keep class com.sgtpuzzles.app.NativeBridge {
    *;
}
-keep interface com.sgtpuzzles.app.PuzzleHost {
    *;
}
