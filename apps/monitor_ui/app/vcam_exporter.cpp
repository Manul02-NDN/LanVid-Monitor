#include "app/vcam_exporter.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#if defined(_WIN32)
#include <d3d11.h>
#include <d3dcompiler.h>
#endif

namespace lvm::ui {

namespace {

#if defined(_WIN32)
struct alignas(16) CsNv12Params {
    uint32_t src_w;
    uint32_t src_h;
    uint32_t dst_w;
    uint32_t dst_h;
};

static constexpr const char* kHlslBgraToNv12Cs = R"HLSL(
cbuffer Params : register(b0) {
    uint g_src_w;
    uint g_src_h;
    uint g_dst_w;
    uint g_dst_h;
};

Texture2D<float4>   g_src : register(t0);
SamplerState        g_smp : register(s0);
RWByteAddressBuffer g_dst : register(u0);

int3 fetch_rgb255(uint ox, uint oy) {
    float3 c;
    if (g_src_w == g_dst_w && g_src_h == g_dst_h) {
        c = g_src.Load(int3(int(ox), int(oy), 0)).rgb;
    } else {
        float2 uv = float2((float(ox) + 0.5f) / float(g_dst_w),
                           (float(oy) + 0.5f) / float(g_dst_h));
        c = g_src.SampleLevel(g_smp, uv, 0.0f).rgb;
    }
    return int3(round(saturate(c) * 255.0f));
}

uint calc_y_bt709(int3 rgb) {
    int y = ((47 * rgb.r + 157 * rgb.g + 16 * rgb.b + 128) >> 8) + 16;
    return uint(clamp(y, 0, 255));
}

void calc_uv_bt709(int3 a, int3 b, int3 c, int3 d, out uint u_out, out uint v_out) {
    int3 avg = (a + b + c + d + int3(2, 2, 2)) >> 2;
    int cb = ((-26 * avg.r - 86 * avg.g + 112 * avg.b + 128) >> 8) + 128;
    int cr = ((112 * avg.r - 102 * avg.g - 10 * avg.b + 128) >> 8) + 128;
    u_out = uint(clamp(cb, 0, 255));
    v_out = uint(clamp(cr, 0, 255));
}

[numthreads(16, 8, 1)]
void main(uint3 dtid : SV_DispatchThreadID) {
    uint ox = dtid.x * 4u;
    uint oy = dtid.y * 2u;
    if (ox >= g_dst_w || oy >= g_dst_h) return;

    int3 p00 = fetch_rgb255(ox + 0u, oy + 0u);
    int3 p01 = fetch_rgb255(ox + 1u, oy + 0u);
    int3 p02 = fetch_rgb255(ox + 2u, oy + 0u);
    int3 p03 = fetch_rgb255(ox + 3u, oy + 0u);

    int3 p10 = fetch_rgb255(ox + 0u, oy + 1u);
    int3 p11 = fetch_rgb255(ox + 1u, oy + 1u);
    int3 p12 = fetch_rgb255(ox + 2u, oy + 1u);
    int3 p13 = fetch_rgb255(ox + 3u, oy + 1u);

    uint y_row0 = calc_y_bt709(p00)
                | (calc_y_bt709(p01) << 8u)
                | (calc_y_bt709(p02) << 16u)
                | (calc_y_bt709(p03) << 24u);

    uint y_row1 = calc_y_bt709(p10)
                | (calc_y_bt709(p11) << 8u)
                | (calc_y_bt709(p12) << 16u)
                | (calc_y_bt709(p13) << 24u);

    uint u0, v0, u1, v1;
    calc_uv_bt709(p00, p01, p10, p11, u0, v0);
    calc_uv_bt709(p02, p03, p12, p13, u1, v1);
    uint uv_word = u0 | (v0 << 8u) | (u1 << 16u) | (v1 << 24u);

    g_dst.Store(oy * g_dst_w + ox, y_row0);
    g_dst.Store((oy + 1u) * g_dst_w + ox, y_row1);
    g_dst.Store(g_dst_w * g_dst_h + (oy >> 1u) * g_dst_w + ox, uv_word);
}
)HLSL";
#endif

void clamp_export_dimensions(int in_w, int in_h, uint32_t& out_w, uint32_t& out_h) noexcept {
    int w = (in_w > 0) ? in_w : 1920;
    int h = (in_h > 0) ? in_h : 1080;
    if (w > int(lvm::vcam::kVCamMaxWidth) || h > int(lvm::vcam::kVCamMaxHeight)) {
        const double scale = std::min(double(lvm::vcam::kVCamMaxWidth) / double(w),
                                      double(lvm::vcam::kVCamMaxHeight) / double(h));
        w = static_cast<int>(std::lround(double(w) * scale));
        h = static_cast<int>(std::lround(double(h) * scale));
    }
    w = std::clamp(w & ~3, 160, int(lvm::vcam::kVCamMaxWidth));
    h = std::clamp(h & ~1, 120, int(lvm::vcam::kVCamMaxHeight));
    out_w = static_cast<uint32_t>(w);
    out_h = static_cast<uint32_t>(h);
}

}  // namespace

