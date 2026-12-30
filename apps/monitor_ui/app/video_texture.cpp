#include "app/video_texture.hpp"
#include <lanvid/fs_utf8.hpp>

#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <d3d11.h>
#if defined(LVM_HAS_ULLC_D3D11)
#include <ullc/d3d11_receiver.hpp>
#endif
#endif

namespace lvm::ui {

bool VideoTexture::update(SDL_Renderer* renderer, lvm::Monitor& monitor) {
    if (!renderer) return false;
    auto frame = monitor.acquire_latest_frame(last_seq_);
    if (!frame) return false;
    return upload_frame_view(renderer, frame.view());
}

bool VideoTexture::update_source(SDL_Renderer* renderer, lvm::Monitor& monitor, const std::string& source_id) {
    if (!renderer || source_id.empty()) return false;
    auto frame = monitor.acquire_source_frame(source_id, last_seq_);
    if (!frame) return false;
    return upload_frame_view(renderer, frame.view());
}

bool VideoTexture::upload_frame_view(SDL_Renderer* renderer, const LvmFrameView& v) {
    if (!renderer || !v.data || v.width <= 0 || v.height <= 0) {
        return false;
    }

    const SDL_PixelFormat sdl_fmt =
        (v.pixel_format == LVM_PIXEL_RGBA8888) ? SDL_PIXELFORMAT_RGBA32 : SDL_PIXELFORMAT_BGRA32;

    if (!tex_ || width_ != v.width || height_ != v.height || pixel_format_ != v.pixel_format) {
        if (tex_) {
            SDL_DestroyTexture(tex_);
            tex_ = nullptr;
        }
        tex_ = SDL_CreateTexture(renderer, sdl_fmt, SDL_TEXTUREACCESS_STREAMING, v.width, v.height);
        if (!tex_) return false;
        SDL_SetTextureScaleMode(tex_, SDL_SCALEMODE_LINEAR);
        width_ = v.width;
        height_ = v.height;
        pixel_format_ = v.pixel_format;
    }

    void* locked_pixels = nullptr;
    int locked_pitch = 0;
    const size_t row_bytes = size_t(v.width) * 4u;
    if (SDL_LockTexture(tex_, nullptr, &locked_pixels, &locked_pitch) && locked_pixels &&
        locked_pitch >= int(row_bytes)) {
        auto* dst = static_cast<uint8_t*>(locked_pixels);
        const uint8_t* src = v.data;
        const size_t src_stride = (v.stride > 0) ? size_t(v.stride) : row_bytes;
        if (src_stride == size_t(locked_pitch) && src_stride == row_bytes) {
            std::memcpy(dst, src, row_bytes * size_t(v.height));
        } else {
            for (int y = 0; y < v.height; ++y) {
                std::memcpy(dst + size_t(y) * size_t(locked_pitch),
                            src + size_t(y) * src_stride, row_bytes);
            }
        }
        SDL_UnlockTexture(tex_);
        last_seq_ = v.frame_seq;
        has_frame_ = true;
        return true;
    }

    if (SDL_UpdateTexture(tex_, nullptr, v.data, v.stride)) {
        last_seq_ = v.frame_seq;
        has_frame_ = true;
        return true;
    }
    return false;
}

#if defined(_WIN32)
bool VideoTexture::update_d3d11(ID3D11Device* dev, ID3D11DeviceContext* ctx, lvm::Monitor& monitor) {
    if (!dev || !ctx) return false;
    auto frame = monitor.acquire_latest_frame(last_seq_);
    if (!frame) return false;
    return upload_frame_view_d3d11(dev, ctx, frame.view());
}

bool VideoTexture::update_source_d3d11(ID3D11Device* dev, ID3D11DeviceContext* ctx, lvm::Monitor& monitor,
                                       const std::string& source_id) {
    if (!dev || !ctx || source_id.empty()) return false;
    auto frame = monitor.acquire_source_frame(source_id, last_seq_);
    if (!frame) return false;
    return upload_frame_view_d3d11(dev, ctx, frame.view());
}

bool VideoTexture::upload_frame_view_d3d11(ID3D11Device* dev, ID3D11DeviceContext* ctx, const LvmFrameView& v) {
    if (!dev || !ctx || !v.data || v.width <= 0 || v.height <= 0) return false;

    const DXGI_FORMAT fmt =
        (v.pixel_format == LVM_PIXEL_RGBA8888) ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;

    if (!dyn_tex_ || !dyn_srv_ || width_ != v.width || height_ != v.height || pixel_format_ != v.pixel_format) {
        if (dyn_srv_) { dyn_srv_->Release(); dyn_srv_ = nullptr; }
        if (dyn_tex_) { dyn_tex_->Release(); dyn_tex_ = nullptr; }

        D3D11_TEXTURE2D_DESC td{};
        td.Width = UINT(v.width);
        td.Height = UINT(v.height);
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = fmt;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DYNAMIC;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &dyn_tex_)) || !dyn_tex_) return false;
        if (FAILED(dev->CreateShaderResourceView(dyn_tex_, nullptr, &dyn_srv_)) || !dyn_srv_) {
            dyn_tex_->Release();
            dyn_tex_ = nullptr;
            return false;
        }
        width_ = v.width;
        height_ = v.height;
        pixel_format_ = v.pixel_format;
    }

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(dyn_tex_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
    const size_t row_bytes = size_t(v.width) * 4u;
    const size_t src_stride = (v.stride > 0) ? size_t(v.stride) : row_bytes;
    auto* dst = static_cast<uint8_t*>(mapped.pData);
    if (src_stride == size_t(mapped.RowPitch) && src_stride == row_bytes) {
        std::memcpy(dst, v.data, row_bytes * size_t(v.height));
    } else {
        for (int y = 0; y < v.height; ++y) {
            std::memcpy(dst + size_t(y) * size_t(mapped.RowPitch),
                        v.data + size_t(y) * src_stride, row_bytes);
        }
    }
    ctx->Unmap(dyn_tex_, 0);

    active_srv_ = dyn_srv_;
    active_kmt_handle_ = 0;
    last_seq_ = v.frame_seq;
    has_frame_ = true;
    return true;
}

