// LanVidVirtualCam.dll — 64-bit Windows DirectShow Virtual Camera Source Filter (Slots 1..9)
// 100% proprietary user-mode COM filter exposing up to 9 independent physical-grade video capture
// devices ("LanVid Cam 1..9") in CLSID_VideoInputDeviceCategory for OBS Studio ("Пристрій захоплення відео"),
// Zoom, Microsoft Teams, Discord, Chrome/Edge WebRTC, vMix, VLC, and FFmpeg.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <dshow.h>
#include <dvdmedia.h>
#include <d3d9.h>
#include <dxva2api.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <vector>

#include "vcam/vcam_clsid.hpp"
#include "vcam/vcam_color.hpp"
#include "vcam/vcam_shm.hpp"

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace {

using namespace lvm::vcam;

// Explicit FOURCC Media Subtype GUIDs (immune to missing MinGW/SDK strmiids entries)
constexpr GUID kMediaSubtypeNV12 = {
    0x3231564E, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};
constexpr GUID kMediaSubtypeYUY2 = {
    0x32595559, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};
constexpr GUID kMediaSubtypeRGB32 = {
    0xE436EB7E, 0x524F, 0x11CE, {0x9F, 0x53, 0x00, 0x20, 0xAF, 0x0B, 0xA7, 0x70}};

constexpr DWORD kKsPropertySupportGet = 0x00000001;
constexpr DWORD kFourccNV12           = 0x3231564Eu;  // 'NV12'
constexpr DWORD kFourccYUY2           = 0x32595559u;  // 'YUY2'

HMODULE g_hmodule = nullptr;
std::atomic<long> g_com_objects{0};
std::atomic<long> g_server_locks{0};
std::array<std::atomic<int>, kMaxVirtualCameras> g_proc_slot_pins{};

enum class PixFmt : uint8_t {
    NV12  = 0,
    YUY2  = 1,
    RGB32 = 2,
};

uint8_t detect_is_obs_process_once() noexcept {
    static const uint8_t cached = []() -> uint8_t {
        wchar_t path[MAX_PATH]{};
        const DWORD len = ::GetModuleFileNameW(nullptr, path, MAX_PATH);
        if (len == 0 || len >= MAX_PATH) return 0u;
        const wchar_t* base = path;
        for (const wchar_t* p = path; *p; ++p) {
            if (*p == L'\\' || *p == L'/') base = p + 1;
        }
        return (_wcsicmp(base, L"obs64.exe") == 0 || _wcsicmp(base, L"obs32.exe") == 0) ? 1u : 0u;
    }();
    return cached;
}

struct VideoModeSpec {
    int            width;
    int            height;
    REFERENCE_TIME avg_time_100ns;  // 10,000,000 / fps (e.g. 166667 = 60fps, 333333 = 30fps)
    PixFmt         fmt;
    bool           rgb32_bottom_up;  // True when RGB32 biHeight > 0
    bool           use_vih2 = true;  // True = preferred FORMAT_VideoInfo2 with BT.709 16..235 DXVA2_ExtendedFormat
};

size_t calc_image_bytes(int w, int h, PixFmt fmt) noexcept {
    switch (fmt) {
        case PixFmt::NV12:  return size_t(w) * size_t(h) * 3u / 2u;
        case PixFmt::YUY2:  return size_t(w) * size_t(h) * 2u;
        case PixFmt::RGB32: return size_t(w) * size_t(h) * 4u;
    }
    return size_t(w) * size_t(h) * 3u / 2u;
}

GUID subtype_for_fmt(PixFmt fmt) noexcept {
    switch (fmt) {
        case PixFmt::NV12:  return kMediaSubtypeNV12;
        case PixFmt::YUY2:  return kMediaSubtypeYUY2;
        case PixFmt::RGB32: return kMediaSubtypeRGB32;
    }
    return kMediaSubtypeNV12;
}

void free_media_type_fields(AM_MEDIA_TYPE& mt) noexcept {
    if (mt.cbFormat != 0 && mt.pbFormat != nullptr) {
        ::CoTaskMemFree(mt.pbFormat);
        mt.pbFormat = nullptr;
        mt.cbFormat = 0;
    }
    if (mt.pUnk != nullptr) {
        mt.pUnk->Release();
        mt.pUnk = nullptr;
    }
}

void delete_media_type_ptr(AM_MEDIA_TYPE* pmt) noexcept {
    if (!pmt) return;
    free_media_type_fields(*pmt);
    ::CoTaskMemFree(pmt);
}

void fill_bmi_header(BITMAPINFOHEADER& bmi, const VideoModeSpec& spec, size_t img_bytes) noexcept {
    bmi.biSize      = sizeof(BITMAPINFOHEADER);
    bmi.biWidth     = spec.width;
    bmi.biPlanes    = 1;
    bmi.biSizeImage = static_cast<DWORD>(img_bytes);
    if (spec.fmt == PixFmt::NV12) {
        bmi.biHeight      = spec.height;
        bmi.biBitCount    = 12;
        bmi.biCompression = kFourccNV12;
    } else if (spec.fmt == PixFmt::YUY2) {
        bmi.biHeight      = spec.height;
        bmi.biBitCount    = 16;
        bmi.biCompression = kFourccYUY2;
    } else {
        bmi.biHeight      = spec.rgb32_bottom_up ? spec.height : -spec.height;
        bmi.biBitCount    = 32;
        bmi.biCompression = BI_RGB;
    }
}

bool fill_media_type_from_spec(AM_MEDIA_TYPE& out, const VideoModeSpec& spec) noexcept {
    std::memset(&out, 0, sizeof(out));
    const size_t img_bytes = calc_image_bytes(spec.width, spec.height, spec.fmt);
    const REFERENCE_TIME avg_time = (spec.avg_time_100ns >= 100000) ? spec.avg_time_100ns : 166667;
    const DWORD bit_rate = static_cast<DWORD>(
        (uint64_t(img_bytes) * 8ull * 10'000'000ull) / uint64_t(avg_time));

    out.majortype            = MEDIATYPE_Video;
    out.subtype              = subtype_for_fmt(spec.fmt);
    out.bFixedSizeSamples    = TRUE;
    out.bTemporalCompression = FALSE;
    out.lSampleSize          = static_cast<ULONG>(img_bytes);
    out.pUnk                 = nullptr;

    if (spec.use_vih2) {
        auto* vih2 = static_cast<VIDEOINFOHEADER2*>(::CoTaskMemAlloc(sizeof(VIDEOINFOHEADER2)));
        if (!vih2) return false;
        std::memset(vih2, 0, sizeof(VIDEOINFOHEADER2));
        vih2->rcSource           = RECT{0, 0, spec.width, spec.height};
        vih2->rcTarget           = RECT{0, 0, spec.width, spec.height};
        vih2->AvgTimePerFrame    = avg_time;
        vih2->dwBitRate          = bit_rate;
        vih2->dwInterlaceFlags   = 0;
        vih2->dwPictAspectRatioX = static_cast<DWORD>(spec.width);
        vih2->dwPictAspectRatioY = static_cast<DWORD>(spec.height);

        DXVA2_ExtendedFormat ext{};
        ext.SampleFormat           = DXVA2_SampleProgressiveFrame;
        ext.VideoChromaSubsampling = DXVA2_VideoChromaSubsampling_MPEG2;
        ext.NominalRange           = (spec.fmt == PixFmt::RGB32) ? DXVA2_NominalRange_0_255
                                                                 : DXVA2_NominalRange_16_235;
        ext.VideoTransferMatrix    = DXVA2_VideoTransferMatrix_BT709;
        ext.VideoPrimaries         = DXVA2_VideoPrimaries_BT709;
        ext.VideoTransferFunction  = DXVA2_VideoTransFunc_709;
        vih2->dwControlFlags = (ext.value & 0xFFFFFF00u) | AMCONTROL_USED | AMCONTROL_COLORINFO_PRESENT;

        fill_bmi_header(vih2->bmiHeader, spec, img_bytes);
        out.formattype = FORMAT_VideoInfo2;
        out.cbFormat   = sizeof(VIDEOINFOHEADER2);
        out.pbFormat   = reinterpret_cast<BYTE*>(vih2);
        return true;
    }

    auto* vih = static_cast<VIDEOINFOHEADER*>(::CoTaskMemAlloc(sizeof(VIDEOINFOHEADER)));
    if (!vih) return false;
    std::memset(vih, 0, sizeof(VIDEOINFOHEADER));
    vih->rcSource        = RECT{0, 0, spec.width, spec.height};
    vih->rcTarget        = RECT{0, 0, spec.width, spec.height};
    vih->AvgTimePerFrame = avg_time;
    vih->dwBitRate       = bit_rate;
    fill_bmi_header(vih->bmiHeader, spec, img_bytes);

    out.formattype = FORMAT_VideoInfo;
    out.cbFormat   = sizeof(VIDEOINFOHEADER);
    out.pbFormat   = reinterpret_cast<BYTE*>(vih);
    return true;
}

AM_MEDIA_TYPE* alloc_media_type_from_spec(const VideoModeSpec& spec) noexcept {
    auto* pmt = static_cast<AM_MEDIA_TYPE*>(::CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE)));
    if (!pmt) return nullptr;
    if (!fill_media_type_from_spec(*pmt, spec)) {
        ::CoTaskMemFree(pmt);
        return nullptr;
    }
    return pmt;
}

