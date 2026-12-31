package io.github.zensu357.camswap;

import io.github.zensu357.camswap.utils.AudioDataProvider;
import io.github.zensu357.camswap.utils.LogUtil;

/**
 * Native 音频 Hook 桥接类。
 * <p>
 * 加载 {@code libcamswap-native-hook.so}，通过 Dobby 内联 Hook 拦截
 * OpenSL ES 和 AAudio 的原生录音函数，将录音缓冲区替换为假 PCM 数据。
 * <p>
 * Native 代码通过 JNI 回调 {@link #fillNativeBuffer(byte[], int, int, int)}
 * 获取替换数据，复用 {@link MicrophoneHandler} 的模式判断逻辑和
 * {@link AudioDataProvider} 的 PCM 数据。
 */
public class NativeAudioHook {

    private static final String TAG = "【CS】[NativeHook]";

    private static native boolean nativeInit();
    private static native void nativeRelease();

    /** Whole decoded clip, handed to native once; native pre-converts it to the stream format. */
    private static native void nativeSetPcm(short[] pcm, int sampleRate, int channels);
    private static native void nativeClearPcm();
    /** Real AudioRecord format, so native can convert before the audio thread ever reads. */
    private static native void nativeNoteStreamFormat(int sampleRate, int channels, int javaEncoding);
    private static native void nativeSetAudioMode(int mode);
    private static native boolean nativeAudioRecordHookActive();

    /** The module's own package, the only place this library is shipped. */
    private static final String MODULE_PACKAGE = "io.github.zensu357.camswap";
    private static final String LIB_NAME = "libcamswap-native-hook.so";
    private static volatile boolean nativeAvailable = false;
    /** True while the libaudioclient hook is installed, fed and switched on. */
    private static volatile boolean recordPathActive = false;
    private static volatile String loadedFrom = "";
    private static volatile String lastError = "";
    private static final java.util.concurrent.atomic.AtomicBoolean failureToastShown =
            new java.util.concurrent.atomic.AtomicBoolean(false);

    /**
     * 初始化 native 音频 Hook。
     * 从 HookMain 的 Application.onCreate hook 中调用。
     */
    public static void init() {
        init(HookMain.toast_content);
    }

    public static void init(android.content.Context hostContext) {
        boolean loaded = false;
        String detail;
        try {
            loaded = loadLibrary(hostContext);
            if (!loaded) {
                detail = lastError.isEmpty() ? "load failed" : lastError;
                LogUtil.log(TAG + " native hook library could not be loaded: " + detail);
            } else {
                boolean ok = nativeInit();
                nativeAvailable = ok;
                detail = loadedFrom + (ok ? "" : " (nativeInit=false)");
                LogUtil.log(TAG + " init result=" + ok + " (library: " + loadedFrom + ")");
            }
        } catch (Throwable t) {
            detail = String.valueOf(t);
            LogUtil.log(TAG + " native hook library unavailable: " + t);
        }
        if (!loaded) {
            showFailureToastOnce();
        }
        syncGate();
    }

    /**
     * One toast per process, only when the library did not load, so the failure is visible
     * without opening anything. A successful load stays silent.
     */
    private static void showFailureToastOnce() {
        if (!failureToastShown.compareAndSet(false, true)) {
            return;
        }
        try {
            HookMain.showToast("مكتبة الصوت مش اتحملت — صوت الفيديو مش هيوصل");
        } catch (Throwable t) {
            LogUtil.log(TAG + " failure toast failed: " + t);
        }
    }

    /**
     * Loads the library out of this module's own APK.
     *
     * Inside the target app's process System.loadLibrary searches that app's library directory,
     * where our .so does not exist, so the native hooks never install and the recorder path is
     * never covered. The library is opened from the module APK instead: first straight out of the
     * APK (the entry ships stored, so the linker can map it), then, where the linker refuses that,
     * copied into the host app's own code cache and loaded by absolute path.
     */
    private static boolean loadLibrary(android.content.Context hostContext) {
        try {
            System.loadLibrary("camswap-native-hook");
            loadedFrom = "default search path";
            return true;
        } catch (Throwable first) {
            lastError = "loadLibrary: " + first.getMessage();
            LogUtil.log(TAG + " default load failed (" + first.getMessage() + "), loading from the module APK");
        }
        String apkPath = moduleApkPath(hostContext);
        if (apkPath == null) {
            lastError = "module APK not found: " + MODULE_PACKAGE;
            LogUtil.log(TAG + " module APK not found for package " + MODULE_PACKAGE);
            return false;
        }
        for (String abi : android.os.Build.SUPPORTED_ABIS) {
            String entry = "lib/" + abi + "/" + LIB_NAME;
            try {
                System.load(apkPath + "!/" + entry);
                loadedFrom = apkPath + "!/" + entry;
                return true;
            } catch (Throwable t) {
                lastError = "System.load(" + apkPath + "!/" + entry + "): " + t.getMessage();
            }
            String extracted = extract(hostContext, apkPath, entry, abi);
            if (extracted != null) {
                try {
                    System.load(extracted);
                    loadedFrom = extracted;
                    return true;
                } catch (Throwable t) {
                    lastError = "System.load(" + extracted + "): " + t.getMessage();
                    LogUtil.log(TAG + " load from " + extracted + " failed: " + t);
                }
            }
        }
        return false;
    }