bool VideoTexture::save_ppm_d3d11(ID3D11Device* dev, ID3D11DeviceContext* ctx, const char* path) const {
    if (!dev || !ctx || !path || !*path || !has_frame_) return false;
    ID3D11Texture2D* src_tex = nullptr;
    if (active_kmt_handle_ != 0) {
        for (int i = 0; i < kKmtCacheSlots; ++i) {
            if (opened_kmt_handle_[i] == active_kmt_handle_ && shared_tex_[i] != nullptr) {
                src_tex = shared_tex_[i];
                break;
            }
        }
    } else if (active_srv_ == dyn_srv_) {
        src_tex = dyn_tex_;
    }
    if (!src_tex) return false;

    D3D11_TEXTURE2D_DESC desc{};
    src_tex->GetDesc(&desc);
    if (desc.Width == 0 || desc.Height == 0) return false;

    D3D11_TEXTURE2D_DESC st{};
    st.Width = desc.Width;
    st.Height = desc.Height;
    st.MipLevels = 1;
    st.ArraySize = 1;
    st.Format = desc.Format;
    st.SampleDesc.Count = 1;
    st.Usage = D3D11_USAGE_STAGING;
    st.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

    ID3D11Texture2D* staging = nullptr;
    if (FAILED(dev->CreateTexture2D(&st, nullptr, &staging)) || !staging) return false;
    ctx->CopyResource(staging, src_tex);

    D3D11_MAPPED_SUBRESOURCE mapped{};
    HRESULT mhr = DXGI_ERROR_WAS_STILL_DRAWING;
    for (int tries = 0; tries <= 50; ++tries) {
        mhr = ctx->Map(staging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
        if (SUCCEEDED(mhr) || mhr != DXGI_ERROR_WAS_STILL_DRAWING) break;
        if (tries < 50) ::Sleep(1u);
    }
    if (FAILED(mhr) || !mapped.pData) {
        staging->Release();
        return false;
    }

    FILE* fp = lanvid::fs::wfopen_utf8(path ? std::string_view(path) : std::string_view{}, "wb");
    if (!fp) {
        ctx->Unmap(staging, 0);
        staging->Release();
        return false;
    }

    std::fprintf(fp, "P6\n%u %u\n255\n", unsigned(desc.Width), unsigned(desc.Height));
    const bool is_rgba = (desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM);
    std::vector<uint8_t> row_rgb(size_t(desc.Width) * 3u);
    const auto* base = static_cast<const uint8_t*>(mapped.pData);
    bool ok = true;
    for (UINT y = 0; y < desc.Height; ++y) {
        const uint8_t* srow = base + size_t(y) * size_t(mapped.RowPitch);
        for (UINT x = 0; x < desc.Width; ++x) {
            const uint8_t c0 = srow[x * 4u + 0u];
            const uint8_t c1 = srow[x * 4u + 1u];
            const uint8_t c2 = srow[x * 4u + 2u];
            row_rgb[x * 3u + 0u] = is_rgba ? c0 : c2;
            row_rgb[x * 3u + 1u] = c1;
            row_rgb[x * 3u + 2u] = is_rgba ? c2 : c0;
        }
        if (std::fwrite(row_rgb.data(), 1, row_rgb.size(), fp) != row_rgb.size()) {
            ok = false;
            break;
        }
    }
    std::fclose(fp);
    ctx->Unmap(staging, 0);
    staging->Release();
    return ok;
}

#if defined(LVM_HAS_ULLC_D3D11)
bool VideoTexture::update_ullc_d3d11(ID3D11Device* dev, ullc::UllcD3d11ReceiverEngine& ullc_eng,
                                     ullc::UllcSharedGpuSlot* out_slot,
                                     uint64_t target_capture_qpc_ns) {
    if (!dev) return false;
    ullc::UllcSharedGpuSlot desc{};
    const bool acquired = (target_capture_qpc_ns != 0ull)
                              ? ullc_eng.acquire_shared_frame_for_horizon(last_seq_, target_capture_qpc_ns, desc)
                              : ullc_eng.acquire_latest_shared_frame(last_seq_, desc);
    if (!acquired || desc.dxgi_shared_handle == 0 || desc.width == 0 || desc.height == 0) {
        return false;
    }
    if (out_slot) *out_slot = desc;

    const uint16_t slot_ring_gen = static_cast<uint16_t>((desc.flags >> 16u) & 0xFFFFu);
    if (slot_ring_gen != 0u && slot_ring_gen != opened_ring_gen_) {
        active_srv_ = nullptr;
        for (int i = 0; i < kKmtCacheSlots; ++i) {
            if (shared_srv_[i]) { shared_srv_[i]->Release(); shared_srv_[i] = nullptr; }
            if (shared_tex_[i]) { shared_tex_[i]->Release(); shared_tex_[i] = nullptr; }
            opened_kmt_handle_[i] = 0;
        }
        opened_ring_gen_ = slot_ring_gen;
    }

    const uint32_t kmt_h = static_cast<uint32_t>(desc.dxgi_shared_handle);
    int slot = -1;
    for (int i = 0; i < kKmtCacheSlots; ++i) {
        if (opened_kmt_handle_[i] == kmt_h && shared_srv_[i] != nullptr) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        for (int i = 0; i < kKmtCacheSlots; ++i) {
            if (shared_srv_[i] == nullptr) {
                slot = i;
                break;
            }
        }
        if (slot < 0) {
            slot = int(replace_cursor_ % uint32_t(kKmtCacheSlots));
            ++replace_cursor_;
            if (shared_srv_[slot]) { shared_srv_[slot]->Release(); shared_srv_[slot] = nullptr; }
            if (shared_tex_[slot]) { shared_tex_[slot]->Release(); shared_tex_[slot] = nullptr; }
            opened_kmt_handle_[slot] = 0;
        }

        const HANDLE h_shared = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(kmt_h));
        if (FAILED(dev->OpenSharedResource(h_shared, __uuidof(ID3D11Texture2D),
                                           reinterpret_cast<void**>(&shared_tex_[slot]))) ||
            !shared_tex_[slot]) {
            return false;
        }
        D3D11_TEXTURE2D_DESC tdesc{};
        shared_tex_[slot]->GetDesc(&tdesc);
        const bool slot_is_fp16 = (desc.kmt_pixel_format == 1u) ||
                                  (desc.dxgi_format == static_cast<uint32_t>(DXGI_FORMAT_R16G16B16A16_FLOAT)) ||
                                  (tdesc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT);
        D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
        srvd.Format = slot_is_fp16 ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM;
        srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srvd.Texture2D.MipLevels = 1;
        if (FAILED(dev->CreateShaderResourceView(shared_tex_[slot], &srvd, &shared_srv_[slot])) ||
            !shared_srv_[slot]) {
            shared_tex_[slot]->Release();
            shared_tex_[slot] = nullptr;
            return false;
        }
        opened_kmt_handle_[slot] = kmt_h;
    }

    active_srv_ = shared_srv_[slot];
    active_kmt_handle_ = kmt_h;
    is_fp16_ = (desc.kmt_pixel_format == 1u) ||
               (desc.dxgi_format == static_cast<uint32_t>(DXGI_FORMAT_R16G16B16A16_FLOAT));
    width_ = int(desc.width);
    height_ = int(desc.height);
    last_seq_ = desc.frame_seq;
    has_frame_ = true;
    return true;
}
#endif
#endif

