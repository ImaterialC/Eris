package dev.imaterial.cornelia.eris.bridge;

/**
 * Zero-race JNI path handoff contract consumed by liberis.so (runtime/src/android/entry.cpp).
 *
 * ErisApplication MUST populate sPrimaryDir and sFallbackDir BEFORE calling
 * System.loadLibrary("eris"), so JNI_OnLoad reads them synchronously without racing disk I/O.
 */
public final class ErisBootstrap {
    public static volatile String sPrimaryDir = "";
    public static volatile String sFallbackDir = "";

    private ErisBootstrap() {}

    public static native void nativeConfigurePaths(String primaryDir, String fallbackDir);
}