void VCamExportManager::init() {
    if (initialized_) return;
    initialized_      = true;
    driver_available_ = lvm::vcam::is_virtual_camera_driver_available();
    if (driver_available_) {
        (void)lvm::vcam::ensure_vcam_com_server_registered();
    }
    for (size_t i = 0; i < kSlots; ++i) {
        slots_[i].friendly_name = lvm::vcam::format_virtual_camera_friendly_name(uint32_t(i));
    }
}

void VCamExportManager::shutdown() {
#if defined(_WIN32)
    release_d3d11_resources();
    d3d_dev_ = nullptr;
    d3d_ctx_ = nullptr;
#endif
    for (size_t i = 0; i < kSlots; ++i) {
        if (slots_[i].bus.is_open()) {
            slots_[i].bus.mark_writer_stopped();
            slots_[i].bus.close();
        }
        slots_[i].active_readers = 0;
    }
    initialized_ = false;
}

#if defined(_WIN32)
void VCamExportManager::set_d3d11_context(ID3D11Device* dev, ID3D11DeviceContext* ctx) {
    if (d3d_dev_ == dev && d3d_ctx_ == ctx) return;
    release_d3d11_resources();
    d3d_dev_ = dev;
    d3d_ctx_ = ctx;
}

void VCamExportManager::release_d3d11_resources() {
    for (auto& sl : slots_) {
        if (sl.uav_view) { sl.uav_view->Release(); sl.uav_view = nullptr; }
        if (sl.uav_buf)  { sl.uav_buf->Release();  sl.uav_buf  = nullptr; }
        for (auto& st : sl.staging) {
            if (st.buf) { st.buf->Release(); st.buf = nullptr; }
            st.pending = false;
        }
        sl.write_idx = 0;
        sl.read_idx  = 0;
    }
    if (linear_smp_) { linear_smp_->Release(); linear_smp_ = nullptr; }
    if (cb_params_)  { cb_params_->Release();  cb_params_  = nullptr; }
    if (cs_nv12_)    { cs_nv12_->Release();    cs_nv12_    = nullptr; }
}

bool VCamExportManager::ensure_compute_pipeline() {
    if (!d3d_dev_ || !d3d_ctx_) return false;
    if (cs_nv12_ && cb_params_ && linear_smp_) return true;

    ID3DBlob* code_blob = nullptr;
    ID3DBlob* err_blob  = nullptr;
    const HRESULT hr_c = ::D3DCompile(
        kHlslBgraToNv12Cs, std::strlen(kHlslBgraToNv12Cs),
        "cs_bgra_to_nv12", nullptr, nullptr, "main", "cs_5_0",
        D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code_blob, &err_blob);
    if (err_blob) err_blob->Release();
    if (FAILED(hr_c) || !code_blob) return false;

    const HRESULT hr_cs = d3d_dev_->CreateComputeShader(
        code_blob->GetBufferPointer(), code_blob->GetBufferSize(), nullptr, &cs_nv12_);
    code_blob->Release();
    if (FAILED(hr_cs) || !cs_nv12_) return false;

    D3D11_BUFFER_DESC cbd{};
    cbd.ByteWidth      = sizeof(CsNv12Params);
    cbd.Usage          = D3D11_USAGE_DYNAMIC;
    cbd.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
    cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(d3d_dev_->CreateBuffer(&cbd, nullptr, &cb_params_)) || !cb_params_) {
        release_d3d11_resources();
        return false;
    }

    D3D11_SAMPLER_DESC sd{};
    sd.Filter         = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU       = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressV       = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressW       = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sd.MaxLOD         = D3D11_FLOAT32_MAX;
    if (FAILED(d3d_dev_->CreateSamplerState(&sd, &linear_smp_)) || !linear_smp_) {
        release_d3d11_resources();
        return false;
    }
    return true;
}
#endif