void VideoTexture::swap(VideoTexture& other) noexcept {
    if (this == &other) return;
    std::swap(tex_, other.tex_);
#if defined(_WIN32)
    std::swap(dyn_tex_, other.dyn_tex_);
    std::swap(dyn_srv_, other.dyn_srv_);
    for (int i = 0; i < kKmtCacheSlots; ++i) {
        std::swap(shared_tex_[i], other.shared_tex_[i]);
        std::swap(shared_srv_[i], other.shared_srv_[i]);
        std::swap(opened_kmt_handle_[i], other.opened_kmt_handle_[i]);
    }
    std::swap(opened_ring_gen_, other.opened_ring_gen_);
    std::swap(replace_cursor_, other.replace_cursor_);
    std::swap(active_srv_, other.active_srv_);
#endif
    std::swap(active_kmt_handle_, other.active_kmt_handle_);
    std::swap(width_, other.width_);
    std::swap(height_, other.height_);
    std::swap(pixel_format_, other.pixel_format_);
    std::swap(last_seq_, other.last_seq_);
    std::swap(has_frame_, other.has_frame_);
    std::swap(is_fp16_, other.is_fp16_);
}

void VideoTexture::clear() {
    has_frame_ = false;
    last_seq_ = 0;
#if defined(_WIN32)
    active_srv_ = nullptr;
#endif
    active_kmt_handle_ = 0;
}

void VideoTexture::destroy() {
    if (tex_) {
        SDL_DestroyTexture(tex_);
        tex_ = nullptr;
    }
#if defined(_WIN32)
    active_srv_ = nullptr;
    if (dyn_srv_) { dyn_srv_->Release(); dyn_srv_ = nullptr; }
    if (dyn_tex_) { dyn_tex_->Release(); dyn_tex_ = nullptr; }
    for (int i = 0; i < kKmtCacheSlots; ++i) {
        if (shared_srv_[i]) { shared_srv_[i]->Release(); shared_srv_[i] = nullptr; }
        if (shared_tex_[i]) { shared_tex_[i]->Release(); shared_tex_[i] = nullptr; }
        opened_kmt_handle_[i] = 0;
    }
    opened_ring_gen_ = 0;
#endif
    active_kmt_handle_ = 0;
    width_ = 0;
    height_ = 0;
    pixel_format_ = -1;
    last_seq_ = 0;
    has_frame_ = false;
    is_fp16_ = false;
}

}  // namespace lvm::ui
