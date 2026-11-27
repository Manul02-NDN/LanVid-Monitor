#include "audio/audio_output.hpp"

#include <windows.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <avrt.h>
#include <propkeydef.h>
#include <functiondiscoverykeys_devpkey.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <thread>
#include <vector>

#include "common/util.hpp"

namespace lvm {

namespace {

std::string wide_to_utf8(const wchar_t* w) {
    if (!w || !*w) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string out(size_t(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), out.data(), n);
    return out;
}

struct ComScope {
    bool ok = false;
    ComScope() {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ok = SUCCEEDED(hr);
    }
    ~ComScope() {
        if (ok) CoUninitialize();
    }
};

class AudioOutputWin32 final : public IAudioOutput {
public:
    ~AudioOutputWin32() override { stop(); }

    bool start(const std::string& device_id, AudioPullCallback pull_cb) override {
        stop();
        if (!pull_cb) return false;
        pull_cb_ = std::move(pull_cb);
        device_id_ = device_id;
        stop_flag_.store(false, std::memory_order_release);
        ready_state_.store(0, std::memory_order_release);

        thread_ = std::thread(&AudioOutputWin32::render_loop, this);
        // Wait briefly for WASAPI initialization outcome.
        for (int i = 0; i < 200; ++i) {
            const int st = ready_state_.load(std::memory_order_acquire);
            if (st != 0) break;
            Sleep(5);
        }
        if (ready_state_.load(std::memory_order_acquire) != 1) {
            stop();
            return false;
        }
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
        ComScope com;
        IMMDeviceEnumerator* enumerator = nullptr;
        IMMDevice* device = nullptr;
        IAudioClient* client = nullptr;
        IAudioRenderClient* render = nullptr;
        HANDLE evt = nullptr;
        HANDLE avrt_handle = nullptr;

        auto cleanup = [&]() {
            if (client) client->Stop();
            if (avrt_handle) AvRevertMmThreadCharacteristics(avrt_handle);
            if (evt) CloseHandle(evt);
            if (render) render->Release();
            if (client) client->Release();
            if (device) device->Release();
            if (enumerator) enumerator->Release();
            running_.store(false, std::memory_order_release);
        };

        HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                      __uuidof(IMMDeviceEnumerator),
                                      reinterpret_cast<void**>(&enumerator));
        if (FAILED(hr) || !enumerator) {
            ready_state_.store(-1, std::memory_order_release);
            cleanup();
            return;
        }

        if (!device_id_.empty() && device_id_ != "default") {
            const std::wstring wid = utf8_to_wide(device_id_);
            hr = enumerator->GetDevice(wid.c_str(), &device);
        } else {
            hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
        }
        if (FAILED(hr) || !device) {
            ready_state_.store(-1, std::memory_order_release);
            cleanup();
            return;
        }

        hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                              reinterpret_cast<void**>(&client));
        if (FAILED(hr) || !client) {
            ready_state_.store(-1, std::memory_order_release);
            cleanup();
            return;
        }

        WAVEFORMATEX wfx{};
        wfx.wFormatTag = WAVE_FORMAT_PCM;
        wfx.nChannels = 2;
        wfx.nSamplesPerSec = 48000;
        wfx.wBitsPerSample = 16;
        wfx.nBlockAlign = 4;
        wfx.nAvgBytesPerSec = 48000 * 4;

        constexpr DWORD kFlags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK |
                                 AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                 AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        const REFERENCE_TIME duration = 200000;  // 20 ms
        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, kFlags, duration, 0, &wfx, nullptr);
        if (FAILED(hr)) {
            ready_state_.store(-1, std::memory_order_release);
            cleanup();
            return;
        }