bool VCamExportManager::set_slot_enabled(size_t slot_idx, bool enabled, const std::string& camera_name) {
    if (slot_idx >= kSlots) return false;
    if (!initialized_) init();

    auto& sl   = slots_[slot_idx];
    sl.enabled = enabled;

    if (!enabled) {
        (void)lvm::vcam::set_virtual_camera_slot_registered(uint32_t(slot_idx), false);
        sl.registered_in_os = false;
        sl.active_readers   = 0;
        if (sl.bus.is_open()) {
            sl.bus.update_writer_status(false, false, 1920, 1080, 60, 1, camera_name.c_str());
            sl.bus.mark_writer_stopped();
            sl.bus.close();
        }
#if defined(_WIN32)
        if (sl.uav_view) { sl.uav_view->Release(); sl.uav_view = nullptr; }
        if (sl.uav_buf)  { sl.uav_buf->Release();  sl.uav_buf  = nullptr; }
        for (auto& st : sl.staging) {
            if (st.buf) { st.buf->Release(); st.buf = nullptr; }
            st.pending = false;
        }
#endif
        return true;
    }

    if (!sl.bus.is_open()) {
        (void)sl.bus.open(uint32_t(slot_idx), true);
    }
    sl.friendly_name = lvm::vcam::format_virtual_camera_friendly_name(uint32_t(slot_idx), camera_name);
    sl.registered_cam_name = camera_name;
    sl.registered_in_os =
        lvm::vcam::set_virtual_camera_slot_registered(uint32_t(slot_idx), true, camera_name);
    sl.bus.update_writer_status(true, false, 1920, 1080, 60, 1, camera_name.c_str());
    sl.active_readers = sl.bus.active_reader_count();
    return sl.registered_in_os || sl.bus.is_open();
}

bool VCamExportManager::is_slot_enabled(size_t slot_idx) const noexcept {
    return (slot_idx < kSlots) ? slots_[slot_idx].enabled : false;
}

void VCamExportManager::sync_slot_metadata(size_t slot_idx,
                                           bool stream_active,
                                           int width,
                                           int height,
                                           float fps,
                                           const std::string& camera_name,
                                           uint32_t bound_stream_id) {
    if (slot_idx >= kSlots) return;
    auto& sl = slots_[slot_idx];
    if (!sl.enabled) return;

    if (!sl.bus.is_open()) {
        (void)sl.bus.open(uint32_t(slot_idx), true);
    }

    // Update OS DirectShow FriendlyName immediately if a newly discovered/renamed camera took this slot!
    if (!camera_name.empty() && camera_name != sl.registered_cam_name) {
        sl.registered_cam_name = camera_name;
        sl.friendly_name = lvm::vcam::format_virtual_camera_friendly_name(uint32_t(slot_idx), camera_name);
        sl.registered_in_os =
            lvm::vcam::set_virtual_camera_slot_registered(uint32_t(slot_idx), true, camera_name);
    }

    uint32_t out_w = 1920;
    uint32_t out_h = 1080;
    clamp_export_dimensions(width, height, out_w, out_h);
    const uint32_t fps_num = (fps >= 10.0f && fps <= 120.0f) ? static_cast<uint32_t>(std::lround(fps)) : 60u;

    sl.bus.set_bound_stream_id(bound_stream_id);
    sl.bus.update_writer_status(true, stream_active, out_w, out_h, fps_num, 1u, camera_name.c_str());
    sl.active_readers = sl.bus.active_reader_count();
}

uint8_t VCamExportManager::slot_vcam_tally_byte(size_t slot_idx, uint64_t now_qpc_ns) const noexcept {
    if (slot_idx >= kSlots) return 0u;
    const auto& sl = slots_[slot_idx];
    if (!sl.enabled || !sl.bus.is_open()) return 0u;
    return sl.bus.evaluate_vcam_tally_byte(now_qpc_ns, true);
}

