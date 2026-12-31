#include "hook_audiorecord.h"
#include "audio_mix.h"

#include <android/log.h>
#include <dlfcn.h>
#include <jni.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include "dobby.h"

#define LOG_TAG "CS-ARec"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

namespace {

constexpr int kFmtS16 = 1;    // AUDIO_FORMAT_PCM_16_BIT
constexpr int kFmtFloat = 5;  // AUDIO_FORMAT_PCM_FLOAT

// 预转换好的播放缓冲。只在 load / 格式变化时重建，读取路径零加锁、零分配。
struct ConvBuffer {
    std::vector<uint8_t> data;  // 交错整帧
    size_t frame_bytes = 0;
    size_t frames = 0;
    int channels = 1;
    int format = kFmtS16;
    std::atomic<size_t> pos{0};
};

std::mutex g_src_mutex;      // 保护 g_src / g_src_rate / g_src_channels 与重建
std::vector<int16_t> g_src;  // 解码后的整段 PCM，交错
int g_src_rate = 0;
int g_src_channels = 0;

std::atomic<int> g_stream_rate{0};
std::atomic<int> g_stream_channels{0};
std::atomic<int> g_stream_format{0};  // 0 = 未知
// 0 = passthrough, 1 = replace, 2 = mix. One atomic switch prevents a transient replacement.
std::atomic<int> g_audio_mode{0};
std::atomic<ConvBuffer*> g_active{nullptr};
std::atomic<bool> g_read_hooked{false};
std::atomic<bool> g_stop_hooked{false};
std::atomic<bool> g_detect_started{false};

std::mutex g_all_mutex;
std::vector<ConvBuffer*> g_all;  // 保留旧缓冲，避免音频线程读到已释放内存

// 把源 PCM 一次性重采样/混到目标格式。只在后台线程调用。
ConvBuffer* build_buffer(int dst_rate, int dst_channels, int dst_format) {
    if (g_src.empty() || g_src_rate <= 0 || g_src_channels <= 0) {
        return nullptr;
    }
    if (dst_rate <= 0) dst_rate = g_src_rate;
    if (dst_channels <= 0) dst_channels = 1;

    const size_t src_frames = g_src.size() / static_cast<size_t>(g_src_channels);
    if (src_frames == 0) return nullptr;

    size_t out_frames = static_cast<size_t>(
            static_cast<double>(src_frames) * dst_rate / g_src_rate + 0.5);
    if (out_frames == 0) out_frames = src_frames;

    const bool as_float = (dst_format == kFmtFloat);
    const size_t bps = as_float ? 4 : 2;

    ConvBuffer* c = new ConvBuffer();
    c->channels = dst_channels;
    c->format = as_float ? kFmtFloat : kFmtS16;
    c->frame_bytes = static_cast<size_t>(dst_channels) * bps;
    c->frames = out_frames;
    c->data.resize(out_frames * c->frame_bytes);

    uint8_t* out = c->data.data();
    const double step = static_cast<double>(g_src_rate) / static_cast<double>(dst_rate);

    for (size_t f = 0; f < out_frames; ++f) {
        double sp = static_cast<double>(f) * step;
        size_t i0 = static_cast<size_t>(sp);
        if (i0 >= src_frames) i0 = src_frames - 1;
        const double frac = sp - static_cast<double>(i0);
        const size_t i1 = (i0 + 1) % src_frames;
        for (int ch = 0; ch < dst_channels; ++ch) {
            const int sch = ch % g_src_channels;
            int16_t s0 = g_src[i0 * g_src_channels + sch];
            int16_t s1 = g_src[i1 * g_src_channels + sch];
            if (dst_channels == 1 && g_src_channels == 2) {
                s0 = camswap::mono(s0, g_src[i0 * 2 + 1]);
                s1 = camswap::mono(s1, g_src[i1 * 2 + 1]);
            }
            const int32_t mixed = static_cast<int32_t>(
                    static_cast<double>(s0) + (static_cast<double>(s1 - s0) * frac));
            const size_t off = f * c->frame_bytes + static_cast<size_t>(ch) * bps;
            if (as_float) {
                const float v = static_cast<float>(mixed) / 32768.0f;
                memcpy(out + off, &v, sizeof(v));
            } else {
                const int16_t v = static_cast<int16_t>(mixed);
                memcpy(out + off, &v, sizeof(v));
            }
        }
    }
    return c;
}

// 调用方必须持有 g_src_mutex。
void rebuild_locked() {
    const int rate = g_stream_rate.load(std::memory_order_relaxed);
    const int channels = g_stream_channels.load(std::memory_order_relaxed);
    const int format = g_stream_format.load(std::memory_order_relaxed);
    if (rate <= 0 || channels <= 0 || format == 0) {
        return;
    }
    if (g_src.empty()) {
        g_active.store(nullptr, std::memory_order_release);
        return;
    }
    ConvBuffer* c = build_buffer(rate, channels, format);
    if (c == nullptr) return;
    {
        std::lock_guard<std::mutex> lock(g_all_mutex);
        g_all.push_back(c);
    }
    g_active.store(c, std::memory_order_release);
    LOGI("clip converted: %zu frames @%dHz %dch fmt=%d", c->frames, rate, channels, format);
}

// AudioRecord 的 getSampleRate()/channelCount()/format() 是 inline、未导出，
// 兜底时按对象布局扫一次：先找常见采样率，再取其后两个字段。
void detect_format_from_object(void* thiz) {
    static const int32_t kRates[] = {8000, 11025, 12000, 16000, 22050, 24000, 32000,
                                     44100, 48000, 64000, 88200, 96000, 176400, 192000};
    const uint8_t* base = static_cast<const uint8_t*>(thiz);
    for (int off = 0; off + 12 <= 768; off += 4) {
        uint32_t value = 0;
        memcpy(&value, base + off, sizeof(value));
        bool common = false;
        for (size_t i = 0; i < sizeof(kRates) / sizeof(kRates[0]); ++i) {
            if (static_cast<uint32_t>(kRates[i]) == value) {
                common = true;
                break;
            }
        }
        if (!common) continue;
        uint32_t fmt = 0;
        uint32_t ch = 0;
        memcpy(&fmt, base + off + 4, sizeof(fmt));
        memcpy(&ch, base + off + 8, sizeof(ch));
        if (ch < 1 || ch > 8) continue;
        g_stream_rate.store(static_cast<int>(value), std::memory_order_relaxed);
        g_stream_channels.store(static_cast<int>(ch), std::memory_order_relaxed);
        g_stream_format.store(fmt == kFmtFloat ? kFmtFloat : kFmtS16, std::memory_order_relaxed);
        LOGI("stream format from object layout: %u Hz %u ch fmt=%u", value, ch, fmt);
        std::lock_guard<std::mutex> lock(g_src_mutex);
        rebuild_locked();
        return;
    }
    LOGE("could not read the AudioRecord format from the object layout");
}

using read_fn_t = ssize_t (*)(void*, void*, size_t, bool);
read_fn_t g_orig_read = nullptr;

ssize_t hooked_read(void* thiz, void* buffer, size_t size, bool blocking) {
    ssize_t n = g_orig_read(thiz, buffer, size, blocking);
    if (n <= 0 || buffer == nullptr || thiz == nullptr) {
        return n;
    }
    const int audio_mode = g_audio_mode.load(std::memory_order_relaxed);
    if (audio_mode == 0) {
        return n;  // 麦克风状态：原样放行，不碰缓冲区
    }
    ConvBuffer* c = g_active.load(std::memory_order_acquire);
    if (c == nullptr) {
        if (!g_detect_started.exchange(true)) {
            std::thread([thiz]() { detect_format_from_object(thiz); }).detach();
        }
        return n;
    }
    const size_t frames = static_cast<size_t>(n) / c->frame_bytes;
    if (frames == 0) return n;

    uint8_t* out = static_cast<uint8_t*>(buffer);
    size_t pos = c->pos.load(std::memory_order_relaxed);
    const bool mix = (audio_mode & 255) == 2;
    const int m = (audio_mode >> 16) & 255, v = (audio_mode >> 8) & 255;
    for (size_t i = 0; i < frames; ++i) {
        const size_t src = (pos + i) % c->frames;
        uint8_t* dst = out + i * c->frame_bytes;
        const uint8_t* clip = c->data.data() + src * c->frame_bytes;
        if (!mix) {
            memcpy(dst, clip, c->frame_bytes);
        } else if (c->format == kFmtFloat) {
            for (int ch = 0; ch < c->channels; ch++) {
                const size_t offset = static_cast<size_t>(ch) * sizeof(float);
                float mic, video;
                memcpy(&mic, dst + offset, sizeof(mic));
                memcpy(&video, clip + offset, sizeof(video));
                float mixed = camswap::mix_float(mic, video, m, v);
                memcpy(dst + offset, &mixed, sizeof(mixed));
            }
        } else {
            for (int ch = 0; ch < c->channels; ch++) {
                const size_t offset = static_cast<size_t>(ch) * sizeof(int16_t);
                int16_t mic, video;
                memcpy(&mic, dst + offset, sizeof(mic));
                memcpy(&video, clip + offset, sizeof(video));
                int16_t mixed = camswap::mix16(mic, video, m, v);
                memcpy(dst + offset, &mixed, sizeof(mixed));
            }
        }
    }
    c->pos.store((pos + frames) % c->frames, std::memory_order_relaxed);
    return n;
}

using stop_fn_t = void (*)(void*);
stop_fn_t g_orig_stop = nullptr;

void hooked_stop(void* thiz) {
    if (g_orig_stop != nullptr) {
        g_orig_stop(thiz);
    }
    ConvBuffer* c = g_active.load(std::memory_order_acquire);
    if (c != nullptr) {
        c->pos.store(0, std::memory_order_relaxed);  // 下一次录音从头播放
    }
}

}  // namespace