bool copy_media_type_fields(AM_MEDIA_TYPE& dst, const AM_MEDIA_TYPE& src) noexcept {
    dst          = src;
    dst.pUnk     = nullptr;
    dst.pbFormat = nullptr;
    dst.cbFormat = 0;
    if (src.cbFormat > 0 && src.pbFormat != nullptr) {
        dst.pbFormat = static_cast<BYTE*>(::CoTaskMemAlloc(src.cbFormat));
        if (!dst.pbFormat) return false;
        std::memcpy(dst.pbFormat, src.pbFormat, src.cbFormat);
        dst.cbFormat = src.cbFormat;
    }
    if (src.pUnk != nullptr) {
        dst.pUnk = src.pUnk;
        dst.pUnk->AddRef();
    }
    return true;
}

bool parse_media_type_to_spec(const AM_MEDIA_TYPE* pmt, VideoModeSpec& out) noexcept {
    if (!pmt) return false;
    if (!IsEqualGUID(pmt->majortype, MEDIATYPE_Video)) return false;

    PixFmt fmt = PixFmt::NV12;
    if (IsEqualGUID(pmt->subtype, kMediaSubtypeNV12)) {
        fmt = PixFmt::NV12;
    } else if (IsEqualGUID(pmt->subtype, kMediaSubtypeYUY2)) {
        fmt = PixFmt::YUY2;
    } else if (IsEqualGUID(pmt->subtype, kMediaSubtypeRGB32)) {
        fmt = PixFmt::RGB32;
    } else {
        return false;
    }

    int w = 0;
    int raw_h = 0;
    REFERENCE_TIME avg_t = 0;
    DWORD comp = 0;
    WORD bits  = 0;

    if (IsEqualGUID(pmt->formattype, FORMAT_VideoInfo) &&
        pmt->pbFormat && pmt->cbFormat >= sizeof(VIDEOINFOHEADER)) {
        const auto* vih = reinterpret_cast<const VIDEOINFOHEADER*>(pmt->pbFormat);
        w     = vih->bmiHeader.biWidth;
        raw_h = vih->bmiHeader.biHeight;
        avg_t = vih->AvgTimePerFrame;
        comp  = vih->bmiHeader.biCompression;
        bits  = vih->bmiHeader.biBitCount;
    } else if (IsEqualGUID(pmt->formattype, FORMAT_VideoInfo2) &&
               pmt->pbFormat && pmt->cbFormat >= sizeof(VIDEOINFOHEADER2)) {
        const auto* vih2 = reinterpret_cast<const VIDEOINFOHEADER2*>(pmt->pbFormat);
        w     = vih2->bmiHeader.biWidth;
        raw_h = vih2->bmiHeader.biHeight;
        avg_t = vih2->AvgTimePerFrame;
        comp  = vih2->bmiHeader.biCompression;
        bits  = vih2->bmiHeader.biBitCount;
    } else {
        return false;
    }

    const int abs_h = std::abs(raw_h);
    if (w < 160 || w > int(kVCamMaxWidth) || abs_h < 120 || abs_h > int(kVCamMaxHeight)) return false;
    if ((w & 1) != 0 || (abs_h & 1) != 0) return false;

    if (fmt == PixFmt::NV12 && comp != kFourccNV12) return false;
    if (fmt == PixFmt::YUY2 && comp != kFourccYUY2) return false;
    if (fmt == PixFmt::RGB32 && (comp != BI_RGB || (bits != 32 && bits != 0))) return false;

    if (avg_t <= 0) avg_t = 166667;  // Default 60 fps when caller passes wildcard AvgTimePerFrame = 0
    avg_t = std::clamp<REFERENCE_TIME>(avg_t, 100000, 1'000'000);  // 10..100 fps

    out.width           = w;
    out.height          = abs_h;
    out.avg_time_100ns  = avg_t;
    out.fmt             = fmt;
    out.rgb32_bottom_up = (fmt == PixFmt::RGB32) ? (raw_h > 0) : false;
    out.use_vih2        = IsEqualGUID(pmt->formattype, FORMAT_VideoInfo2) ? true : false;
    return true;
}

class LanVidVCamFilter;
class LanVidVCamPin;

