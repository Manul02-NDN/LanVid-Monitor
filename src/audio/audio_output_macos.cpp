#include "audio/audio_output.hpp"

#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <mutex>

#include "common/util.hpp"

namespace lvm {

namespace {

std::string cfstring_to_utf8(CFStringRef ref) {
    if (!ref) return {};
    char buf[256]{};
    if (CFStringGetCString(ref, buf, sizeof(buf), kCFStringEncodingUTF8)) {
        return std::string(buf);
    }
    return {};
}

AudioDeviceID get_default_output_device_id() {
    AudioDeviceID dev = kAudioObjectUnknown;
    UInt32 size = sizeof(dev);
    AudioObjectPropertyAddress addr{
        kAudioHardwarePropertyDefaultOutputDevice,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain,
    };
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0, nullptr, &size, &dev) != noErr) {
        return kAudioObjectUnknown;
    }
    return dev;
}

bool device_has_output_channels(AudioDeviceID dev, int32_t& out_channels) {
    out_channels = 0;
    AudioObjectPropertyAddress addr{
        kAudioDevicePropertyStreamConfiguration,
        kAudioDevicePropertyScopeOutput,
        kAudioObjectPropertyElementMain,
    };
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(dev, &addr, 0, nullptr, &size) != noErr || size == 0) {
        return false;
    }
    std::vector<uint8_t> raw(size);
    auto* list = reinterpret_cast<AudioBufferList*>(raw.data());
    if (AudioObjectGetPropertyData(dev, &addr, 0, nullptr, &size, list) != noErr) {
        return false;
    }
    for (UInt32 i = 0; i < list->mNumberBuffers; ++i) {
        out_channels += int32_t(list->mBuffers[i].mNumberChannels);
    }
    return out_channels > 0;
}

std::string get_device_string_prop(AudioDeviceID dev, AudioObjectPropertySelector sel) {
    CFStringRef str = nullptr;
    UInt32 size = sizeof(str);
    AudioObjectPropertyAddress addr{sel, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    if (AudioObjectGetPropertyData(dev, &addr, 0, nullptr, &size, &str) != noErr || !str) {
        return {};
    }
    std::string out = cfstring_to_utf8(str);
    CFRelease(str);
    return out;
}

AudioDeviceID find_device_by_uid(const std::string& uid) {
    if (uid.empty() || uid == "default") return kAudioObjectUnknown;
    AudioObjectPropertyAddress addr{
        kAudioHardwarePropertyDevices,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain,
    };
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &addr, 0, nullptr, &size) != noErr ||
        size == 0) {
        return kAudioObjectUnknown;
    }
    std::vector<AudioDeviceID> devs(size / sizeof(AudioDeviceID));
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0, nullptr, &size, devs.data()) !=
        noErr) {
        return kAudioObjectUnknown;
    }
    for (AudioDeviceID dev : devs) {
        if (get_device_string_prop(dev, kAudioDevicePropertyDeviceUID) == uid) {
            return dev;
        }
    }
    return kAudioObjectUnknown;
}

class AudioOutputMacOS final : public IAudioOutput {
public:
    ~AudioOutputMacOS() override { stop(); }

    bool start(const std::string& device_id, AudioPullCallback pull_cb) override {
        stop();
        if (!pull_cb) return false;
        pull_cb_ = std::move(pull_cb);

        const AudioDeviceID target_dev = find_device_by_uid(device_id);
        const bool custom_dev = (target_dev != kAudioObjectUnknown);

        AudioComponentDescription desc{};
        desc.componentType = kAudioUnitType_Output;
        desc.componentSubType = custom_dev ? kAudioUnitSubType_HALOutput : kAudioUnitSubType_DefaultOutput;
        desc.componentManufacturer = kAudioUnitManufacturer_Apple;

        AudioComponent comp = AudioComponentFindNext(nullptr, &desc);
        if (!comp) return false;
        if (AudioComponentInstanceNew(comp, &unit_) != noErr || !unit_) {
            unit_ = nullptr;
            return false;
        }

        if (custom_dev) {
            AudioDeviceID dev = target_dev;
            if (AudioUnitSetProperty(unit_, kAudioOutputUnitProperty_CurrentDevice,
                                     kAudioUnitScope_Global, 0, &dev, sizeof(dev)) != noErr) {
                stop();
                return false;
            }
        }

        AudioStreamBasicDescription asbd{};
        asbd.mSampleRate = 48000.0;
        asbd.mFormatID = kAudioFormatLinearPCM;
        asbd.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
        asbd.mBytesPerPacket = 8;
        asbd.mFramesPerPacket = 1;
        asbd.mBytesPerFrame = 8;
        asbd.mChannelsPerFrame = 2;
        asbd.mBitsPerChannel = 32;

        if (AudioUnitSetProperty(unit_, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0,
                                 &asbd, sizeof(asbd)) != noErr) {
            stop();
            return false;
        }

        AURenderCallbackStruct cb{};
        cb.inputProc = &AudioOutputMacOS::render_callback;
        cb.inputProcRefCon = this;
        if (AudioUnitSetProperty(unit_, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0,
                                 &cb, sizeof(cb)) != noErr) {
            stop();
            return false;
        }

        if (AudioUnitInitialize(unit_) != noErr) {
            stop();
            return false;
        }
        if (AudioOutputUnitStart(unit_) != noErr) {
            stop();
            return false;
        }

        cur_gain_ = muted_.load(std::memory_order_relaxed) ? 0.0f : volume_.load(std::memory_order_relaxed);
        running_.store(true, std::memory_order_release);
        return true;
    }