void VCamExportManager::maybe_export_d3d11_frame(size_t slot_idx, const VideoTexture& tex,
                                                 uint64_t capture_ts_ns) {
#if defined(_WIN32)
    if (slot_idx >= kSlots || !d3d_dev_ || !d3d_ctx_) return;
    auto& sl = slots_[slot_idx];
    if (!sl.enabled || !sl.bus.is_open()) return;

    // Demand-gated: poll active reader count quickly, skip GPU CS + PCIe staging when 0 readers are open!
    sl.active_readers = sl.bus.active_reader_count();
    if (sl.active_readers == 0u) return;

    ID3D11ShaderResourceView* src_srv = tex.d3d11_srv();
    if (!tex.has_frame() || !src_srv || tex.width() <= 0 || tex.height() <= 0) return;

    // 1. Non-blocking drain of previously submitted staging buffers (`D3D11_MAP_FLAG_DO_NOT_WAIT` = 0.00 ms stall!)
    for (size_t tries = 0; tries < SlotState::kStagingRing; ++tries) {
        auto& rslot = sl.staging[sl.read_idx];
        if (!rslot.pending || !rslot.buf) break;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        const HRESULT hr_m = d3d_ctx_->Map(rslot.buf, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
        if (hr_m == DXGI_ERROR_WAS_STILL_DRAWING) {
            break;  // GPU still finishing DMA; pick up next UI tick without stalling Present!
        }
        if (SUCCEEDED(hr_m) && mapped.pData) {
            (void)sl.bus.publish_nv12_frame(
                static_cast<const uint8_t*>(mapped.pData), rslot.width, rslot.height, rslot.timestamp_ns);
            ++sl.exported_frames;
            d3d_ctx_->Unmap(rslot.buf, 0);
        }
        rslot.pending = false;
        sl.read_idx   = (sl.read_idx + 1u) % SlotState::kStagingRing;
    }

    // 2. Submit new frame ONLY when VideoTexture advanced to a new sequence
    if (tex.last_seq() == sl.last_submitted_seq) return;
    if (!ensure_compute_pipeline()) return;

    // Lazily allocate per-slot UAV + 3x staging flat NV12 buffers (`3.11 MB` each) ONLY when actively read
    const UINT max_bytes = static_cast<UINT>(lvm::vcam::kVCamMaxNv12Bytes);
    if (!sl.uav_buf || !sl.uav_view) {
        if (sl.uav_view) { sl.uav_view->Release(); sl.uav_view = nullptr; }
        if (sl.uav_buf)  { sl.uav_buf->Release();  sl.uav_buf  = nullptr; }

        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth           = max_bytes;
        bd.Usage               = D3D11_USAGE_DEFAULT;
        bd.BindFlags           = D3D11_BIND_UNORDERED_ACCESS;
        bd.MiscFlags           = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        bd.StructureByteStride = 0;
        if (FAILED(d3d_dev_->CreateBuffer(&bd, nullptr, &sl.uav_buf)) || !sl.uav_buf) return;

        D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
        ud.Format                = DXGI_FORMAT_R32_TYPELESS;
        ud.ViewDimension         = D3D11_UAV_DIMENSION_BUFFER;
        ud.Buffer.FirstElement   = 0;
        ud.Buffer.NumElements    = max_bytes / 4u;
        ud.Buffer.Flags          = D3D11_BUFFER_UAV_FLAG_RAW;
        if (FAILED(d3d_dev_->CreateUnorderedAccessView(sl.uav_buf, &ud, &sl.uav_view)) || !sl.uav_view) {
            sl.uav_buf->Release();
            sl.uav_buf = nullptr;
            return;
        }
    }
    for (auto& st : sl.staging) {
        if (!st.buf) {
            D3D11_BUFFER_DESC sbd{};
            sbd.ByteWidth      = max_bytes;
            sbd.Usage          = D3D11_USAGE_STAGING;
            sbd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(d3d_dev_->CreateBuffer(&sbd, nullptr, &st.buf)) || !st.buf) return;
        }
    }

    auto& wslot = sl.staging[sl.write_idx];
    if (wslot.pending) {
        return;  // All 3 staging slots in flight; wait 1 tick without blocking UI
    }

    uint32_t out_w = 1920;
    uint32_t out_h = 1080;
    clamp_export_dimensions(tex.width(), tex.height(), out_w, out_h);

    D3D11_MAPPED_SUBRESOURCE cb_map{};
    if (FAILED(d3d_ctx_->Map(cb_params_, 0, D3D11_MAP_WRITE_DISCARD, 0, &cb_map)) || !cb_map.pData) return;
    auto* cp  = static_cast<CsNv12Params*>(cb_map.pData);
    cp->src_w = static_cast<uint32_t>(tex.width());
    cp->src_h = static_cast<uint32_t>(tex.height());
    cp->dst_w = out_w;
    cp->dst_h = out_h;
    d3d_ctx_->Unmap(cb_params_, 0);

    d3d_ctx_->CSSetShader(cs_nv12_, nullptr, 0);
    d3d_ctx_->CSSetConstantBuffers(0, 1, &cb_params_);
    d3d_ctx_->CSSetSamplers(0, 1, &linear_smp_);
    d3d_ctx_->CSSetShaderResources(0, 1, &src_srv);
    d3d_ctx_->CSSetUnorderedAccessViews(0, 1, &sl.uav_view, nullptr);

    const UINT gx = ((out_w / 4u) + 15u) / 16u;
    const UINT gy = ((out_h / 2u) + 7u) / 8u;
    d3d_ctx_->Dispatch(gx, gy, 1u);

    // Unbind SRV & UAV immediately so ImGui pixel shaders and CopyResource have zero D3D11 hazard conflicts!
    ID3D11UnorderedAccessView* null_uav = nullptr;
    ID3D11ShaderResourceView*  null_srv = nullptr;
    d3d_ctx_->CSSetUnorderedAccessViews(0, 1, &null_uav, nullptr);
    d3d_ctx_->CSSetShaderResources(0, 1, &null_srv);
    d3d_ctx_->CSSetShader(nullptr, nullptr, 0);

    const UINT copy_bytes = static_cast<UINT>(size_t(out_w) * size_t(out_h) * 3u / 2u);
    D3D11_BOX src_box{0u, 0u, 0u, copy_bytes, 1u, 1u};
    d3d_ctx_->CopySubresourceRegion(wslot.buf, 0, 0, 0, 0, sl.uav_buf, 0, &src_box);

    wslot.width           = out_w;
    wslot.height          = out_h;
    wslot.timestamp_ns    = capture_ts_ns;
    wslot.pending         = true;
    sl.write_idx          = (sl.write_idx + 1u) % SlotState::kStagingRing;
    sl.last_submitted_seq = tex.last_seq();
#else
    (void)slot_idx;
    (void)tex;
    (void)capture_ts_ns;
#endif
}