        evt = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!evt || FAILED(client->SetEventHandle(evt))) {
            ready_state_.store(-1, std::memory_order_release);
            cleanup();
            return;
        }

        UINT32 buf_frames = 0;
        if (FAILED(client->GetBufferSize(&buf_frames)) || buf_frames == 0) {
            ready_state_.store(-1, std::memory_order_release);
            cleanup();
            return;
        }

        hr = client->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(&render));
        if (FAILED(hr) || !render) {
            ready_state_.store(-1, std::memory_order_release);
            cleanup();
            return;
        }

        // Prime initial buffer with silence
        BYTE* data = nullptr;
        if (SUCCEEDED(render->GetBuffer(buf_frames, &data))) {
            std::memset(data, 0, size_t(buf_frames) * 4u);
            render->ReleaseBuffer(buf_frames, AUDCLNT_BUFFERFLAGS_SILENT);
        }

        if (FAILED(client->Start())) {
            ready_state_.store(-1, std::memory_order_release);
            cleanup();
            return;
        }

        DWORD task_idx = 0;
        avrt_handle = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task_idx);

        float cur_gain = muted_.load(std::memory_order_relaxed)
                             ? 0.0f
                             : volume_.load(std::memory_order_relaxed);
        running_.store(true, std::memory_order_release);
        ready_state_.store(1, std::memory_order_release);

        while (!stop_flag_.load(std::memory_order_acquire)) {
            const DWORD w = WaitForSingleObject(evt, 50);
            if (stop_flag_.load(std::memory_order_acquire)) break;
            if (w != WAIT_OBJECT_0 && w != WAIT_TIMEOUT) break;

            UINT32 padding = 0;
            if (FAILED(client->GetCurrentPadding(&padding))) break;
            if (padding >= buf_frames) continue;
            const UINT32 avail = buf_frames - padding;

            BYTE* out_bytes = nullptr;
            if (FAILED(render->GetBuffer(avail, &out_bytes)) || !out_bytes) continue;

            auto* pcm = reinterpret_cast<int16_t*>(out_bytes);
            const int got = pull_cb_ ? pull_cb_(pcm, int(avail)) : 0;
            if (got < int(avail)) {
                std::memset(pcm + size_t(std::max(0, got)) * 2u, 0,
                            size_t(int(avail) - std::max(0, got)) * 2u * sizeof(int16_t));
            }
            const float target = muted_.load(std::memory_order_relaxed)
                                     ? 0.0f
                                     : volume_.load(std::memory_order_relaxed);
            float pl = -120.0f;
            float pr = -120.0f;
            audio_detail::process_pcm16_inplace(pcm, int(avail), target, cur_gain, pl, pr);
            peak_l_.store(pl, std::memory_order_relaxed);
            peak_r_.store(pr, std::memory_order_relaxed);

            render->ReleaseBuffer(avail, 0);
        }

        cleanup();
    }

    std::string device_id_;
    AudioPullCallback pull_cb_;
    std::thread thread_;
    std::atomic<bool> stop_flag_{false};
    std::atomic<bool> running_{false};
    std::atomic<int> ready_state_{0};
    std::atomic<float> volume_{1.0f};
    std::atomic<bool> muted_{false};
    std::atomic<float> peak_l_{-120.0f};
    std::atomic<float> peak_r_{-120.0f};
};

}  // namespace

std::vector<LvmAudioDevice> IAudioOutput::list_output_devices() {
    std::vector<LvmAudioDevice> out;
    ComScope com;

    IMMDeviceEnumerator* enumerator = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator),
                                reinterpret_cast<void**>(&enumerator))) ||
        !enumerator) {
        return out;
    }

    std::string def_id;
    IMMDevice* def_dev = nullptr;
    if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &def_dev)) && def_dev) {
        LPWSTR wid = nullptr;
        if (SUCCEEDED(def_dev->GetId(&wid)) && wid) {
            def_id = wide_to_utf8(wid);
            CoTaskMemFree(wid);
        }
        def_dev->Release();
    }

    IMMDeviceCollection* col = nullptr;
    if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &col)) && col) {
        UINT count = 0;
        col->GetCount(&count);
        for (UINT i = 0; i < count; ++i) {
            IMMDevice* dev = nullptr;
            if (FAILED(col->Item(i, &dev)) || !dev) continue;

            LvmAudioDevice item{};
            LPWSTR wid = nullptr;
            if (SUCCEEDED(dev->GetId(&wid)) && wid) {
                detail::copy_cstr(item.id, wide_to_utf8(wid));
                CoTaskMemFree(wid);
            }
            IPropertyStore* props = nullptr;
            if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props)) && props) {
                PROPVARIANT pv;
                PropVariantInit(&pv);
                if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &pv)) &&
                    pv.vt == VT_LPWSTR && pv.pwszVal) {
                    detail::copy_cstr(item.name, wide_to_utf8(pv.pwszVal));
                }
                PropVariantClear(&pv);
                props->Release();
            }
            if (item.name[0] == '\0') detail::copy_cstr(item.name, item.id);
            item.is_default = (!def_id.empty() && def_id == item.id) ? 1 : 0;
            item.sample_rate = 48000;
            item.channels = 2;
            out.push_back(item);
            dev->Release();
        }
        col->Release();
    }
    enumerator->Release();
    return out;
}

std::unique_ptr<IAudioOutput> IAudioOutput::create() {
    return std::make_unique<AudioOutputWin32>();
}

}  // namespace lvm