    private static String moduleApkPath(android.content.Context hostContext) {
        try {
            android.content.pm.PackageManager pm =
                    hostContext != null ? hostContext.getPackageManager() : null;
            if (pm == null) {
                return null;
            }
            android.content.pm.ApplicationInfo info = pm.getApplicationInfo(MODULE_PACKAGE, 0);
            return info != null ? info.sourceDir : null;
        } catch (Throwable t) {
            LogUtil.log(TAG + " could not resolve the module APK: " + t);
            return null;
        }
    }

    private static String extract(android.content.Context hostContext, String apkPath, String entry, String abi) {
        if (hostContext == null) {
            return null;
        }
        try {
            java.io.File dir = new java.io.File(hostContext.getCodeCacheDir(), "ec-native-" + abi);
            if (!dir.exists() && !dir.mkdirs()) {
                return null;
            }
            java.io.File out = new java.io.File(dir, LIB_NAME);
            if (out.exists() && out.length() > 0) {
                return out.getAbsolutePath();
            }
            java.util.zip.ZipFile zip = new java.util.zip.ZipFile(apkPath);
            try {
                java.util.zip.ZipEntry ze = zip.getEntry(entry);
                if (ze == null) {
                    return null;
                }
                java.io.InputStream in = zip.getInputStream(ze);
                java.io.File tmp = new java.io.File(dir, LIB_NAME + ".tmp");
                java.io.FileOutputStream fos = new java.io.FileOutputStream(tmp);
                try {
                    byte[] buf = new byte[8192];
                    int n;
                    while ((n = in.read(buf)) > 0) {
                        fos.write(buf, 0, n);
                    }
                } finally {
                    fos.close();
                    in.close();
                }
                if (!tmp.renameTo(out)) {
                    tmp.delete();
                    return null;
                }
                return out.getAbsolutePath();
            } finally {
                zip.close();
            }
        } catch (Throwable t) {
            LogUtil.log(TAG + " could not extract the library: " + t);
            return null;
        }
    }

    /**
     * 释放 native 资源。
     */
    public static void release() {
        try {
            nativeRelease();
        } catch (Throwable t) {
            LogUtil.log(TAG + " release failed: " + t);
        }
    }

    /**
     * Hands the decoded clip to native once. The audio thread then only memcpys, so there is
     * no JNI, no allocation and no lock on the capture path.
     */
    public static void setPcm(short[] pcm, int sampleRate, int channels) {
        if (!nativeAvailable) {
            return;
        }
        try {
            nativeSetPcm(pcm, sampleRate, channels);
        } catch (Throwable t) {
            LogUtil.log(TAG + " setPcm failed: " + t);
        }
        refreshActive();
    }

    public static void clearPcm() {
        if (!nativeAvailable) {
            recordPathActive = false;
            return;
        }
        try {
            nativeClearPcm();
        } catch (Throwable t) {
            LogUtil.log(TAG + " clearPcm failed: " + t);
        }
        refreshActive();
    }

    /** Called from the AudioRecord constructor/build/startRecording hooks. */
    public static void noteStreamFormat(int sampleRate, int channels, int javaEncoding) {
        if (!nativeAvailable) {
            return;
        }
        try {
            nativeNoteStreamFormat(sampleRate, channels, javaEncoding);
        } catch (Throwable t) {
            LogUtil.log(TAG + " noteStreamFormat failed: " + t);
        }
        refreshActive();
    }

