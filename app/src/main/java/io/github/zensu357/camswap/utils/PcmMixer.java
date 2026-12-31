package io.github.zensu357.camswap.utils;

/** Fixed headroom mix: 60% live microphone, 40% video. */
public final class PcmMixer {
    private PcmMixer() {}

    public static short mono(short left, short right) {
        return (short) (((int) left + right) / 2);
    }

    public static short mix16(short mic, short video) {
        int value = (3 * (int) mic + 2 * (int) video) / 5;
        return (short) Math.max(Short.MIN_VALUE, Math.min(Short.MAX_VALUE, value));
    }

    public static float mixFloat(float mic, float video) {
        float value = 0.6f * mic + 0.4f * video;
        return Math.max(-1f, Math.min(1f, value));
    }

    public static void mix16le(byte[] mic, int offset, short[] video, int count) {
        for (int i = 0; i < count; ++i) {
            int p = offset + 2 * i;
            short a = (short) ((mic[p] & 255) | ((mic[p + 1] & 255) << 8));
            short v = mix16(a, video[i]);
            mic[p] = (byte) v;
            mic[p + 1] = (byte) (v >> 8);
        }
    }
}
