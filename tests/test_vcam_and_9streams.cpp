#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <lanvid/lanvid.hpp>

#include "lanvid_monitor/monitor_engine.hpp"
#include "vcam/vcam_color.hpp"
#include "vcam/vcam_registry.hpp"
#include "vcam/vcam_shm.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <dshow.h>
#include "vcam/vcam_clsid.hpp"
#endif

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                         \
    do {                                                                                    \
        if (!(cond)) {                                                                      \
            std::fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++g_failures;                                                                   \
        }                                                                                   \
    } while (0)

template <typename Pred>
bool wait_until(Pred&& pred, int timeout_ms) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return pred();
}

std::vector<uint8_t> make_solid_bgra(int w, int h, uint8_t b, uint8_t g, uint8_t r) {
    std::vector<uint8_t> out(size_t(w) * size_t(h) * 4u);
    for (size_t i = 0; i < size_t(w) * size_t(h); ++i) {
        out[i * 4 + 0] = b;
        out[i * 4 + 1] = g;
        out[i * 4 + 2] = r;
        out[i * 4 + 3] = 255;
    }
    return out;
}

// 1. Cross-platform test of BT.709 color converters, aspect scaler, Standby slate & VCamSharedBus
void test_vcam_color_and_shared_bus() {
    using namespace lvm::vcam;
    const int w = 320;
    const int h = 180;

    // Top half bright red (R=220, G=30, B=20), bottom half bright blue (R=20, G=50, B=220)
    std::vector<uint8_t> bgra(size_t(w) * size_t(h) * 4u);
    for (int y = 0; y < h; ++y) {
        const bool top = (y < h / 2);
        for (int x = 0; x < w; ++x) {
            uint8_t* p = bgra.data() + (size_t(y) * size_t(w) + size_t(x)) * 4u;
            p[0] = top ? 20 : 220;   // B
            p[1] = top ? 30 : 50;    // G
            p[2] = top ? 220 : 20;   // R
            p[3] = 255;
        }
    }

    std::vector<uint8_t> nv12(size_t(w) * size_t(h) * 3u / 2u);
    bgra_to_nv12_bt709(bgra.data(), w, h, w * 4, false, nv12.data(), w, h);

    // Top-down vs Bottom-up DirectShow RGB32 orientation verification
    std::vector<uint8_t> out_topdown(size_t(w) * size_t(h) * 4u);
    std::vector<uint8_t> out_bottomup(size_t(w) * size_t(h) * 4u);
    nv12_to_bgra_bt709(nv12.data(), w, h, out_topdown.data(), w * 4, false);
    nv12_to_bgra_bt709(nv12.data(), w, h, out_bottomup.data(), w * 4, true);

    // Row 10 in top-down must be Red (R > 180, B < 60)
    const uint8_t* td_top = out_topdown.data() + (10u * size_t(w) + 10u) * 4u;
    CHECK(td_top[2] > 180 && td_top[0] < 60);
    // In DirectShow bottom-up (biHeight > 0), row 0 in memory is the BOTTOM of the image (Blue: B > 180, R < 60)!
    const uint8_t* bu_row0 = out_bottomup.data() + (10u * size_t(w) + 10u) * 4u;
    CHECK(bu_row0[0] > 180 && bu_row0[2] < 60);

    // YUY2 conversion check
    std::vector<uint8_t> yuy2(size_t(w) * size_t(h) * 2u);
    nv12_to_yuy2(nv12.data(), w, h, yuy2.data(), w * 2);
    CHECK(yuy2[0] == nv12[0]);
    CHECK(yuy2[2] == nv12[1]);

    // Aspect-preserving NV12 scale check (320x180 -> 640x360)
    std::vector<uint8_t> scaled(640u * 360u * 3u / 2u);
    scale_nv12_aspect(nv12.data(), w, h, scaled.data(), 640, 360);
    std::vector<uint8_t> scaled_bgra(640u * 360u * 4u);
    nv12_to_bgra_bt709(scaled.data(), 640, 360, scaled_bgra.data(), 640 * 4, false);
    const uint8_t* sc_top = scaled_bgra.data() + (20u * 640u + 20u) * 4u;
    CHECK(sc_top[2] > 180 && sc_top[0] < 60);

    // Standby slate check
    std::vector<uint8_t> standby(size_t(w) * size_t(h) * 3u / 2u, 0);
    render_standby_nv12(standby.data(), w, h, 0);
    CHECK(standby[0] >= 16 && standby[0] <= 45);

    // Lock-free VCamSharedBus writer <-> reader round-trip + demand-gated reader count
    char tag[64]{};
    std::snprintf(tag, sizeof(tag), "ctest_%u", unsigned(shm_detail::self_pid()));
    VCamSharedBus writer;
    VCamSharedBus reader;
    CHECK(writer.open(0, true, tag));
    writer.update_writer_status(true, true, uint32_t(w), uint32_t(h), 60, 1, "UnitTestCam");
    CHECK(writer.active_reader_count() == 0u);

    CHECK(reader.open(0, false, tag));
    reader.register_reader();
    CHECK(writer.active_reader_count() == 1u);

    CHECK(writer.publish_nv12_frame(nv12.data(), uint32_t(w), uint32_t(h), 123456ull));
    std::vector<uint8_t> rx_nv12(kVCamMaxNv12Bytes);
    uint32_t rw = 0, rh = 0;
    uint64_t rseq = 0, rts = 0;
    CHECK(reader.read_latest_nv12(rx_nv12.data(), rw, rh, rseq, rts));
    CHECK(rw == uint32_t(w) && rh == uint32_t(h));
    CHECK(rseq == 1ull && rts == 123456ull);
    CHECK(std::memcmp(rx_nv12.data(), nv12.data(), nv12.size()) == 0);

    reader.unregister_reader();
    CHECK(writer.active_reader_count() == 0u);
    reader.close();
    writer.close(true);
    std::printf("[ok] test_vcam_color_and_shared_bus passed\n");
}