void VCamExportManager::maybe_export_cpu_frame(size_t slot_idx,
                                               const uint8_t* pixels,
                                               int width,
                                               int height,
                                               int stride,
                                               bool is_rgba,
                                               uint64_t frame_seq,
                                               uint64_t capture_ts_ns) {
    if (slot_idx >= kSlots || !pixels || width <= 0 || height <= 0) return;
    auto& sl = slots_[slot_idx];
    if (!sl.enabled || !sl.bus.is_open() || frame_seq == sl.last_submitted_seq) return;

    sl.active_readers = sl.bus.active_reader_count();
    if (sl.active_readers == 0u) return;

    uint32_t out_w = 1920;
    uint32_t out_h = 1080;
    clamp_export_dimensions(width, height, out_w, out_h);

    const bool ok = sl.bus.publish_nv12_inplace(out_w, out_h, capture_ts_ns, [&](uint8_t* dst_nv12, size_t) {
        lvm::vcam::bgra_to_nv12_bt709(pixels, width, height, stride, is_rgba,
                                      dst_nv12, int(out_w), int(out_h));
    });
    if (ok) {
        sl.last_submitted_seq = frame_seq;
        ++sl.exported_frames;
    }
}

VCamSlotStatus VCamExportManager::slot_status(size_t slot_idx) const {
    VCamSlotStatus st{};
    st.driver_available = driver_available_;
    if (slot_idx >= kSlots) return st;
    const auto& sl      = slots_[slot_idx];
    st.enabled          = sl.enabled;
    st.registered_in_os = sl.registered_in_os;
    st.active_readers   = sl.active_readers;
    st.exported_frames  = sl.exported_frames;
    st.friendly_name    = sl.friendly_name;
    return st;
}

}  // namespace lvm::ui