// ---- IEnumMediaTypes Implementation ----
class VCamEnumMediaTypes final : public IEnumMediaTypes {
public:
    explicit VCamEnumMediaTypes(std::vector<VideoModeSpec> modes, size_t cursor = 0)
        : modes_(std::move(modes)), cursor_(cursor) {
        ++g_com_objects;
    }
    ~VCamEnumMediaTypes() { --g_com_objects; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IEnumMediaTypes)) {
            *ppv = static_cast<IEnumMediaTypes*>(this);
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

    HRESULT STDMETHODCALLTYPE Next(ULONG cMediaTypes, AM_MEDIA_TYPE** ppMediaTypes, ULONG* pcFetched) override {
        if (!ppMediaTypes) return E_POINTER;
        if (cMediaTypes > 1 && !pcFetched) return E_INVALIDARG;
        ULONG fetched = 0;
        while (fetched < cMediaTypes && cursor_ < modes_.size()) {
            AM_MEDIA_TYPE* pmt = alloc_media_type_from_spec(modes_[cursor_]);
            if (!pmt) {
                for (ULONG i = 0; i < fetched; ++i) delete_media_type_ptr(ppMediaTypes[i]);
                return E_OUTOFMEMORY;
            }
            ppMediaTypes[fetched++] = pmt;
            ++cursor_;
        }
        if (pcFetched) *pcFetched = fetched;
        return (fetched == cMediaTypes) ? S_OK : S_FALSE;
    }

    HRESULT STDMETHODCALLTYPE Skip(ULONG cMediaTypes) override {
        cursor_ = std::min(modes_.size(), cursor_ + size_t(cMediaTypes));
        return (cursor_ <= modes_.size()) ? S_OK : S_FALSE;
    }

    HRESULT STDMETHODCALLTYPE Reset() override {
        cursor_ = 0;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Clone(IEnumMediaTypes** ppEnum) override {
        if (!ppEnum) return E_POINTER;
        auto* copy = new (std::nothrow) VCamEnumMediaTypes(modes_, cursor_);
        if (!copy) return E_OUTOFMEMORY;
        *ppEnum = copy;
        return S_OK;
    }

private:
    std::atomic<long>          refs_{1};
    std::vector<VideoModeSpec> modes_;
    size_t                     cursor_ = 0;
};

// ---- Output Capture Pin Implementation ----
class LanVidVCamPin final : public IPin,
                            public IAMStreamConfig,
                            public IKsPropertySet,
                            public IAMPushSource,
                            public IQualityControl {
public:
    LanVidVCamPin(LanVidVCamFilter* parent, uint32_t slot_idx);
    ~LanVidVCamPin();

    // Lifetime managed together with parent filter (delegates AddRef/Release to parent IBaseFilter)
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;

    // IPin
    HRESULT STDMETHODCALLTYPE Connect(IPin* pReceivePin, const AM_MEDIA_TYPE* pmt) override;
    HRESULT STDMETHODCALLTYPE ReceiveConnection(IPin* pConnector, const AM_MEDIA_TYPE* pmt) override;
    HRESULT STDMETHODCALLTYPE Disconnect() override;
    HRESULT STDMETHODCALLTYPE ConnectedTo(IPin** pPin) override;
    HRESULT STDMETHODCALLTYPE ConnectionMediaType(AM_MEDIA_TYPE* pmt) override;
    HRESULT STDMETHODCALLTYPE QueryPinInfo(PIN_INFO* pInfo) override;
    HRESULT STDMETHODCALLTYPE QueryDirection(PIN_DIRECTION* pPinDir) override;
    HRESULT STDMETHODCALLTYPE QueryId(LPWSTR* Id) override;
    HRESULT STDMETHODCALLTYPE QueryAccept(const AM_MEDIA_TYPE* pmt) override;
    HRESULT STDMETHODCALLTYPE EnumMediaTypes(IEnumMediaTypes** ppEnum) override;
    HRESULT STDMETHODCALLTYPE QueryInternalConnections(IPin** apPin, ULONG* nPin) override;
    HRESULT STDMETHODCALLTYPE EndOfStream() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE BeginFlush() override { return E_UNEXPECTED; }
    HRESULT STDMETHODCALLTYPE EndFlush() override { return E_UNEXPECTED; }
    HRESULT STDMETHODCALLTYPE NewSegment(REFERENCE_TIME, REFERENCE_TIME, double) override { return S_OK; }

    // IAMStreamConfig
    HRESULT STDMETHODCALLTYPE SetFormat(AM_MEDIA_TYPE* pmt) override;
    HRESULT STDMETHODCALLTYPE GetFormat(AM_MEDIA_TYPE** ppmt) override;
    HRESULT STDMETHODCALLTYPE GetNumberOfCapabilities(int* piCount, int* piSize) override;
    HRESULT STDMETHODCALLTYPE GetStreamCaps(int iIndex, AM_MEDIA_TYPE** ppmt, BYTE* pSCC) override;

    // IKsPropertySet
    HRESULT STDMETHODCALLTYPE Set(REFGUID, DWORD, LPVOID, DWORD, LPVOID, DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Get(REFGUID guidPropSet, DWORD dwPropID, LPVOID pInstanceData,
                                  DWORD cbInstanceData, LPVOID pPropData, DWORD cbPropData,
                                  DWORD* pcbReturned) override;
    HRESULT STDMETHODCALLTYPE QuerySupported(REFGUID guidPropSet, DWORD dwPropID, DWORD* pTypeSupport) override;

    // IAMLatency / IAMPushSource
    HRESULT STDMETHODCALLTYPE GetLatency(REFERENCE_TIME* prtLatency) override;
    HRESULT STDMETHODCALLTYPE GetPushSourceFlags(ULONG* pFlags) override;
    HRESULT STDMETHODCALLTYPE SetPushSourceFlags(ULONG) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetStreamOffset(REFERENCE_TIME rtOffset) override {
        stream_offset_ = rtOffset;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetStreamOffset(REFERENCE_TIME* prtOffset) override {
        if (!prtOffset) return E_POINTER;
        *prtOffset = stream_offset_;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetMaxStreamOffset(REFERENCE_TIME* prtMaxOffset) override {
        if (!prtMaxOffset) return E_POINTER;
        *prtMaxOffset = 5'000'000;  // 500 ms
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetMaxStreamOffset(REFERENCE_TIME) override { return S_OK; }

    // IQualityControl
    HRESULT STDMETHODCALLTYPE Notify(IBaseFilter*, Quality) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetSink(IQualityControl*) override { return S_OK; }

    // Filter state hooks
    HRESULT start_streaming();
    void stop_streaming();

private:
    std::vector<VideoModeSpec> build_supported_modes() const;
    VideoModeSpec query_preferred_default_mode() const;
    HRESULT try_connect_with_spec(IPin* pReceivePin, IMemInputPin* mem_in, const VideoModeSpec& spec);
    void push_loop();

    LanVidVCamFilter* parent_   = nullptr;
    uint32_t          slot_idx_ = 0;

    mutable std::mutex pin_mu_;
    VideoModeSpec      cur_spec_{1920, 1080, 166667, PixFmt::NV12, true};
    bool               has_explicit_format_ = false;
    IPin*              connected_pin_       = nullptr;
    IMemInputPin*      connected_mem_in_    = nullptr;
    IMemAllocator*     allocator_           = nullptr;
    REFERENCE_TIME     stream_offset_       = 0;

    HANDLE             stop_event_          = nullptr;
    std::atomic<bool>  streaming_{false};
    std::thread        push_thread_;
};

// ---- IEnumPins Implementation ----
class VCamEnumPins final : public IEnumPins {
public:
    VCamEnumPins(IBaseFilter* owner_ref, IPin* pin, ULONG cursor = 0)
        : owner_(owner_ref), pin_(pin), cursor_(cursor) {
        ++g_com_objects;
        if (owner_) owner_->AddRef();
    }
    ~VCamEnumPins() {
        if (owner_) owner_->Release();
        --g_com_objects;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IEnumPins)) {
            *ppv = static_cast<IEnumPins*>(this);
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

    HRESULT STDMETHODCALLTYPE Next(ULONG cPins, IPin** ppPins, ULONG* pcFetched) override {
        if (!ppPins) return E_POINTER;
        if (cPins > 1 && !pcFetched) return E_INVALIDARG;
        ULONG fetched = 0;
        if (cPins > 0 && cursor_ == 0 && pin_) {
            pin_->AddRef();
            ppPins[0] = pin_;
            fetched   = 1;
            cursor_   = 1;
        }
        if (pcFetched) *pcFetched = fetched;
        return (fetched == cPins) ? S_OK : S_FALSE;
    }

    HRESULT STDMETHODCALLTYPE Skip(ULONG cPins) override {
        cursor_ = std::min<ULONG>(1, cursor_ + cPins);
        return (cursor_ <= 1) ? S_OK : S_FALSE;
    }

    HRESULT STDMETHODCALLTYPE Reset() override {
        cursor_ = 0;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Clone(IEnumPins** ppEnum) override {
        if (!ppEnum) return E_POINTER;
        auto* c = new (std::nothrow) VCamEnumPins(owner_, pin_, cursor_);
        if (!c) return E_OUTOFMEMORY;
        *ppEnum = c;
        return S_OK;
    }

private:
    std::atomic<long> refs_{1};
    IBaseFilter*      owner_  = nullptr;
    IPin*             pin_    = nullptr;
    ULONG             cursor_ = 0;
};

// ---- DirectShow Source Filter Implementation ----
class LanVidVCamFilter final : public IBaseFilter,
                               public IAMFilterMiscFlags {
public:
    explicit LanVidVCamFilter(uint32_t slot_idx)
        : slot_idx_(slot_idx % kMaxVirtualCameras),
          pin_(this, slot_idx % kMaxVirtualCameras) {
        ++g_com_objects;
        std::swprintf(filter_name_, 128, L"LanVid Cam %u", unsigned(slot_idx_ + 1u));
    }

    ~LanVidVCamFilter() {
        Stop();
        {
            std::lock_guard<std::mutex> lk(filter_mu_);
            if (clock_) {
                clock_->Release();
                clock_ = nullptr;
            }
        }
        --g_com_objects;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) ||
            IsEqualIID(riid, IID_IPersist) ||
            IsEqualIID(riid, IID_IMediaFilter) ||
            IsEqualIID(riid, IID_IBaseFilter)) {
            *ppv = static_cast<IBaseFilter*>(this);
            AddRef();
            return S_OK;
        }
        if (IsEqualIID(riid, IID_IAMFilterMiscFlags)) {
            *ppv = static_cast<IAMFilterMiscFlags*>(this);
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

    // IPersist
    HRESULT STDMETHODCALLTYPE GetClassID(CLSID* pClsID) override {
        if (!pClsID) return E_POINTER;
        *pClsID = slot_clsid(slot_idx_);
        return S_OK;
    }

    // IMediaFilter
    HRESULT STDMETHODCALLTYPE Stop() override {
        // Stop push thread OUTSIDE filter_mu_ so push_loop can never deadlock with filter_mu_!
        pin_.stop_streaming();
        std::lock_guard<std::mutex> lk(filter_mu_);
        state_ = State_Stopped;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Pause() override {
        FILTER_STATE prev;
        {
            std::lock_guard<std::mutex> lk(filter_mu_);
            prev   = state_;
            state_ = State_Paused;
        }
        if (prev == State_Stopped) {
            const HRESULT hr = pin_.start_streaming();
            if (FAILED(hr)) {
                std::lock_guard<std::mutex> lk(filter_mu_);
                state_ = State_Stopped;
                return hr;
            }
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Run(REFERENCE_TIME tStart) override {
        FILTER_STATE prev;
        {
            std::lock_guard<std::mutex> lk(filter_mu_);
            prev     = state_;
            t_start_ = tStart;
            state_   = State_Running;
        }
        if (prev == State_Stopped) {
            const HRESULT hr = pin_.start_streaming();
            if (FAILED(hr)) {
                std::lock_guard<std::mutex> lk(filter_mu_);
                state_ = State_Stopped;
                return hr;
            }
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetState(DWORD /*dwMilliSecsTimeout*/, FILTER_STATE* State) override {
        if (!State) return E_POINTER;
        std::lock_guard<std::mutex> lk(filter_mu_);
        *State = state_;
        // Live capture sources cannot pre-roll data while paused: VFW_S_CANT_CUE prevents 5s FilterGraph pause hangs!
        return (state_ == State_Paused) ? VFW_S_CANT_CUE : S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetSyncSource(IReferenceClock* pClock) override {
        std::lock_guard<std::mutex> lk(filter_mu_);
        if (pClock) pClock->AddRef();
        if (clock_) clock_->Release();
        clock_ = pClock;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetSyncSource(IReferenceClock** pClock) override {
        if (!pClock) return E_POINTER;
        std::lock_guard<std::mutex> lk(filter_mu_);
        *pClock = clock_;
        if (clock_) clock_->AddRef();
        return S_OK;
    }

    // IBaseFilter
    HRESULT STDMETHODCALLTYPE EnumPins(IEnumPins** ppEnum) override {
        if (!ppEnum) return E_POINTER;
        auto* e = new (std::nothrow) VCamEnumPins(this, &pin_, 0);
        if (!e) return E_OUTOFMEMORY;
        *ppEnum = e;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE FindPin(LPCWSTR Id, IPin** ppPin) override {
        if (!ppPin) return E_POINTER;
        if (Id && (_wcsicmp(Id, L"Capture") == 0 || _wcsicmp(Id, L"0") == 0 || _wcsicmp(Id, L"Output") == 0)) {
            *ppPin = &pin_;
            pin_.AddRef();
            return S_OK;
        }
        *ppPin = nullptr;
        return VFW_E_NOT_FOUND;
    }

    HRESULT STDMETHODCALLTYPE QueryFilterInfo(FILTER_INFO* pInfo) override {
        if (!pInfo) return E_POINTER;
        std::lock_guard<std::mutex> lk(filter_mu_);
        std::wcsncpy(pInfo->achName, filter_name_, MAX_FILTER_NAME - 1);
        pInfo->achName[MAX_FILTER_NAME - 1] = L'\0';
        pInfo->pGraph = graph_;
        if (graph_) graph_->AddRef();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE JoinFilterGraph(IFilterGraph* pGraph, LPCWSTR pName) override {
        std::lock_guard<std::mutex> lk(filter_mu_);
        graph_ = pGraph;  // Weak reference per DirectShow COM specification
        if (pName && *pName) {
            std::wcsncpy(filter_name_, pName, 127);
            filter_name_[127] = L'\0';
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE QueryVendorInfo(LPWSTR* /*pVendorInfo*/) override {
        return E_NOTIMPL;
    }

    // IAMFilterMiscFlags
    ULONG STDMETHODCALLTYPE GetMiscFlags() override {
        return AM_FILTER_MISC_FLAGS_IS_SOURCE;
    }

    // Helpers for child pin
    FILTER_STATE current_state() const noexcept {
        std::lock_guard<std::mutex> lk(filter_mu_);
        return state_;
    }

    bool query_stream_clock_time(REFERENCE_TIME& out_stream_time) const noexcept {
        IReferenceClock* clk = nullptr;
        REFERENCE_TIME t0    = 0;
        FILTER_STATE st      = State_Stopped;
        {
            std::lock_guard<std::mutex> lk(filter_mu_);
            st  = state_;
            t0  = t_start_;
            clk = clock_;
            if (clk) clk->AddRef();
        }
        if (!clk || st != State_Running) {
            if (clk) clk->Release();
            return false;
        }
        REFERENCE_TIME now_rt = 0;
        const HRESULT hr = clk->GetTime(&now_rt);
        clk->Release();
        if (FAILED(hr)) return false;
        out_stream_time = (now_rt > t0) ? (now_rt - t0) : 0;
        return true;
    }

private:
    std::atomic<long>  refs_{1};
    uint32_t           slot_idx_ = 0;
    mutable std::mutex filter_mu_;
    FILTER_STATE       state_    = State_Stopped;
    IFilterGraph*      graph_    = nullptr;
    IReferenceClock*   clock_    = nullptr;
    REFERENCE_TIME     t_start_  = 0;
    wchar_t            filter_name_[128]{};
    LanVidVCamPin      pin_;
};

// ---- LanVidVCamPin Methods ----

LanVidVCamPin::LanVidVCamPin(LanVidVCamFilter* parent, uint32_t slot_idx)
    : parent_(parent), slot_idx_(slot_idx) {
    stop_event_ = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    cur_spec_   = query_preferred_default_mode();
}

LanVidVCamPin::~LanVidVCamPin() {
    stop_streaming();
    Disconnect();
    if (stop_event_) {
        ::CloseHandle(stop_event_);
        stop_event_ = nullptr;
    }
}

HRESULT STDMETHODCALLTYPE LanVidVCamPin::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) return E_POINTER;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IPin)) {
        *ppv = static_cast<IPin*>(this);
        AddRef();
        return S_OK;
    }
    if (IsEqualIID(riid, IID_IAMStreamConfig)) {
        *ppv = static_cast<IAMStreamConfig*>(this);
        AddRef();
        return S_OK;
    }
    if (IsEqualIID(riid, IID_IKsPropertySet)) {
        *ppv = static_cast<IKsPropertySet*>(this);
        AddRef();
        return S_OK;
    }
    if (IsEqualIID(riid, IID_IAMPushSource) || IsEqualIID(riid, IID_IAMLatency)) {
        *ppv = static_cast<IAMPushSource*>(this);
        AddRef();
        return S_OK;
    }
    if (IsEqualIID(riid, IID_IQualityControl)) {
        *ppv = static_cast<IQualityControl*>(this);
        AddRef();
        return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE LanVidVCamPin::AddRef() { return parent_->AddRef(); }
ULONG STDMETHODCALLTYPE LanVidVCamPin::Release() { return parent_->Release(); }

VideoModeSpec LanVidVCamPin::query_preferred_default_mode() const {
    VideoModeSpec def{1920, 1080, 166667, PixFmt::NV12, true};
    VCamSharedBus probe;
    if (probe.open(slot_idx_, false)) {
        if (const VCamShmLayout* h = probe.raw_header()) {
            const uint32_t nw = h->native_width.load(std::memory_order_acquire) & ~1u;
            const uint32_t nh = h->native_height.load(std::memory_order_acquire) & ~1u;
            const uint32_t fn = h->native_fps_num.load(std::memory_order_acquire);
            const uint32_t fd = h->native_fps_den.load(std::memory_order_acquire);
            if (nw >= 160u && nw <= kVCamMaxWidth && nh >= 120u && nh <= kVCamMaxHeight) {
                def.width  = int(nw);
                def.height = int(nh);
            }
            if (fn > 0u && fd > 0u) {
                const REFERENCE_TIME rt =
                    static_cast<REFERENCE_TIME>((10'000'000ULL * uint64_t(fd)) / uint64_t(fn));
                def.avg_time_100ns = std::clamp<REFERENCE_TIME>(rt, 100000, 1'000'000);
            }
        }
    }
    return def;
}

std::vector<VideoModeSpec> LanVidVCamPin::build_supported_modes() const {
    std::vector<VideoModeSpec> base_modes;
    base_modes.reserve(30);

    auto push_unique = [&](const VideoModeSpec& s) {
        for (const auto& m : base_modes) {
            if (m.width == s.width && m.height == s.height &&
                std::abs(m.avg_time_100ns - s.avg_time_100ns) < 1500 && m.fmt == s.fmt) {
                return;
            }
        }
        base_modes.push_back(s);
    };

    // 1. Explicit SetFormat choice or current live stream's native resolution/fps comes FIRST!
    VideoModeSpec lead{};
    {
        std::lock_guard<std::mutex> lk(pin_mu_);
        lead = has_explicit_format_ ? cur_spec_ : query_preferred_default_mode();
    }
    push_unique({lead.width, lead.height, lead.avg_time_100ns, PixFmt::NV12, true, true});
    push_unique({lead.width, lead.height, lead.avg_time_100ns, PixFmt::YUY2, true, true});
    push_unique({lead.width, lead.height, lead.avg_time_100ns, PixFmt::RGB32, true, true});

    // 2. Full Studio Broadcast Matrix (1080p, 720p, 360p across 60/50/30/25/24 fps)
    struct ResFps { int w; int h; REFERENCE_TIME rt; };
    static constexpr ResFps kMatrix[] = {
        {1920, 1080, 166667},  // 60 fps
        {1920, 1080, 200000},  // 50 fps
        {1920, 1080, 333333},  // 30 fps
        {1920, 1080, 400000},  // 25 fps
        {1920, 1080, 416667},  // 24 fps
        {1280,  720, 166667},  // 60 fps
        {1280,  720, 333333},  // 30 fps
        { 640,  360, 333333},  // 30 fps
    };
    for (const auto& rf : kMatrix) {
        push_unique({rf.w, rf.h, rf.rt, PixFmt::NV12, true, true});
        push_unique({rf.w, rf.h, rf.rt, PixFmt::YUY2, true, true});
        push_unique({rf.w, rf.h, rf.rt, PixFmt::RGB32, true, true});
    }

    // Preferred FORMAT_VideoInfo2 (with BT.709 16..235 DXVA2_ExtendedFormat) first (0..N-1),
    // followed by FORMAT_VideoInfo fallback (N..2N-1) for legacy DirectShow apps.
    std::vector<VideoModeSpec> modes;
    modes.reserve(base_modes.size() * 2u);
    for (auto m : base_modes) {
        m.use_vih2 = true;
        modes.push_back(m);
    }
    for (auto m : base_modes) {
        m.use_vih2 = false;
        modes.push_back(m);
    }
    return modes;
}

HRESULT LanVidVCamPin::try_connect_with_spec(IPin* pReceivePin,
                                             IMemInputPin* mem_in,
                                             const VideoModeSpec& spec) {
    AM_MEDIA_TYPE mt{};
    if (!fill_media_type_from_spec(mt, spec)) return E_OUTOFMEMORY;

    HRESULT hr = pReceivePin->ReceiveConnection(this, &mt);
    if (FAILED(hr)) {
        free_media_type_fields(mt);
        return hr;
    }

    IMemAllocator* alloc = nullptr;
    hr = mem_in->GetAllocator(&alloc);
    if (FAILED(hr) || !alloc) {
        hr = ::CoCreateInstance(CLSID_MemoryAllocator, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IMemAllocator, reinterpret_cast<void**>(&alloc));
        if (FAILED(hr) || !alloc) {
            pReceivePin->Disconnect();
            free_media_type_fields(mt);
            return VFW_E_NO_ALLOCATOR;
        }
    }

    ALLOCATOR_PROPERTIES req{};
    (void)mem_in->GetAllocatorRequirements(&req);
    ALLOCATOR_PROPERTIES props{};
    props.cBuffers = std::max<long>(4, req.cBuffers);
    props.cbBuffer = std::max<long>(static_cast<long>(calc_image_bytes(spec.width, spec.height, spec.fmt)),
                                    req.cbBuffer);
    props.cbAlign  = std::max<long>(16, req.cbAlign);
    props.cbPrefix = std::max<long>(0, req.cbPrefix);

    ALLOCATOR_PROPERTIES actual{};
    hr = alloc->SetProperties(&props, &actual);
    if (FAILED(hr) || actual.cbBuffer < static_cast<long>(calc_image_bytes(spec.width, spec.height, spec.fmt))) {
        alloc->Release();
        pReceivePin->Disconnect();
        free_media_type_fields(mt);
        return VFW_E_NO_ALLOCATOR;
    }

    hr = mem_in->NotifyAllocator(alloc, FALSE);
    if (FAILED(hr)) {
        alloc->Release();
        pReceivePin->Disconnect();
        free_media_type_fields(mt);
        return hr;
    }

    {
        std::lock_guard<std::mutex> lk(pin_mu_);
        cur_spec_         = spec;
        connected_pin_    = pReceivePin;
        connected_pin_->AddRef();
        connected_mem_in_ = mem_in;
        connected_mem_in_->AddRef();
        allocator_        = alloc;  // adopts ref from GetAllocator / CoCreateInstance
    }
    free_media_type_fields(mt);
    return S_OK;
}

HRESULT STDMETHODCALLTYPE LanVidVCamPin::Connect(IPin* pReceivePin, const AM_MEDIA_TYPE* pmt) {
    if (!pReceivePin) return E_POINTER;
    if (parent_->current_state() != State_Stopped) return VFW_E_NOT_STOPPED;
    {
        std::lock_guard<std::mutex> lk(pin_mu_);
        if (connected_pin_) return VFW_E_ALREADY_CONNECTED;
    }

    PIN_DIRECTION dir = PINDIR_OUTPUT;
    if (FAILED(pReceivePin->QueryDirection(&dir)) || dir != PINDIR_INPUT) {
        return VFW_E_INVALID_DIRECTION;
    }

    IMemInputPin* mem_in = nullptr;
    if (FAILED(pReceivePin->QueryInterface(IID_IMemInputPin, reinterpret_cast<void**>(&mem_in))) || !mem_in) {
        return VFW_E_NO_TRANSPORT;
    }

    // 1. If caller supplied a full AM_MEDIA_TYPE, negotiate directly
    if (pmt && !IsEqualGUID(pmt->formattype, GUID_NULL) && pmt->pbFormat != nullptr) {
        VideoModeSpec req_spec{};
        if (!parse_media_type_to_spec(pmt, req_spec)) {
            mem_in->Release();
            return VFW_E_TYPE_NOT_ACCEPTED;
        }
        const HRESULT hr = try_connect_with_spec(pReceivePin, mem_in, req_spec);
        mem_in->Release();
        return hr;
    }

    // 2. Otherwise try our preferred media types (filtered by partial pmt major/subtype if specified)
    const auto modes = build_supported_modes();
    for (const auto& m : modes) {
        if (pmt) {
            if (!IsEqualGUID(pmt->majortype, GUID_NULL) && !IsEqualGUID(pmt->majortype, MEDIATYPE_Video)) {
                continue;
            }
            if (!IsEqualGUID(pmt->subtype, GUID_NULL) &&
                !IsEqualGUID(pmt->subtype, subtype_for_fmt(m.fmt))) {
                continue;
            }
        }
        if (SUCCEEDED(try_connect_with_spec(pReceivePin, mem_in, m))) {
            mem_in->Release();
            return S_OK;
        }
    }

    mem_in->Release();
    return VFW_E_NO_ACCEPTABLE_TYPES;
}

HRESULT STDMETHODCALLTYPE LanVidVCamPin::ReceiveConnection(IPin*, const AM_MEDIA_TYPE*) {
    return E_UNEXPECTED;  // Output pin never accepts incoming connections
}

HRESULT STDMETHODCALLTYPE LanVidVCamPin::Disconnect() {
    if (parent_->current_state() != State_Stopped) return VFW_E_NOT_STOPPED;
    std::lock_guard<std::mutex> lk(pin_mu_);
    if (!connected_pin_) return S_FALSE;
    if (allocator_) {
        (void)allocator_->Decommit();
        allocator_->Release();
        allocator_ = nullptr;
    }
    if (connected_mem_in_) {
        connected_mem_in_->Release();
        connected_mem_in_ = nullptr;
    }
    connected_pin_->Release();
    connected_pin_ = nullptr;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE LanVidVCamPin::ConnectedTo(IPin** pPin) {
    if (!pPin) return E_POINTER;
    std::lock_guard<std::mutex> lk(pin_mu_);
    if (!connected_pin_) {
        *pPin = nullptr;
        return VFW_E_NOT_CONNECTED;
    }
    *pPin = connected_pin_;
    connected_pin_->AddRef();
    return S_OK;
}

HRESULT STDMETHODCALLTYPE LanVidVCamPin::ConnectionMediaType(AM_MEDIA_TYPE* pmt) {
    if (!pmt) return E_POINTER;
    std::lock_guard<std::mutex> lk(pin_mu_);
    if (!connected_pin_) {
        std::memset(pmt, 0, sizeof(*pmt));
        return VFW_E_NOT_CONNECTED;
    }
    return fill_media_type_from_spec(*pmt, cur_spec_) ? S_OK : E_OUTOFMEMORY;
}

HRESULT STDMETHODCALLTYPE LanVidVCamPin::QueryPinInfo(PIN_INFO* pInfo) {
    if (!pInfo) return E_POINTER;
    pInfo->pFilter = static_cast<IBaseFilter*>(parent_);
    if (pInfo->pFilter) pInfo->pFilter->AddRef();
    pInfo->dir = PINDIR_OUTPUT;
    std::wcsncpy(pInfo->achName, L"Capture", MAX_PIN_NAME - 1);
    pInfo->achName[MAX_PIN_NAME - 1] = L'\0';
    return S_OK;
}

HRESULT STDMETHODCALLTYPE LanVidVCamPin::QueryDirection(PIN_DIRECTION* pPinDir) {
    if (!pPinDir) return E_POINTER;
    *pPinDir = PINDIR_OUTPUT;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE LanVidVCamPin::QueryId(LPWSTR* Id) {
    if (!Id) return E_POINTER;
    static constexpr wchar_t kPinId[] = L"Capture";
    auto* buf = static_cast<wchar_t*>(::CoTaskMemAlloc(sizeof(kPinId)));
    if (!buf) return E_OUTOFMEMORY;
    std::memcpy(buf, kPinId, sizeof(kPinId));
    *Id = buf;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE LanVidVCamPin::QueryAccept(const AM_MEDIA_TYPE* pmt) {
    VideoModeSpec tmp{};
    return parse_media_type_to_spec(pmt, tmp) ? S_OK : S_FALSE;
}

HRESULT STDMETHODCALLTYPE LanVidVCamPin::EnumMediaTypes(IEnumMediaTypes** ppEnum) {
    if (!ppEnum) return E_POINTER;
    auto* e = new (std::nothrow) VCamEnumMediaTypes(build_supported_modes(), 0);
    if (!e) return E_OUTOFMEMORY;
    *ppEnum = e;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE LanVidVCamPin::QueryInternalConnections(IPin**, ULONG*) {
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE LanVidVCamPin::SetFormat(AM_MEDIA_TYPE* pmt) {
    if (parent_->current_state() != State_Stopped) return VFW_E_NOT_STOPPED;
    if (!pmt) {
        std::lock_guard<std::mutex> lk(pin_mu_);
        has_explicit_format_ = false;
        cur_spec_            = query_preferred_default_mode();
        return S_OK;
    }
    VideoModeSpec parsed{};
    if (!parse_media_type_to_spec(pmt, parsed)) return VFW_E_INVALIDMEDIATYPE;

    IPin* peer = nullptr;
    {
        std::lock_guard<std::mutex> lk(pin_mu_);
        if (connected_pin_) {
            peer = connected_pin_;
            peer->AddRef();
        }
    }
    if (peer) {
        AM_MEDIA_TYPE check_mt{};
        if (!fill_media_type_from_spec(check_mt, parsed)) {
            peer->Release();
            return E_OUTOFMEMORY;
        }
        const HRESULT hr = peer->QueryAccept(&check_mt);
        free_media_type_fields(check_mt);
        peer->Release();
        if (hr != S_OK) return VFW_E_INVALIDMEDIATYPE;
    }

    std::lock_guard<std::mutex> lk(pin_mu_);
    cur_spec_            = parsed;
    has_explicit_format_ = true;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE LanVidVCamPin::GetFormat(AM_MEDIA_TYPE** ppmt) {
    if (!ppmt) return E_POINTER;
    VideoModeSpec spec{};
    {
        std::lock_guard<std::mutex> lk(pin_mu_);
        if (!connected_pin_ && !has_explicit_format_) {
            spec = query_preferred_default_mode();
        } else {
            spec = cur_spec_;
        }
    }
    *ppmt = alloc_media_type_from_spec(spec);
    return (*ppmt != nullptr) ? S_OK : E_OUTOFMEMORY;
}

HRESULT STDMETHODCALLTYPE LanVidVCamPin::GetNumberOfCapabilities(int* piCount, int* piSize) {
    if (!piCount || !piSize) return E_POINTER;
    const auto modes = build_supported_modes();
    *piCount         = static_cast<int>(modes.size());
    *piSize          = static_cast<int>(sizeof(VIDEO_STREAM_CONFIG_CAPS));
    return S_OK;
}

HRESULT STDMETHODCALLTYPE LanVidVCamPin::GetStreamCaps(int iIndex, AM_MEDIA_TYPE** ppmt, BYTE* pSCC) {
    if (!ppmt || !pSCC) return E_POINTER;
    if (iIndex < 0) return E_INVALIDARG;
    const auto modes = build_supported_modes();
    if (static_cast<size_t>(iIndex) >= modes.size()) return S_FALSE;

    const VideoModeSpec& m = modes[static_cast<size_t>(iIndex)];
    *ppmt = alloc_media_type_from_spec(m);
    if (!*ppmt) return E_OUTOFMEMORY;

    auto* scc = reinterpret_cast<VIDEO_STREAM_CONFIG_CAPS*>(pSCC);
    std::memset(scc, 0, sizeof(*scc));
    scc->guid                 = m.use_vih2 ? FORMAT_VideoInfo2 : FORMAT_VideoInfo;
    scc->VideoStandard        = 0;
    scc->InputSize            = SIZE{m.width, m.height};
    scc->MinCroppingSize      = SIZE{160, 120};
    scc->MaxCroppingSize      = SIZE{int(kVCamMaxWidth), int(kVCamMaxHeight)};
    scc->CropGranularityX     = 2;
    scc->CropGranularityY     = 2;
    scc->CropAlignX           = 2;
    scc->CropAlignY           = 2;
    scc->MinOutputSize        = SIZE{m.width, m.height};
    scc->MaxOutputSize        = SIZE{m.width, m.height};
    scc->OutputGranularityX   = 2;
    scc->OutputGranularityY   = 2;
    scc->StretchTapsX         = 2;
    scc->StretchTapsY         = 2;
    scc->ShrinkTapsX          = 2;
    scc->ShrinkTapsY          = 2;
    scc->MinFrameInterval     = 100000;   // 100 fps ceiling
    scc->MaxFrameInterval     = 1000000;  // 10 fps floor
    scc->MinBitsPerSecond     = 1'000'000;
    scc->MaxBitsPerSecond     = 1'500'000'000;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE LanVidVCamPin::Get(REFGUID guidPropSet,
                                             DWORD dwPropID,
                                             LPVOID /*pInstanceData*/,
                                             DWORD /*cbInstanceData*/,
                                             LPVOID pPropData,
                                             DWORD cbPropData,
                                             DWORD* pcbReturned) {
    if (!IsEqualGUID(guidPropSet, AMPROPSETID_Pin)) return E_PROP_SET_UNSUPPORTED;
    if (dwPropID != AMPROPERTY_PIN_CATEGORY) return E_PROP_ID_UNSUPPORTED;
    if (pcbReturned) *pcbReturned = sizeof(GUID);
    if (!pPropData) return S_OK;
    if (cbPropData < sizeof(GUID)) return E_UNEXPECTED;
    *static_cast<GUID*>(pPropData) = PIN_CATEGORY_CAPTURE;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE LanVidVCamPin::QuerySupported(REFGUID guidPropSet,
                                                        DWORD dwPropID,
                                                        DWORD* pTypeSupport) {
    if (!IsEqualGUID(guidPropSet, AMPROPSETID_Pin)) return E_PROP_SET_UNSUPPORTED;
    if (dwPropID != AMPROPERTY_PIN_CATEGORY) return E_PROP_ID_UNSUPPORTED;
    if (pTypeSupport) *pTypeSupport = kKsPropertySupportGet;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE LanVidVCamPin::GetLatency(REFERENCE_TIME* prtLatency) {
    if (!prtLatency) return E_POINTER;
    std::lock_guard<std::mutex> lk(pin_mu_);
    *prtLatency = cur_spec_.avg_time_100ns;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE LanVidVCamPin::GetPushSourceFlags(ULONG* pFlags) {
    if (!pFlags) return E_POINTER;
    *pFlags = 0;
    return S_OK;
}

HRESULT LanVidVCamPin::start_streaming() {
    if (streaming_.load(std::memory_order_acquire)) return S_OK;

    IMemAllocator* alloc = nullptr;
    {
        std::lock_guard<std::mutex> lk(pin_mu_);
        if (!connected_pin_ || !connected_mem_in_ || !allocator_) {
            return S_OK;  // Unconnected pin in graph is legal to transition state
        }
        alloc = allocator_;
        alloc->AddRef();
    }

    const HRESULT hr = alloc->Commit();
    alloc->Release();
    if (FAILED(hr)) return hr;

    if (stop_event_) ::ResetEvent(stop_event_);
    streaming_.store(true, std::memory_order_release);
    push_thread_ = std::thread(&LanVidVCamPin::push_loop, this);
    return S_OK;
}

void LanVidVCamPin::stop_streaming() {
    if (!streaming_.exchange(false, std::memory_order_acq_rel)) {
        if (push_thread_.joinable()) push_thread_.join();
        return;
    }

    if (stop_event_) ::SetEvent(stop_event_);

    IPin*          peer_pin = nullptr;
    IMemAllocator* alloc    = nullptr;
    {
        std::lock_guard<std::mutex> lk(pin_mu_);
        if (connected_pin_) {
            peer_pin = connected_pin_;
            peer_pin->AddRef();
        }
        if (allocator_) {
            alloc = allocator_;
            alloc->AddRef();
        }
    }

    // BeginFlush + Decommit IMMEDIATELY unblocks downstream Receive() or GetBuffer() before thread::join!
    if (peer_pin) (void)peer_pin->BeginFlush();
    if (alloc) (void)alloc->Decommit();

    if (push_thread_.joinable()) {
        push_thread_.join();
    }

    if (peer_pin) {
        (void)peer_pin->EndFlush();
        peer_pin->Release();
    }
    if (alloc) alloc->Release();
}

void LanVidVCamPin::push_loop() {
    VideoModeSpec  spec{};
    IMemInputPin*  mem_in = nullptr;
    IMemAllocator* alloc  = nullptr;
    {
        std::lock_guard<std::mutex> lk(pin_mu_);
        spec   = cur_spec_;
        mem_in = connected_mem_in_;
        alloc  = allocator_;
        if (mem_in) mem_in->AddRef();
        if (alloc) alloc->AddRef();
    }
    if (!mem_in || !alloc) {
        if (mem_in) mem_in->Release();
        if (alloc) alloc->Release();
        return;
    }

    const int    out_w         = spec.width;
    const int    out_h         = spec.height;
    const size_t out_img_bytes = calc_image_bytes(out_w, out_h, spec.fmt);
    const size_t out_nv12_sz   = size_t(out_w) * size_t(out_h) * 3u / 2u;

    std::vector<uint8_t> raw_nv12(kVCamMaxNv12Bytes);
    std::vector<uint8_t> scaled_nv12(out_nv12_sz);
    std::vector<uint8_t> standby_nv12(out_nv12_sz);
    render_standby_nv12(standby_nv12.data(), out_w, out_h, slot_idx_);

    const uint8_t is_obs = detect_is_obs_process_once();
    VCamSharedBus bus;
    g_proc_slot_pins[slot_idx_].fetch_add(1, std::memory_order_acq_rel);
    if (bus.open(slot_idx_, false)) {
        bus.register_reader();
        bus.update_vcam_reader_state(kVCamPinPaused, is_obs);
    }

    HANDLE timer = ::CreateWaitableTimerExW(
        nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!timer) {
        timer = ::CreateWaitableTimerW(nullptr, FALSE, nullptr);
    }

    LARGE_INTEGER qpc_freq{}, qpc_t0{};
    ::QueryPerformanceFrequency(&qpc_freq);
    ::QueryPerformanceCounter(&qpc_t0);
    const double qpc_to_100ns = (qpc_freq.QuadPart > 0)
                                    ? (10'000'000.0 / double(qpc_freq.QuadPart))
                                    : 1.0;
    const uint64_t qpc_t0_ns = (qpc_freq.QuadPart > 0)
                                   ? static_cast<uint64_t>((double(qpc_t0.QuadPart) * 1e9) / double(qpc_freq.QuadPart))
                                   : 0ull;

    uint64_t       frame_idx        = 0;
    uint64_t       last_hb_qpc_100  = 0;
    uint64_t       last_open_try100 = 0;
    REFERENCE_TIME last_rt_end      = 0;

    while (streaming_.load(std::memory_order_acquire)) {
        LARGE_INTEGER qpc_now{};
        ::QueryPerformanceCounter(&qpc_now);
        const uint64_t elapsed_100ns =
            static_cast<uint64_t>(double(qpc_now.QuadPart - qpc_t0.QuadPart) * qpc_to_100ns);

        // Lazy attach / periodic reader heartbeat every 200 ms
        if (!bus.is_open()) {
            if (elapsed_100ns == 0 || elapsed_100ns >= last_open_try100 + 2'000'000ULL) {
                last_open_try100 = elapsed_100ns;
                if (bus.open(slot_idx_, false)) {
                    bus.register_reader();
                    bus.update_vcam_reader_state(kVCamPinPaused, is_obs);
                    last_hb_qpc_100 = elapsed_100ns;
                }
            }
        } else if (elapsed_100ns >= last_hb_qpc_100 + 2'000'000ULL) {
            last_hb_qpc_100 = elapsed_100ns;
            bus.heartbeat_reader();
        }

        IMediaSample* sample = nullptr;
        HRESULT hr = alloc->GetBuffer(&sample, nullptr, nullptr, 0);
        if (FAILED(hr) || !sample) {
            break;  // Decommitted on Stop()
        }

        BYTE* dst_ptr = nullptr;
        if (SUCCEEDED(sample->GetPointer(&dst_ptr)) && dst_ptr &&
            static_cast<size_t>(sample->GetSize()) >= out_img_bytes) {
            uint32_t src_w  = 0;
            uint32_t src_h  = 0;
            uint64_t seq    = 0;
            uint64_t ts_ns  = 0;
            bool has_live_frame = false;
            const uint8_t* nv12_ready = standby_nv12.data();

            if (bus.is_open() && bus.read_latest_nv12(raw_nv12.data(), src_w, src_h, seq, ts_ns)) {
                has_live_frame = true;
                if (int(src_w) == out_w && int(src_h) == out_h) {
                    nv12_ready = raw_nv12.data();
                } else {
                    scale_nv12_aspect(raw_nv12.data(), int(src_w), int(src_h),
                                      scaled_nv12.data(), out_w, out_h);
                    nv12_ready = scaled_nv12.data();
                }
            }

            if (spec.fmt == PixFmt::NV12) {
                std::memcpy(dst_ptr, nv12_ready, out_img_bytes);
            } else if (spec.fmt == PixFmt::YUY2) {
                nv12_to_yuy2(nv12_ready, out_w, out_h, dst_ptr, out_w * 2);
            } else {
                nv12_to_bgra_bt709(nv12_ready, out_w, out_h, dst_ptr, out_w * 4, spec.rgb32_bottom_up);
            }

            sample->SetActualDataLength(static_cast<long>(out_img_bytes));
            sample->SetSyncPoint(TRUE);

            REFERENCE_TIME rt_start = 0;
            if (!parent_->query_stream_clock_time(rt_start)) {
                rt_start = static_cast<REFERENCE_TIME>(frame_idx * uint64_t(spec.avg_time_100ns));
            }
            // ARCH-02B V3-06: Align VCam DirectShow sample timestamps to horizon-synchronized
            // capture_qpc_ns relative to stream start QPC epoch when in the same QPC domain.
            if (has_live_frame && ts_ns > 0ull && qpc_t0_ns > 0ull) {
                const int64_t rel_ns = static_cast<int64_t>(ts_ns) - static_cast<int64_t>(qpc_t0_ns);
                const REFERENCE_TIME cap_rt = (rel_ns > 0) ? static_cast<REFERENCE_TIME>(rel_ns / 100LL) : 0;
                const REFERENCE_TIME skew   = (cap_rt >= rt_start) ? (cap_rt - rt_start) : (rt_start - cap_rt);
                if (skew <= 20'000'000LL) {  // within 2.0 s of stream clock -> valid QPC epoch
                    rt_start = cap_rt;
                }
            }
            if (rt_start < last_rt_end) rt_start = last_rt_end;
            REFERENCE_TIME rt_stop = rt_start + spec.avg_time_100ns;
            last_rt_end            = rt_stop;
            sample->SetTime(&rt_start, &rt_stop);

            hr = mem_in->Receive(sample);
            sample->Release();
            if (hr != S_OK) {
                // Downstream rejected or stopped accepting samples
                if (FAILED(hr)) break;
            } else if (bus.is_open()) {
                bus.update_vcam_reader_state(kVCamPinActivelyPulling, is_obs);
            }
        } else {
            sample->Release();
        }

        ++frame_idx;
        const uint64_t target_100ns = frame_idx * uint64_t(spec.avg_time_100ns);
        ::QueryPerformanceCounter(&qpc_now);
        const uint64_t after_100ns =
            static_cast<uint64_t>(double(qpc_now.QuadPart - qpc_t0.QuadPart) * qpc_to_100ns);

        if (target_100ns > after_100ns && timer && stop_event_) {
            LARGE_INTEGER due{};
            due.QuadPart = -static_cast<LONGLONG>(target_100ns - after_100ns);
            if (::SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
                HANDLE waits[2] = {stop_event_, timer};
                const DWORD wrc = ::WaitForMultipleObjects(2, waits, FALSE, 100);
                if (wrc == WAIT_OBJECT_0) break;
            }
        } else if (stop_event_ && ::WaitForSingleObject(stop_event_, 0) == WAIT_OBJECT_0) {
            break;
        }
    }

    if (timer) ::CloseHandle(timer);
    if (g_proc_slot_pins[slot_idx_].fetch_sub(1, std::memory_order_acq_rel) == 1) {
        bus.update_vcam_reader_state(kVCamPinClosed, is_obs);
        bus.unregister_reader();
    }
    bus.close();
    mem_in->Release();
    alloc->Release();
}

// ---- IClassFactory Implementation ----
class VCamClassFactory final : public IClassFactory {
public:
    explicit VCamClassFactory(uint32_t slot_idx) : slot_idx_(slot_idx) { ++g_com_objects; }
    ~VCamClassFactory() { --g_com_objects; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory)) {
            *ppv = static_cast<IClassFactory*>(this);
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

    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* pUnkOuter, REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (pUnkOuter != nullptr) return CLASS_E_NOAGGREGATION;
        auto* filter = new (std::nothrow) LanVidVCamFilter(slot_idx_);
        if (!filter) return E_OUTOFMEMORY;
        const HRESULT hr = filter->QueryInterface(riid, ppv);
        filter->Release();
        return hr;
    }

    HRESULT STDMETHODCALLTYPE LockServer(BOOL fLock) override {
        if (fLock) ++g_server_locks;
        else --g_server_locks;
        return S_OK;
    }

private:
    std::atomic<long> refs_{1};
    uint32_t          slot_idx_ = 0;
};

bool write_reg_sz(HKEY key, const wchar_t* name, const wchar_t* val) noexcept {
    const DWORD cb = static_cast<DWORD>((std::wcslen(val) + 1u) * sizeof(wchar_t));
    return ::RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(val), cb) == ERROR_SUCCESS;
}

bool register_inproc_under_root(HKEY root, const wchar_t* dll_path) noexcept {
    bool ok = true;
    for (uint32_t i = 0; i < kMaxVirtualCameras; ++i) {
        wchar_t clsid_w[48]{};
        slot_clsid_wstring(i, clsid_w);

        wchar_t key_clsid[160]{};
        wchar_t key_inproc[192]{};
        wchar_t desc[64]{};
        std::swprintf(key_clsid, 160, L"Software\\Classes\\CLSID\\%ls", clsid_w);
        std::swprintf(key_inproc, 192, L"%ls\\InprocServer32", key_clsid);
        std::swprintf(desc, 64, L"LanVid Cam %u", unsigned(i + 1u));

        HKEY hk = nullptr;
        if (::RegCreateKeyExW(root, key_clsid, 0, nullptr, 0, KEY_WRITE, nullptr, &hk, nullptr) == ERROR_SUCCESS) {
            ok = write_reg_sz(hk, nullptr, desc) && ok;
            ::RegCloseKey(hk);
        } else {
            ok = false;
        }
        if (::RegCreateKeyExW(root, key_inproc, 0, nullptr, 0, KEY_WRITE, nullptr, &hk, nullptr) == ERROR_SUCCESS) {
            ok = write_reg_sz(hk, nullptr, dll_path) && ok;
            ok = write_reg_sz(hk, L"ThreadingModel", L"Both") && ok;
            ::RegCloseKey(hk);
        } else {
            ok = false;
        }
    }
    return ok;
}

void unregister_all_under_root(HKEY root) noexcept {
    for (uint32_t i = 0; i < kMaxVirtualCameras; ++i) {
        wchar_t clsid_w[48]{};
        slot_clsid_wstring(i, clsid_w);

        wchar_t inst_path[220]{};
        wchar_t clsid_path[160]{};
        std::swprintf(inst_path, 220, L"Software\\Classes\\CLSID\\%ls\\Instance\\%ls",
                      kVideoInputCategoryClsidStr, clsid_w);
        std::swprintf(clsid_path, 160, L"Software\\Classes\\CLSID\\%ls", clsid_w);
        (void)::RegDeleteTreeW(root, inst_path);
        (void)::RegDeleteTreeW(root, clsid_path);
    }
}

}  // namespace

extern "C" BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_hmodule = hinst;
        ::DisableThreadLibraryCalls(hinst);
    }
    return TRUE;
}

extern "C" STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID* ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    const int slot = match_slot_clsid(rclsid);
    if (slot < 0) return CLASS_E_CLASSNOTAVAILABLE;

    auto* fac = new (std::nothrow) VCamClassFactory(static_cast<uint32_t>(slot));
    if (!fac) return E_OUTOFMEMORY;
    const HRESULT hr = fac->QueryInterface(riid, ppv);
    fac->Release();
    return hr;
}

extern "C" STDAPI DllCanUnloadNow(void) {
    return (g_com_objects.load(std::memory_order_acquire) == 0 &&
            g_server_locks.load(std::memory_order_acquire) == 0)
               ? S_OK
               : S_FALSE;
}

extern "C" STDAPI DllRegisterServer(void) {
    wchar_t dll_path[MAX_PATH * 2]{};
    const DWORD len = ::GetModuleFileNameW(g_hmodule, dll_path, DWORD(MAX_PATH * 2));
    if (len == 0 || len >= DWORD(MAX_PATH * 2)) return E_FAIL;

    // Register COM InprocServer32 for slots 1..9 (HKLM when elevated during Suite Setup, plus HKCU fallback).
    // Note: Category Instances under VideoInputDeviceCategory are registered dynamically per enabled stream
    // by LanVid Monitor so OBS / Windows camera lists stay clean and show only user-enabled Virtual Cameras!
    const bool hklm_ok = register_inproc_under_root(HKEY_LOCAL_MACHINE, dll_path);
    const bool hkcu_ok = register_inproc_under_root(HKEY_CURRENT_USER, dll_path);
    return (hklm_ok || hkcu_ok) ? S_OK : SELFREG_E_CLASS;
}

extern "C" STDAPI DllUnregisterServer(void) {
    unregister_all_under_root(HKEY_CURRENT_USER);
    unregister_all_under_root(HKEY_LOCAL_MACHINE);
    return S_OK;
}
