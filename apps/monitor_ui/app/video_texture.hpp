#pragma once
// GPU streaming video texture backed by SDL_Renderer (Metal on macOS, D3D11 on Windows,
// Vulkan/OpenGL on Linux). Consumes frames directly from lvm::Monitor::acquire_latest_frame().

#include <SDL3/SDL.h>
#include <cstdint>

#include "lanvid_monitor/monitor_engine.hpp"

namespace lvm::ui {

class VideoTexture {
public:
    VideoTexture() = default;
    ~VideoTexture() { destroy(); }

    VideoTexture(const VideoTexture&) = delete;
    VideoTexture& operator=(const VideoTexture&) = delete;

    // Pulls the newest decoded frame from Monitor and uploads it directly into GPU memory.
    // Returns true if a newer frame was uploaded.
    bool update(SDL_Renderer* renderer, lvm::Monitor& monitor);

    void clear();
    void destroy();

    SDL_Texture* texture() const noexcept { return tex_; }
    bool has_frame() const noexcept { return has_frame_ && tex_ != nullptr; }
    int width() const noexcept { return width_; }
    int height() const noexcept { return height_; }
    uint64_t last_seq() const noexcept { return last_seq_; }

private:
    SDL_Texture* tex_ = nullptr;
    int width_ = 0;
    int height_ = 0;
    int32_t pixel_format_ = -1;
    uint64_t last_seq_ = 0;
    bool has_frame_ = false;
};

}  // namespace lvm::ui