    /**
     * Pushes the current state into native. Injection is on only while the clip's audio is the
     * active source; in the microphone state the hook returns the untouched buffer.
     */
    public static void syncGate() {
        ConfigManager cfg=io.github.zensu357.camswap.utils.VideoManager.getConfig();
        int gains=io.github.zensu357.camswap.utils.PcmMixer.setLevels(
                cfg.getInt(ConfigManager.MIC_LEVEL,60),cfg.getInt(ConfigManager.VIDEO_LEVEL,40));
        boolean on = false;
        try {
            // The clip's audio is the active source in both "replace" and "video sync" modes;
            // mute mode stays on the Java path so its silence is not turned into the clip.
            final String mode = MicrophoneHandler.getMicHookModeStatic();
            on = MicrophoneHandler.isMicHookEnabledStatic()
                    && (ConfigManager.MIC_MODE_REPLACE.equals(mode)
                            || (MicrophoneHandler.isVideoMode(mode)
                                    && AudioDataProvider.getLocalVideoAudioSource() != null));
        } catch (Throwable t) {
            LogUtil.log(TAG + " gate read failed: " + t);
        }
        if (!nativeAvailable) {
            recordPathActive = false;
            return;
        }
        try {
            nativeSetAudioMode(!on ? 0 : (MicrophoneHandler.isVideoMixMode() ? ((gains<<8)|2) : 1));
        } catch (Throwable t) {
            LogUtil.log(TAG + " setInjectEnabled failed: " + t);
        }
        refreshActive();
    }

    /** Cheap volatile read for the Java read hooks: skip their own substitution when native runs. */
    public static boolean isNativeRecordPathActive() {
        return recordPathActive;
    }

    private static void refreshActive() {
        if (!nativeAvailable) {
            recordPathActive = false;
            return;
        }
        try {
            recordPathActive = nativeAudioRecordHookActive();
        } catch (Throwable t) {
            recordPathActive = false;
        }
    }

    /**
     * Native 代码回调此方法获取假 PCM 数据。
     * 复用 MicrophoneHandler 的模式判断逻辑。
     *
     * @param buffer     目标缓冲区（PCM 16-bit 小端序）
     * @param size       缓冲区大小（字节）
     * @param sampleRate 采样率 (Hz)
     * @param channels   声道数
     * @return 填充的字节数，-1 表示 hook 未启用（不替换，保留原始录音）
     */
    public static int fillNativeBuffer(byte[] buffer, int size, int sampleRate, int channels) {
        try {
            // 检查开关
            if (!MicrophoneHandler.isMicHookEnabledStatic()) {
                return -1; // 不替换
            }

            String mode = MicrophoneHandler.getMicHookModeStatic();

            if (ConfigManager.MIC_MODE_VIDEO_MIX.equals(mode)) {
                if (!MicrophoneHandler.isVideoSyncReadyStatic()) {
                    MicrophoneHandler.preloadAudioAsyncStatic();
                    return -1; // keep the microphone until video PCM is ready
                }
                int mixed = AudioDataProvider.mixBytesAtPosition(buffer, 0, size, sampleRate, channels,
                        MicrophoneHandler.getVideoPlaybackPositionMsStatic());
                return mixed > 0 ? mixed : -1;
            } else if (ConfigManager.MIC_MODE_VIDEO_SYNC.equals(mode)) {
                // 方案 C: 视频同步
                long posMs = MicrophoneHandler.getVideoPlaybackPositionMsStatic();

                if (!MicrophoneHandler.isVideoSyncReadyStatic()) {
                    MicrophoneHandler.preloadAudioAsyncStatic();
                    // 数据未就绪，填充静音
                    java.util.Arrays.fill(buffer, 0, size, (byte) 0);
                    return size;
                }

                AudioDataProvider.fillBytesAtPosition(buffer, 0, size, sampleRate, channels, posMs);
                return size;

            } else if (ConfigManager.MIC_MODE_REPLACE.equals(mode)) {
                // 方案 B: 替换模式
                if (!MicrophoneHandler.isReplaceReadyStatic()) {
                    MicrophoneHandler.preloadAudioAsyncStatic();
                    java.util.Arrays.fill(buffer, 0, size, (byte) 0);
                    return size;
                }

                AudioDataProvider.fillBytes(buffer, 0, size, sampleRate, channels);
                return size;

            } else {
                // 方案 A: 静音
                java.util.Arrays.fill(buffer, 0, size, (byte) 0);
                return size;
            }

        } catch (Throwable t) {
            LogUtil.log(TAG + " fillNativeBuffer error: " + t);
            // A mix failure must not mute the microphone.
            if (MicrophoneHandler.isVideoMixMode()) return -1;
            java.util.Arrays.fill(buffer, 0, size, (byte) 0);
            return size;
        }
    }
}