// 2. Cross-platform 9-Stream Concurrent Multiview Reception Test
void test_9stream_parallel_multiview() {
    static constexpr size_t kNumStreams = 9;

    lvm::Monitor mon;
    LvmConfig cfg = lvm::Monitor::default_config();
    cfg.mode = LVM_MODE_MULTI_SOURCE_DEMUX;
    cfg.video_port = 0;
    cfg.tally_port = 0;
    cfg.allow_ephemeral_port = 1;
    cfg.enable_discovery = 0;
    cfg.enable_mdns = 0;
    cfg.enable_tally = 0;
    cfg.enable_audio_output = 0;
    cfg.max_slots = 16;
    cfg.output_format = LVM_PIXEL_BGRA8888;
    std::snprintf(cfg.config_path, sizeof(cfg.config_path), "none");

    CHECK(mon.start(cfg) == LVM_OK);
    CHECK(mon.set_multiview_enabled(true) == LVM_OK);
    const uint16_t port = mon.telemetry().bound_video_port;
    CHECK(port > 0);

    const int w = 160;
    const int h = 90;
    std::array<std::unique_ptr<lanvid::Sender>, kNumStreams> senders;
    std::array<std::vector<uint8_t>, kNumStreams> frames;
    for (size_t i = 0; i < kNumStreams; ++i) {
        senders[i] = std::make_unique<lanvid::Sender>();
        auto scfg = lanvid::Sender::default_config("127.0.0.1", port);
        scfg.width = w;
        scfg.height = h;
        scfg.fps = 30.0;
        scfg.quality = 90;
        scfg.codec = LV_CODEC_LANVID_DCT;
        CHECK(senders[i]->start(scfg).is_ok());
        const uint8_t r_sig = static_cast<uint8_t>(25 + i * 24);
        const uint8_t g_sig = static_cast<uint8_t>(220 - i * 18);
        const uint8_t b_sig = static_cast<uint8_t>(40 + (i % 3) * 70);
        frames[i] = make_solid_bgra(w, h, b_sig, g_sig, r_sig);
    }

    std::atomic<bool> stop_tx{false};
    std::thread tx_worker([&]() {
        while (!stop_tx.load(std::memory_order_acquire)) {
            for (size_t i = 0; i < kNumStreams; ++i) {
                senders[i]->push_frame(frames[i].data(), w, h);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
    });

    // Wait until all 9 distinct streams are simultaneously online AND decoded into their per-slot mailboxes!
    const bool all_9_decoded = wait_until([&]() {
        const auto srcs = mon.list_sources();
        if (srcs.size() < kNumStreams) return false;
        size_t decoded_slots = 0;
        for (const auto& s : srcs) {
            if (!s.online) continue;
            auto fg = mon.acquire_source_frame(s.source_id, 0);
            if (fg && fg.view().width == w && fg.view().height == h && fg.view().data != nullptr) {
                ++decoded_slots;
            }
        }
        return decoded_slots >= kNumStreams;
    }, 6000);

    stop_tx.store(true, std::memory_order_release);
    tx_worker.join();
    for (auto& s : senders) s->stop();

    CHECK(all_9_decoded);

    // Verify all 9 simultaneous streams have distinct color signatures (zero cross-slot bleed!)
    std::vector<int> red_channels;
    for (const auto& s : mon.list_sources()) {
        auto fg = mon.acquire_source_frame(s.source_id, 0);
        if (!fg) continue;
        const uint8_t* mid = fg.view().data + (size_t(h / 2) * size_t(w) + size_t(w / 2)) * 4u;
        red_channels.push_back(int(mid[2]));
    }
    CHECK(red_channels.size() == kNumStreams);
    std::sort(red_channels.begin(), red_channels.end());
    for (size_t i = 1; i < red_channels.size(); ++i) {
        // Adjacent signatures differ by ~24 levels; DCT quant error is <= 3 levels
        CHECK(std::abs(red_channels[i] - red_channels[i - 1]) >= 12);
    }

    mon.stop();
    std::printf("[ok] test_9stream_parallel_multiview passed (9/9 concurrent streams decoded)\n");
}

#if defined(_WIN32)

// Minimal in-process DirectShow IMemInputPin sink for end-to-end verification of LanVidVirtualCam.dll
class TestCaptureSinkPin final : public IPin, public IMemInputPin {
public:
    explicit TestCaptureSinkPin(const GUID& required_subtype)
        : req_subtype_(required_subtype) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IPin)) {
            *ppv = static_cast<IPin*>(this);
            AddRef();
            return S_OK;
        }
        if (IsEqualIID(riid, IID_IMemInputPin)) {
            *ppv = static_cast<IMemInputPin*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++refs_); }
    ULONG STDMETHODCALLTYPE Release() override {
        const long r = --refs_;
        if (r == 0) delete this;
        return static_cast<ULONG>(r);
    }

    // IPin
    HRESULT STDMETHODCALLTYPE Connect(IPin*, const AM_MEDIA_TYPE*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE ReceiveConnection(IPin* pConnector, const AM_MEDIA_TYPE* pmt) override {
        if (!pConnector || !pmt) return E_POINTER;
        if (!IsEqualGUID(pmt->majortype, MEDIATYPE_Video)) return VFW_E_TYPE_NOT_ACCEPTED;
        if (!IsEqualGUID(req_subtype_, GUID_NULL) && !IsEqualGUID(pmt->subtype, req_subtype_)) {
            return VFW_E_TYPE_NOT_ACCEPTED;
        }
        std::lock_guard<std::mutex> lk(mu_);
        if (peer_) return VFW_E_ALREADY_CONNECTED;
        peer_ = pConnector;
        peer_->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Disconnect() override {
        std::lock_guard<std::mutex> lk(mu_);
        if (alloc_) { alloc_->Release(); alloc_ = nullptr; }
        if (peer_) { peer_->Release(); peer_ = nullptr; }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ConnectedTo(IPin** pPin) override {
        if (!pPin) return E_POINTER;
        std::lock_guard<std::mutex> lk(mu_);
        if (!peer_) { *pPin = nullptr; return VFW_E_NOT_CONNECTED; }
        *pPin = peer_;
        peer_->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ConnectionMediaType(AM_MEDIA_TYPE*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE QueryPinInfo(PIN_INFO* pInfo) override {
        if (!pInfo) return E_POINTER;
        std::memset(pInfo, 0, sizeof(*pInfo));
        pInfo->dir = PINDIR_INPUT;
        std::wcsncpy(pInfo->achName, L"SinkIn", MAX_PIN_NAME - 1);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE QueryDirection(PIN_DIRECTION* pPinDir) override {
        if (!pPinDir) return E_POINTER;
        *pPinDir = PINDIR_INPUT;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE QueryId(LPWSTR* Id) override {
        if (!Id) return E_POINTER;
        auto* s = static_cast<wchar_t*>(::CoTaskMemAlloc(16));
        if (!s) return E_OUTOFMEMORY;
        std::wcscpy(s, L"In");
        *Id = s;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE QueryAccept(const AM_MEDIA_TYPE* pmt) override {
        if (!pmt || !IsEqualGUID(pmt->majortype, MEDIATYPE_Video)) return S_FALSE;
        if (!IsEqualGUID(req_subtype_, GUID_NULL) && !IsEqualGUID(pmt->subtype, req_subtype_)) return S_FALSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE EnumMediaTypes(IEnumMediaTypes**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE QueryInternalConnections(IPin**, ULONG*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EndOfStream() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE BeginFlush() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE EndFlush() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE NewSegment(REFERENCE_TIME, REFERENCE_TIME, double) override { return S_OK; }

    // IMemInputPin
    HRESULT STDMETHODCALLTYPE GetAllocator(IMemAllocator** ppAllocator) override {
        if (!ppAllocator) return E_POINTER;
        std::lock_guard<std::mutex> lk(mu_);
        if (!alloc_) {
            const HRESULT hr = ::CoCreateInstance(CLSID_MemoryAllocator, nullptr, CLSCTX_INPROC_SERVER,
                                                  IID_IMemAllocator, reinterpret_cast<void**>(&alloc_));
            if (FAILED(hr) || !alloc_) return VFW_E_NO_ALLOCATOR;
        }
        *ppAllocator = alloc_;
        alloc_->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE NotifyAllocator(IMemAllocator* pAllocator, BOOL) override {
        if (!pAllocator) return E_POINTER;
        std::lock_guard<std::mutex> lk(mu_);
        pAllocator->AddRef();
        if (alloc_) alloc_->Release();
        alloc_ = pAllocator;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetAllocatorRequirements(ALLOCATOR_PROPERTIES*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Receive(IMediaSample* pSample) override {
        if (!pSample) return E_POINTER;
        BYTE* ptr = nullptr;
        const long len = pSample->GetActualDataLength();
        if (SUCCEEDED(pSample->GetPointer(&ptr)) && ptr && len > 0) {
            std::lock_guard<std::mutex> lk(sample_mu_);
            last_sample_.assign(ptr, ptr + size_t(len));
            received_count_.fetch_add(1, std::memory_order_release);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ReceiveMultiple(IMediaSample** pSamples, long nSamples, long* nProcessed) override {
        long proc = 0;
        for (long i = 0; i < nSamples; ++i) {
            if (SUCCEEDED(Receive(pSamples[i]))) ++proc;
        }
        if (nProcessed) *nProcessed = proc;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ReceiveCanBlock() override { return S_FALSE; }

    int received_count() const noexcept { return received_count_.load(std::memory_order_acquire); }
    std::vector<uint8_t> copy_last_sample() const {
        std::lock_guard<std::mutex> lk(sample_mu_);
        return last_sample_;
    }

private:
    std::atomic<long> refs_{1};
    GUID req_subtype_{};
    std::mutex mu_;
    IPin* peer_ = nullptr;
    IMemAllocator* alloc_ = nullptr;
    mutable std::mutex sample_mu_;
    std::vector<uint8_t> last_sample_;
    std::atomic<int> received_count_{0};
};

void test_win32_directshow_virtual_camera_e2e() {
    using namespace lvm::vcam;
    const HRESULT hr_co = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool need_uninit = (hr_co == S_OK || hr_co == S_FALSE);

    // Use Slot 9 (index 8) and save/restore any pre-existing user registration state & DLL path on exit
    static constexpr uint32_t kTestSlot = 8u;
    std::string prev_friendly;
    const bool was_registered = is_virtual_camera_slot_registered(kTestSlot, &prev_friendly);
    std::string prev_inproc_dll;
    std::wstring prev_inproc_dll_w;
    {
        HKEY hk = nullptr;
        if (::RegOpenKeyExW(HKEY_CURRENT_USER,
                            L"Software\\Classes\\CLSID\\{B4C8E310-7A2D-4F91-9E52-3D6A1C8F4B01}\\InprocServer32",
                            0, KEY_READ, &hk) == ERROR_SUCCESS) {
            wchar_t val[MAX_PATH * 2]{};
            DWORD cb = sizeof(val) - sizeof(wchar_t);
            DWORD tp = 0;
            if (::RegQueryValueExW(hk, nullptr, nullptr, &tp, reinterpret_cast<BYTE*>(val), &cb) == ERROR_SUCCESS &&
                tp == REG_SZ && val[0] != L'\0') {
                prev_inproc_dll_w = val;
                const int n = ::WideCharToMultiByte(CP_UTF8, 0, val, -1, nullptr, 0, nullptr, nullptr);
                if (n > 1) {
                    prev_inproc_dll.resize(size_t(n - 1));
                    ::WideCharToMultiByte(CP_UTF8, 0, val, -1, prev_inproc_dll.data(), n, nullptr, nullptr);
                }
            }
            ::RegCloseKey(hk);
        }
    }
    struct RestoreGuard {
        bool was_reg;
        std::string prev_name;
        std::string prev_dll;
        std::wstring prev_dll_w;
        ~RestoreGuard() {
            if (!prev_dll.empty() && !prev_dll_w.empty()) {
                if (::GetFileAttributesW(prev_dll_w.c_str()) != INVALID_FILE_ATTRIBUTES) {
                    (void)ensure_vcam_com_server_registered(prev_dll);
                }
            }
            if (was_reg) {
                std::string cam_part;
                const auto lp = prev_name.find('(');
                const auto rp = prev_name.rfind(')');
                if (lp != std::string::npos && rp != std::string::npos && rp > lp + 1) {
                    cam_part = prev_name.substr(lp + 1, rp - lp - 1);
                }
                (void)set_virtual_camera_slot_registered(kTestSlot, true, cam_part);
            } else {
                (void)set_virtual_camera_slot_registered(kTestSlot, false);
            }
        }
    } restore_guard{was_registered, prev_friendly, prev_inproc_dll, prev_inproc_dll_w};

    CHECK(is_virtual_camera_driver_available());
    CHECK(ensure_vcam_com_server_registered());
    CHECK(set_virtual_camera_slot_registered(kTestSlot, true, "OBS Test Feed"));
    CHECK(is_virtual_camera_slot_registered(kTestSlot));

    // Publish a live green 1280x720 NV12 frame into `Local\LanVidVCamShm_9`
    VCamSharedBus bus;
    CHECK(bus.open(kTestSlot, true));
    bus.update_writer_status(true, true, 1280, 720, 60, 1, "OBS Test Feed");
    const auto green_bgra = make_solid_bgra(1280, 720, 20, 210, 30);
    std::vector<uint8_t> green_nv12(1280u * 720u * 3u / 2u);
    bgra_to_nv12_bt709(green_bgra.data(), 1280, 720, 1280 * 4, false, green_nv12.data(), 1280, 720);
    CHECK(bus.publish_nv12_frame(green_nv12.data(), 1280, 720));

    // Enumerate system Video Capture Devices via `ICreateDevEnum` (identical to OBS Studio win-dshow!)
    auto find_moniker_in_os = [&](IBaseFilter** out_filter) -> bool {
        if (out_filter) *out_filter = nullptr;
        ICreateDevEnum* dev_enum = nullptr;
        if (FAILED(::CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_ICreateDevEnum, reinterpret_cast<void**>(&dev_enum))) ||
            !dev_enum) {
            return false;
        }
        IEnumMoniker* enum_mon = nullptr;
        const HRESULT hr_e = dev_enum->CreateClassEnumerator(kGuidVideoInputDeviceCategory, &enum_mon, 0);
        dev_enum->Release();
        if (hr_e != S_OK || !enum_mon) return false;

        bool found = false;
        IMoniker* mon = nullptr;
        while (enum_mon->Next(1, &mon, nullptr) == S_OK && mon) {
            IPropertyBag* bag = nullptr;
            if (SUCCEEDED(mon->BindToStorage(nullptr, nullptr, IID_IPropertyBag,
                                             reinterpret_cast<void**>(&bag))) && bag) {
                VARIANT var_name{};
                ::VariantInit(&var_name);
                if (SUCCEEDED(bag->Read(L"FriendlyName", &var_name, nullptr)) &&
                    var_name.vt == VT_BSTR && var_name.bstrVal != nullptr) {
                    if (std::wcsstr(var_name.bstrVal, L"LanVid Cam 9 (OBS Test Feed)") != nullptr) {
                        found = true;
                        if (out_filter) {
                            (void)mon->BindToObject(nullptr, nullptr, IID_IBaseFilter,
                                                    reinterpret_cast<void**>(out_filter));
                        }
                    }
                }
                ::VariantClear(&var_name);
                bag->Release();
            }
            mon->Release();
            if (found) break;
        }
        enum_mon->Release();
        return found;
    };

    IBaseFilter* filter = nullptr;
    CHECK(find_moniker_in_os(&filter));
    CHECK(filter != nullptr);

    if (filter) {
        IPin* cap_pin = nullptr;
        CHECK(SUCCEEDED(filter->FindPin(L"Capture", &cap_pin)) && cap_pin != nullptr);

        if (cap_pin) {
            // Verify PIN_CATEGORY_CAPTURE (mandatory for OBS win-dshow & Chromium)
            IKsPropertySet* ks = nullptr;
            CHECK(SUCCEEDED(cap_pin->QueryInterface(IID_IKsPropertySet, reinterpret_cast<void**>(&ks))) && ks);
            if (ks) {
                GUID cat{};
                DWORD ret = 0;
                CHECK(SUCCEEDED(ks->Get(AMPROPSETID_Pin, AMPROPERTY_PIN_CATEGORY,
                                        nullptr, 0, &cat, sizeof(cat), &ret)));
                CHECK(IsEqualGUID(cat, PIN_CATEGORY_CAPTURE) != 0);
                ks->Release();
            }

            // Verify IAMStreamConfig capability matrix
            IAMStreamConfig* sc = nullptr;
            CHECK(SUCCEEDED(cap_pin->QueryInterface(IID_IAMStreamConfig, reinterpret_cast<void**>(&sc))) && sc);
            if (sc) {
                int cap_cnt = 0, cap_sz = 0;
                CHECK(SUCCEEDED(sc->GetNumberOfCapabilities(&cap_cnt, &cap_sz)));
                CHECK(cap_cnt >= 24 && cap_sz == int(sizeof(VIDEO_STREAM_CONFIG_CAPS)));
                sc->Release();
            }

            // Test live capture across all 3 studio subtypes: NV12, YUY2, and RGB32!
            constexpr GUID kSubNV12 = {0x3231564E, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};
            constexpr GUID kSubYUY2 = {0x32595559, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};
            constexpr GUID kSubRGB  = {0xE436EB7E, 0x524F, 0x11CE, {0x9F, 0x53, 0x00, 0x20, 0xAF, 0x0B, 0xA7, 0x70}};
            const GUID subtypes[3]  = {kSubNV12, kSubYUY2, kSubRGB};
            const size_t expected_sz[3] = {1280u * 720u * 3u / 2u, 1280u * 720u * 2u, 1280u * 720u * 4u};

            for (int fi = 0; fi < 3; ++fi) {
                auto* sink = new TestCaptureSinkPin(subtypes[fi]);
                AM_MEDIA_TYPE partial{};
                partial.majortype = MEDIATYPE_Video;
                partial.subtype   = subtypes[fi];

                CHECK(SUCCEEDED(cap_pin->Connect(sink, &partial)));
                CHECK(SUCCEEDED(filter->Pause()));
                FILTER_STATE fst = State_Stopped;
                CHECK(filter->GetState(0, &fst) == VFW_S_CANT_CUE && fst == State_Paused);
                CHECK(SUCCEEDED(filter->Run(0)));

                const bool got_frames = wait_until([&]() {
                    bus.update_writer_status(true, true, 1280, 720, 60, 1, "OBS Test Feed");
                    return sink->received_count() >= 3 && bus.active_reader_count() >= 1u;
                }, 1500);
                CHECK(got_frames);

                const auto sample_bytes = sink->copy_last_sample();
                CHECK(sample_bytes.size() == expected_sz[fi]);
                if (fi == 2 && sample_bytes.size() == expected_sz[2]) {
                    // RGB32 green pixel check (G > 180, R < 60, B < 60, A == 255)
                    CHECK(sample_bytes[1] > 180 && sample_bytes[0] < 60 && sample_bytes[2] < 60 && sample_bytes[3] == 255);
                }

                CHECK(SUCCEEDED(filter->Stop()));
                CHECK(SUCCEEDED(cap_pin->Disconnect()));
                CHECK(SUCCEEDED(sink->Disconnect()));
                sink->Release();
            }

            cap_pin->Release();
        }
        filter->Release();
    }

    // Disabling the slot must immediately remove it from OS VideoInputDeviceCategory enumeration!
    CHECK(set_virtual_camera_slot_registered(kTestSlot, false));
    CHECK(!find_moniker_in_os(nullptr));

    bus.close();
    if (need_uninit) ::CoUninitialize();
    std::printf("[ok] test_win32_directshow_virtual_camera_e2e passed (ICreateDevEnum + NV12/YUY2/RGB32)\n");
}
#endif

}  // namespace

int main() {
    test_vcam_color_and_shared_bus();
    test_9stream_parallel_multiview();
#if defined(_WIN32)
    test_win32_directshow_virtual_camera_e2e();
#endif
    if (g_failures != 0) {
        std::fprintf(stderr, "FAILED: %d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("ALL VCAM & 9-STREAM MULTIVIEW TESTS PASSED\n");
    return 0;
}
