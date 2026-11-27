#include "audio/audio_output.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <dlfcn.h>
#include <thread>
#include <vector>

#include "common/util.hpp"

namespace lvm {

namespace {

// ---- Runtime-loaded PulseAudio Simple ABI (works transparently with PipeWire-Pulse & PulseAudio) ----
struct pa_simple;
struct pa_sample_spec {
    int format;
    uint32_t rate;
    uint8_t channels;
};
struct pa_buffer_attr {
    uint32_t maxlength;
    uint32_t tlength;
    uint32_t prebuf;
    uint32_t minreq;
    uint32_t fragsize;
};

constexpr int kPaStreamPlayback = 1;
constexpr int kPaSampleS16Le = 3;

using FnPaSimpleNew = pa_simple* (*)(const char*, const char*, int, const char*, const char*,
                                     const pa_sample_spec*, const void*, const pa_buffer_attr*, int*);
using FnPaSimpleWrite = int (*)(pa_simple*, const void*, size_t, int*);
using FnPaSimpleFree = void (*)(pa_simple*);

struct PulseApi {
    void* lib = nullptr;
    FnPaSimpleNew simple_new = nullptr;
    FnPaSimpleWrite simple_write = nullptr;
    FnPaSimpleFree simple_free = nullptr;

    bool load() {
        if (lib) return true;
        lib = dlopen("libpulse-simple.so.0", RTLD_LAZY | RTLD_LOCAL);
        if (!lib) return false;
        simple_new = reinterpret_cast<FnPaSimpleNew>(dlsym(lib, "pa_simple_new"));
        simple_write = reinterpret_cast<FnPaSimpleWrite>(dlsym(lib, "pa_simple_write"));
        simple_free = reinterpret_cast<FnPaSimpleFree>(dlsym(lib, "pa_simple_free"));
        if (!simple_new || !simple_write || !simple_free) {
            dlclose(lib);
            lib = nullptr;
            return false;
        }
        return true;
    }
    ~PulseApi() {
        if (lib) dlclose(lib);
    }
};

// ---- Runtime-loaded ALSA ABI ----
struct snd_pcm_t;
constexpr int kSndPcmStreamPlayback = 0;
constexpr int kSndPcmFormatS16Le = 2;
constexpr int kSndPcmAccessRwInterleaved = 3;

using FnSndPcmOpen = int (*)(snd_pcm_t**, const char*, int, int);
using FnSndPcmSetParams = int (*)(snd_pcm_t*, int, int, unsigned int, unsigned int, int, unsigned int);
using FnSndPcmWritei = long (*)(snd_pcm_t*, const void*, unsigned long);
using FnSndPcmRecover = int (*)(snd_pcm_t*, int, int);
using FnSndPcmClose = int (*)(snd_pcm_t*);

struct AlsaApi {
    void* lib = nullptr;
    FnSndPcmOpen open = nullptr;
    FnSndPcmSetParams set_params = nullptr;
    FnSndPcmWritei writei = nullptr;
    FnSndPcmRecover recover = nullptr;
    FnSndPcmClose close = nullptr;

    bool load() {
        if (lib) return true;
        lib = dlopen("libasound.so.2", RTLD_LAZY | RTLD_LOCAL);
        if (!lib) return false;
        open = reinterpret_cast<FnSndPcmOpen>(dlsym(lib, "snd_pcm_open"));
        set_params = reinterpret_cast<FnSndPcmSetParams>(dlsym(lib, "snd_pcm_set_params"));
        writei = reinterpret_cast<FnSndPcmWritei>(dlsym(lib, "snd_pcm_writei"));
        recover = reinterpret_cast<FnSndPcmRecover>(dlsym(lib, "snd_pcm_recover"));
        close = reinterpret_cast<FnSndPcmClose>(dlsym(lib, "snd_pcm_close"));
        if (!open || !set_params || !writei || !recover || !close) {
            dlclose(lib);
            lib = nullptr;
            return false;
        }
        return true;
    }
    ~AlsaApi() {
        if (lib) dlclose(lib);
    }
};

class AudioOutputLinux final : public IAudioOutput {
public:
    ~AudioOutputLinux() override { stop(); }

    bool start(const std::string& device_id, AudioPullCallback pull_cb) override {
        stop();
        if (!pull_cb) return false;
        pull_cb_ = std::move(pull_cb);
        device_id_ = device_id;
        stop_flag_.store(false, std::memory_order_release);
        running_.store(true, std::memory_order_release);

        thread_ = std::thread(&AudioOutputLinux::render_loop, this);
        return true;
    }

    void stop() override {
        stop_flag_.store(true, std::memory_order_release);
        if (thread_.joinable()) thread_.join();
        running_.store(false, std::memory_order_release);
        peak_l_.store(-120.0f, std::memory_order_relaxed);
        peak_r_.store(-120.0f, std::memory_order_relaxed);
    }

    bool is_running() const override { return running_.load(std::memory_order_acquire); }

    void set_volume(float volume) override {
        volume_.store(std::clamp(volume, 0.0f, 1.5f), std::memory_order_relaxed);
    }
    void set_mute(bool muted) override { muted_.store(muted, std::memory_order_relaxed); }