bool install_audiorecord_hooks() {
    if (g_read_hooked.load()) return true;

    void* handle = dlopen("libaudioclient.so", RTLD_NOW);
    if (handle == nullptr) {
        handle = dlopen("libaudioclient.so", RTLD_LAZY);
    }
    if (handle == nullptr) {
        LOGE("dlopen libaudioclient.so failed: %s", dlerror());
        return false;
    }

    void* read_sym = dlsym(handle, "_ZN7android11AudioRecord4readEPvmb");
    if (read_sym == nullptr) {
        LOGE("AudioRecord::read symbol not found in libaudioclient.so");
        return false;
    }
    int rc = DobbyHook(read_sym, reinterpret_cast<dobby_dummy_func_t>(hooked_read),
                       reinterpret_cast<dobby_dummy_func_t*>(&g_orig_read));
    if (rc != 0 || g_orig_read == nullptr) {
        LOGE("DobbyHook(AudioRecord::read) failed: rc=%d", rc);
        return false;
    }
    g_read_hooked.store(true);
    LOGI("AudioRecord::read hooked at %p", read_sym);

    void* stop_sym = dlsym(handle, "_ZN7android11AudioRecord4stopEv");
    if (stop_sym != nullptr) {
        if (DobbyHook(stop_sym, reinterpret_cast<dobby_dummy_func_t>(hooked_stop),
                      reinterpret_cast<dobby_dummy_func_t*>(&g_orig_stop)) == 0) {
            g_stop_hooked.store(true);
            LOGI("AudioRecord::stop hooked at %p", stop_sym);
        } else {
            LOGE("DobbyHook(AudioRecord::stop) failed");
        }
    } else {
        LOGE("AudioRecord::stop symbol not found");
    }
    return true;
}

