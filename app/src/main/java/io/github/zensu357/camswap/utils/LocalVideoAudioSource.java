package io.github.zensu357.camswap.utils;

/**
 * An identity for a selected local video, not a filesystem path.
 * Both direct-file and provider-backed videos are opened through getVideoPFD().
 */
final class LocalVideoAudioSource {
    private static final String PREFIX = "camswap-local-video:";

    private LocalVideoAudioSource() {}

    static String key(String selectedName, boolean forcePrivate) {
        String name = selectedName == null || selectedName.isEmpty() ? "Cam.mp4" : selectedName;
        return PREFIX + (forcePrivate ? "private:" : "auto:") + name;
    }

    static boolean isVideoKey(String key) {
        return key != null && key.startsWith(PREFIX);
    }
}