    void stop() override {
        running_.store(false, std::memory_order_release);
        if (unit_) {
            AudioOutputUnitStop(unit_);
            AudioUnitUninitialize(unit_);
            AudioComponentInstanceDispose(unit_);
            unit_ = nullptr;
        }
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
    static OSStatus render_callback(void* refcon, AudioUnitRenderActionFlags* /*flags*/,
                                    const AudioTimeStamp* /*ts*/, UInt32 /*bus*/, UInt32 num_frames,
                                    AudioBufferList* io_data) {
        auto* self = static_cast<AudioOutputMacOS*>(refcon);
        if (!self || !io_data || io_data->mNumberBuffers == 0) return noErr;

        auto* out = static_cast<float*>(io_data->mBuffers[0].mData);
        if (!out) return noErr;
        const int frames = int(num_frames);

        if (!self->running_.load(std::memory_order_acquire) || !self->pull_cb_) {
            std::memset(out, 0, size_t(frames) * 2u * sizeof(float));
            return noErr;
        }

        const float target_gain = self->muted_.load(std::memory_order_relaxed)
                                      ? 0.0f
                                      : self->volume_.load(std::memory_order_relaxed);

        // Process in stack-allocated chunks (zero heap allocations in CoreAudio RT callback).
        constexpr int kChunk = 512;
        std::array<int16_t, kChunk * 2> pcm{};
        int offset = 0;
        float best_pl = -120.0f;
        float best_pr = -120.0f;
        while (offset < frames) {
            const int n = std::min(kChunk, frames - offset);
            const int got = self->pull_cb_(pcm.data(), n);
            if (got < n) {
                std::memset(pcm.data() + size_t(std::max(0, got)) * 2u, 0,
                            size_t(n - std::max(0, got)) * 2u * sizeof(int16_t));
            }
            float pl = -120.0f;
            float pr = -120.0f;
            audio_detail::process_pcm16_to_f32(pcm.data(), out + size_t(offset) * 2u, n, target_gain,
                                               self->cur_gain_, pl, pr);
            best_pl = std::max(best_pl, pl);
            best_pr = std::max(best_pr, pr);
            offset += n;
        }
        self->peak_l_.store(best_pl, std::memory_order_relaxed);
        self->peak_r_.store(best_pr, std::memory_order_relaxed);
        return noErr;
    }

    AudioUnit unit_ = nullptr;
    AudioPullCallback pull_cb_;
    std::atomic<bool> running_{false};
    std::atomic<float> volume_{1.0f};
    std::atomic<bool> muted_{false};
    std::atomic<float> peak_l_{-120.0f};
    std::atomic<float> peak_r_{-120.0f};
    float cur_gain_ = 1.0f;
};

}  // namespace

std::vector<LvmAudioDevice> IAudioOutput::list_output_devices() {
    std::vector<LvmAudioDevice> out;
    const AudioDeviceID def_id = get_default_output_device_id();

    AudioObjectPropertyAddress addr{
        kAudioHardwarePropertyDevices,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain,
    };
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &addr, 0, nullptr, &size) != noErr ||
        size == 0) {
        return out;
    }
    std::vector<AudioDeviceID> devs(size / sizeof(AudioDeviceID));
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0, nullptr, &size, devs.data()) !=
        noErr) {
        return out;
    }

    for (AudioDeviceID dev : devs) {
        int32_t channels = 0;
        if (!device_has_output_channels(dev, channels)) continue;

        LvmAudioDevice item{};
        const std::string uid = get_device_string_prop(dev, kAudioDevicePropertyDeviceUID);
        const std::string name = get_device_string_prop(dev, kAudioObjectPropertyName);
        detail::copy_cstr(item.id, uid);
        detail::copy_cstr(item.name, name.empty() ? uid : name);
        item.is_default = (dev == def_id) ? 1 : 0;

        Float64 rate = 48000.0;
        UInt32 rsize = sizeof(rate);
        AudioObjectPropertyAddress raddr{
            kAudioDevicePropertyNominalSampleRate,
            kAudioObjectPropertyScopeOutput,
            kAudioObjectPropertyElementMain,
        };
        AudioObjectGetPropertyData(dev, &raddr, 0, nullptr, &rsize, &rate);
        item.sample_rate = int32_t(rate);
        item.channels = channels;
        out.push_back(item);
    }
    return out;
}

std::unique_ptr<IAudioOutput> IAudioOutput::create() {
    return std::make_unique<AudioOutputMacOS>();
}

}  // namespace lvm
