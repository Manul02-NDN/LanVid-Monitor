#pragma once
// Cross-platform low-latency stereo 48 kHz audio output:
//   macOS   -> CoreAudio AudioUnit (AUHAL / DefaultOutput)
//   Windows -> WASAPI Shared Mode (event-driven + MMCSS Pro Audio)
//   Linux   -> Runtime dlopen PulseAudio/PipeWire -> ALSA -> Null sink (headless/CI)

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "lanvid_monitor/monitor_types.h"

namespace lvm {

using AudioPullCallback = std::function<int(int16_t* stereo_pcm16, int num_frames)>;

class IAudioOutput {
public:
    virtual ~IAudioOutput() = default;

    static std::vector<LvmAudioDevice> list_output_devices();
    static std::unique_ptr<IAudioOutput> create();

    virtual bool start(const std::string& device_id, AudioPullCallback pull_cb) = 0;
    virtual void stop() = 0;
    virtual bool is_running() const = 0;

    virtual void set_volume(float volume) = 0;
    virtual void set_mute(bool muted) = 0;

    virtual float peak_left_dbfs() const = 0;
    virtual float peak_right_dbfs() const = 0;
};

namespace audio_detail {

inline float linear_to_dbfs(float peak) noexcept {
    if (peak <= 1e-6f) return -120.0f;
    return 20.0f * std::log10(std::min(peak, 1.0f));
}

// Applies smooth per-sample gain ramp (eliminates clicks on volume/mute toggle) while converting
// interleaved stereo PCM16 -> interleaved Float32 and computing stereo peak levels.
inline void process_pcm16_to_f32(const int16_t* src, float* dst, int frames, float target_gain,
                                 float& cur_gain, float& out_peak_l, float& out_peak_r) noexcept {
    constexpr float kInv32768 = 1.0f / 32768.0f;
    constexpr float kStep = 1.0f / 240.0f;  // ~5 ms ramp @ 48 kHz
    float pl = 0.0f;
    float pr = 0.0f;
    for (int i = 0; i < frames; ++i) {
        const float diff = target_gain - cur_gain;
        if (std::fabs(diff) <= kStep) {
            cur_gain = target_gain;
        } else {
            cur_gain += (diff > 0.0f) ? kStep : -kStep;
        }
        const float l = std::clamp(float(src[i * 2 + 0]) * kInv32768 * cur_gain, -1.0f, 1.0f);
        const float r = std::clamp(float(src[i * 2 + 1]) * kInv32768 * cur_gain, -1.0f, 1.0f);
        dst[i * 2 + 0] = l;
        dst[i * 2 + 1] = r;
        pl = std::max(pl, std::fabs(l));
        pr = std::max(pr, std::fabs(r));
    }
    out_peak_l = linear_to_dbfs(pl);
    out_peak_r = linear_to_dbfs(pr);
}

// In-place smooth gain ramp + stereo peak metering on interleaved PCM16.
inline void process_pcm16_inplace(int16_t* buf, int frames, float target_gain, float& cur_gain,
                                  float& out_peak_l, float& out_peak_r) noexcept {
    constexpr float kInv32768 = 1.0f / 32768.0f;
    constexpr float kStep = 1.0f / 240.0f;
    float pl = 0.0f;
    float pr = 0.0f;
    for (int i = 0; i < frames; ++i) {
        const float diff = target_gain - cur_gain;
        if (std::fabs(diff) <= kStep) {
            cur_gain = target_gain;
        } else {
            cur_gain += (diff > 0.0f) ? kStep : -kStep;
        }
        const float fl = std::clamp(float(buf[i * 2 + 0]) * kInv32768 * cur_gain, -1.0f, 1.0f);
        const float fr = std::clamp(float(buf[i * 2 + 1]) * kInv32768 * cur_gain, -1.0f, 1.0f);
        buf[i * 2 + 0] = int16_t(std::clamp(fl * 32767.0f, -32768.0f, 32767.0f));
        buf[i * 2 + 1] = int16_t(std::clamp(fr * 32767.0f, -32768.0f, 32767.0f));
        pl = std::max(pl, std::fabs(fl));
        pr = std::max(pr, std::fabs(fr));
    }
    out_peak_l = linear_to_dbfs(pl);
    out_peak_r = linear_to_dbfs(pr);
}

}  // namespace audio_detail

}  // namespace lvm