void audiorecord_set_source_pcm(const int16_t* data, size_t samples, int sample_rate, int channels) {
    if (data == nullptr || samples == 0 || sample_rate <= 0 || channels <= 0) {
        audiorecord_clear_source_pcm();
        return;
    }
    std::lock_guard<std::mutex> lock(g_src_mutex);
    g_src.assign(data, data + samples);
    g_src_rate = sample_rate;
    g_src_channels = channels;
    g_active.store(nullptr, std::memory_order_release);
    g_detect_started.store(false);
    LOGI("source pcm set: %zu samples @%dHz %dch", samples, sample_rate, channels);
    rebuild_locked();
}

void audiorecord_clear_source_pcm() {
    std::lock_guard<std::mutex> lock(g_src_mutex);
    g_src.clear();
    g_src.shrink_to_fit();
    g_src_rate = 0;
    g_src_channels = 0;
    g_active.store(nullptr, std::memory_order_release);
    LOGI("source pcm cleared");
}

void audiorecord_note_stream_format(int sample_rate, int channels, int java_encoding) {
    if (sample_rate <= 0 || channels <= 0) return;
    // android.media.AudioFormat 编码 -> audio_format_t
    int format = kFmtS16;
    if (java_encoding == 4 /* ENCODING_PCM_FLOAT */) {
        format = kFmtFloat;
    }
    g_stream_rate.store(sample_rate, std::memory_order_relaxed);
    g_stream_channels.store(channels, std::memory_order_relaxed);
    g_stream_format.store(format, std::memory_order_relaxed);
    LOGI("stream format from java: %d Hz %d ch enc=%d", sample_rate, channels, java_encoding);
    std::lock_guard<std::mutex> lock(g_src_mutex);
    rebuild_locked();
}