    float peak_left_dbfs() const override { return peak_l_.load(std::memory_order_relaxed); }
    float peak_right_dbfs() const override { return peak_r_.load(std::memory_order_relaxed); }

private:
    void render_loop() {
        constexpr int kBlockFrames = 480;  // 10 ms @ 48 kHz
        std::vector<int16_t> buf(size_t(kBlockFrames) * 2u);
        float cur_gain = muted_.load(std::memory_order_relaxed)
                             ? 0.0f
                             : volume_.load(std::memory_order_relaxed);

        // 1. Try PulseAudio / PipeWire-Pulse
        PulseApi pa;
        pa_simple* pa_handle = nullptr;
        const bool force_alsa = (device_id_.rfind("alsa:", 0) == 0);
        const bool force_null = (device_id_ == "null");

        if (!force_alsa && !force_null && pa.load()) {
            pa_sample_spec spec{kPaSampleS16Le, 48000, 2};
            pa_buffer_attr attr{};
            attr.maxlength = uint32_t(-1);
            attr.tlength = uint32_t(kBlockFrames * 4 * 3);
            attr.prebuf = uint32_t(-1);
            attr.minreq = uint32_t(-1);
            attr.fragsize = uint32_t(-1);
            const char* dev =
                (!device_id_.empty() && device_id_ != "default") ? device_id_.c_str() : nullptr;
            int err = 0;
            pa_handle = pa.simple_new(nullptr, "LanVid Monitor", kPaStreamPlayback, dev,
                                      "LanVid Monitor Audio", &spec, nullptr, &attr, &err);
        }

        // 2. Fallback to ALSA if PulseAudio/PipeWire unavailable
        AlsaApi alsa;
        snd_pcm_t* alsa_handle = nullptr;
        if (!pa_handle && !force_null && alsa.load()) {
            std::string alsa_dev = "default";
            if (force_alsa && device_id_.size() > 5) alsa_dev = device_id_.substr(5);
            if (alsa.open(&alsa_handle, alsa_dev.c_str(), kSndPcmStreamPlayback, 0) == 0) {
                if (alsa.set_params(alsa_handle, kSndPcmFormatS16Le, kSndPcmAccessRwInterleaved, 2,
                                    48000, 1, 20000) < 0) {
                    alsa.close(alsa_handle);
                    alsa_handle = nullptr;
                }
            } else {
                alsa_handle = nullptr;
            }
        }

        // 3. Render loop (PulseAudio -> ALSA -> headless Null sink fallback)
        while (!stop_flag_.load(std::memory_order_acquire)) {
            const int got = pull_cb_ ? pull_cb_(buf.data(), kBlockFrames) : 0;
            if (got < kBlockFrames) {
                std::memset(buf.data() + size_t(std::max(0, got)) * 2u, 0,
                            size_t(kBlockFrames - std::max(0, got)) * 2u * sizeof(int16_t));
            }
            const float target = muted_.load(std::memory_order_relaxed)
                                     ? 0.0f
                                     : volume_.load(std::memory_order_relaxed);
            float pl = -120.0f;
            float pr = -120.0f;
            audio_detail::process_pcm16_inplace(buf.data(), kBlockFrames, target, cur_gain, pl, pr);
            peak_l_.store(pl, std::memory_order_relaxed);
            peak_r_.store(pr, std::memory_order_relaxed);

            if (pa_handle) {
                int err = 0;
                if (pa.simple_write(pa_handle, buf.data(), buf.size() * sizeof(int16_t), &err) < 0) {
                    pa.simple_free(pa_handle);
                    pa_handle = nullptr;
                }
            } else if (alsa_handle) {
                const long written = alsa.writei(alsa_handle, buf.data(), kBlockFrames);
                if (written < 0) {
                    alsa.recover(alsa_handle, int(written), 1);
                }
            } else {
                // Headless / CI null sink: pace at 10 ms per 480-frame block
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }

        if (pa_handle) pa.simple_free(pa_handle);
        if (alsa_handle) alsa.close(alsa_handle);
        running_.store(false, std::memory_order_release);
    }

    std::string device_id_;
    AudioPullCallback pull_cb_;
    std::thread thread_;
    std::atomic<bool> stop_flag_{false};
    std::atomic<bool> running_{false};
    std::atomic<float> volume_{1.0f};
    std::atomic<bool> muted_{false};
    std::atomic<float> peak_l_{-120.0f};
    std::atomic<float> peak_r_{-120.0f};
};

}  // namespace

std::vector<LvmAudioDevice> IAudioOutput::list_output_devices() {
    std::vector<LvmAudioDevice> out;
    bool has_backend = false;

    PulseApi pa;
    if (pa.load()) {
        LvmAudioDevice dev{};
        detail::copy_cstr(dev.id, "default");
        detail::copy_cstr(dev.name, "System Default (PulseAudio / PipeWire)");
        dev.is_default = 1;
        dev.sample_rate = 48000;
        dev.channels = 2;
        out.push_back(dev);
        has_backend = true;
    }

    AlsaApi alsa;
    if (alsa.load()) {
        LvmAudioDevice dev{};
        detail::copy_cstr(dev.id, "alsa:default");
        detail::copy_cstr(dev.name, "ALSA Default");
        dev.is_default = has_backend ? 0 : 1;
        dev.sample_rate = 48000;
        dev.channels = 2;
        out.push_back(dev);
        has_backend = true;
    }

    LvmAudioDevice null_dev{};
    detail::copy_cstr(null_dev.id, "null");
    detail::copy_cstr(null_dev.name, "Headless Null Sink");
    null_dev.is_default = has_backend ? 0 : 1;
    null_dev.sample_rate = 48000;
    null_dev.channels = 2;
    out.push_back(null_dev);
    return out;
}

std::unique_ptr<IAudioOutput> IAudioOutput::create() {
    return std::make_unique<AudioOutputLinux>();
}

}  // namespace lvm
