#pragma once
// GPU streaming video texture:
//  - On Windows (Direct3D 11 + DXGI_PRESENT_ALLOW_TEARING): opens ULLC v12.2 8-slot KMT shared
//    BGRA8 textures directly via ID3D11Device::OpenSharedResource (0 CPU copy, 0 GPU blit,
//    0 KeyedMutex stall), or maps dynamic BGRA8 textures for standard LanVid streams.
//  - On macOS / Linux: backed by SDL_Renderer (Metal / Vulkan / OpenGL).

#include <SDL3/SDL.h>
#include <cstdint>
#include <imgui.h>

#include "lanvid_monitor/monitor_engine.hpp"

#if defined(_WIN32)
struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11Texture2D;
struct ID3D11ShaderResourceView;
#if defined(LVM_HAS_ULLC_D3D11)
namespace ullc {
class UllcD3d11ReceiverEngine;
struct UllcSharedGpuSlot;
}  // namespace ullc
#endif
#endif

namespace lvm::ui {

class VideoTexture {
public:
    VideoTexture() = default;
    ~VideoTexture() { destroy(); }

    VideoTexture(const VideoTexture&) = delete;
    VideoTexture& operator=(const VideoTexture&) = delete;

    void swap(VideoTexture& other) noexcept;

    // Pulls the newest decoded frame from Monitor and uploads it into SDL_Renderer texture.
    bool update(SDL_Renderer* renderer, lvm::Monitor& monitor);
    bool update_source(SDL_Renderer* renderer, lvm::Monitor& monitor, const std::string& source_id);
    bool upload_frame_view(SDL_Renderer* renderer, const LvmFrameView& v);

#if defined(_WIN32)
    // Native D3D11 upload for standard LanVid CPU frames when running on DXGI_PRESENT_ALLOW_TEARING swapchain.
    bool update_d3d11(ID3D11Device* dev, ID3D11DeviceContext* ctx, lvm::Monitor& monitor);
    bool update_source_d3d11(ID3D11Device* dev, ID3D11DeviceContext* ctx, lvm::Monitor& monitor,
                             const std::string& source_id);
    bool upload_frame_view_d3d11(ID3D11Device* dev, ID3D11DeviceContext* ctx, const LvmFrameView& v);
    bool save_ppm_d3d11(ID3D11Device* dev, ID3D11DeviceContext* ctx, const char* path) const;

#if defined(LVM_HAS_ULLC_D3D11)
    // Zero-copy D3D11 shared-handle acquire for ULLC v12.2 8-slot KMT ring (OpenSharedResource).
    // When `target_capture_qpc_ns != 0`, uses ChronoSync `acquire_shared_frame_for_horizon`.
    bool update_ullc_d3d11(ID3D11Device* dev, ullc::UllcD3d11ReceiverEngine& ullc_eng,
                           ullc::UllcSharedGpuSlot* out_slot = nullptr,
                           uint64_t target_capture_qpc_ns = 0ull);
#endif
#endif

    void clear();
    void destroy();

    SDL_Texture* texture() const noexcept { return tex_; }
#if defined(_WIN32)
    ID3D11ShaderResourceView* d3d11_srv() const noexcept { return active_srv_; }
#endif
    ImTextureID imgui_texture_id() const noexcept {
#if defined(_WIN32)
        if (active_srv_ != nullptr) {
            return reinterpret_cast<ImTextureID>(active_srv_);
        }
#endif
        return reinterpret_cast<ImTextureID>(tex_);
    }

    bool has_frame() const noexcept {
#if defined(_WIN32)
        if (has_frame_ && active_srv_ != nullptr) return true;
#endif
        return has_frame_ && tex_ != nullptr;
    }

    int width() const noexcept { return width_; }
    int height() const noexcept { return height_; }
    uint64_t last_seq() const noexcept { return last_seq_; }
    uint32_t active_shared_kmt_handle() const noexcept { return active_kmt_handle_; }
    bool is_fp16() const noexcept { return is_fp16_; }

private:
    SDL_Texture* tex_ = nullptr;
#if defined(_WIN32)
    ID3D11Texture2D* dyn_tex_ = nullptr;
    ID3D11ShaderResourceView* dyn_srv_ = nullptr;
    // One cached SRV per KMT texture of the 8-slot ULLC shared ring (Gate M6.1); fewer entries would
    // re-open shared textures every frame once consumers read delayed slots.
    static constexpr int kKmtCacheSlots = 8;
    ID3D11Texture2D* shared_tex_[kKmtCacheSlots] = {};
    ID3D11ShaderResourceView* shared_srv_[kKmtCacheSlots] = {};
    uint32_t opened_kmt_handle_[kKmtCacheSlots] = {};
    uint16_t opened_ring_gen_ = 0;
    uint32_t replace_cursor_ = 0;
    ID3D11ShaderResourceView* active_srv_ = nullptr;
#endif
    uint32_t active_kmt_handle_ = 0;
    int width_ = 0;
    int height_ = 0;
    int32_t pixel_format_ = -1;
    uint64_t last_seq_ = 0;
    bool has_frame_ = false;
    bool is_fp16_ = false;
};

}  // namespace lvm::ui
