package io.github.zensu357.camswap.utils;

/** Normalize only when the summed gains exceed unity. */
public final class PcmMixer {
    private static volatile int gains = (60 << 8) | 40;
    public static int setLevels(int mic,int video) {
        int pair=(Math.max(0,Math.min(100,mic))<<8)|Math.max(0,Math.min(100,video));
        gains=pair;
        return pair;
    }
    private PcmMixer() {}

    public static short mono(short left, short right) {
        return (short) (((int) left + right) / 2);
    }

    public static short mix16(short mic, short video) {
        int pair=gains, m=pair>>8, v=pair&255;
        int value=(m*mic+v*video)/Math.max(100,m+v);
        return (short) Math.max(Short.MIN_VALUE, Math.min(Short.MAX_VALUE, value));
    }

    public static float mixFloat(float mic, float video) {
        int pair=gains, m=pair>>8, v=pair&255;
        if (!Float.isFinite(mic)) mic=0;
        float value=(m*mic+v*video)/Math.max(100,m+v);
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