void audiorecord_set_inject_enabled(bool enabled) {
    g_audio_mode.store(enabled ? 1 : 0, std::memory_order_relaxed);
    LOGI("inject enabled=%d", enabled ? 1 : 0);
}

bool audiorecord_hook_active() {
    return g_read_hooked.load(std::memory_order_relaxed) &&
           g_audio_mode.load(std::memory_order_relaxed) != 0 &&
           g_active.load(std::memory_order_acquire) != nullptr;
}

// ============================================================================
// JNI 入口：Java 侧把解码好的 PCM 和真实录音格式推进来。
// 全部在后台线程调用，音频线程只做一次原子读 + memcpy。
// ============================================================================

extern "C" JNIEXPORT void JNICALL
Java_io_github_zensu357_camswap_NativeAudioHook_nativeSetPcm(
        JNIEnv* env, jclass, jshortArray pcm, jint sample_rate, jint channels) {
    if (pcm == nullptr) {
        audiorecord_clear_source_pcm();
        return;
    }
    const jsize len = env->GetArrayLength(pcm);
    if (len <= 0) {
        audiorecord_clear_source_pcm();
        return;
    }
    jshort* data = env->GetShortArrayElements(pcm, nullptr);
    if (data == nullptr) {
        LOGE("nativeSetPcm: GetShortArrayElements failed");
        return;
    }
    audiorecord_set_source_pcm(reinterpret_cast<const int16_t*>(data),
                               static_cast<size_t>(len), sample_rate, channels);
    env->ReleaseShortArrayElements(pcm, data, JNI_ABORT);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_zensu357_camswap_NativeAudioHook_nativeClearPcm(JNIEnv*, jclass) {
    audiorecord_clear_source_pcm();
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_zensu357_camswap_NativeAudioHook_nativeNoteStreamFormat(
        JNIEnv*, jclass, jint sample_rate, jint channels, jint java_encoding) {
    audiorecord_note_stream_format(sample_rate, channels, java_encoding);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_zensu357_camswap_NativeAudioHook_nativeSetInjectEnabled(
        JNIEnv*, jclass, jboolean enabled) {
    audiorecord_set_inject_enabled(enabled == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_zensu357_camswap_NativeAudioHook_nativeSetAudioMode(JNIEnv*, jclass, jint mode) {
    g_audio_mode.store((mode & 255) == 2 ? mode : (mode == 1 ? 1 : 0), std::memory_order_relaxed);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_github_zensu357_camswap_NativeAudioHook_nativeAudioRecordHookActive(JNIEnv*, jclass) {
    return audiorecord_hook_active() ? JNI_TRUE : JNI_FALSE;
}
