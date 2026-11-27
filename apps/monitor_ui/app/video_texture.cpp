#include "app/video_texture.hpp"

#include <cstring>

namespace lvm::ui {

bool VideoTexture::update(SDL_Renderer* renderer, lvm::Monitor& monitor) {
    if (!renderer) return false;
    auto frame = monitor.acquire_latest_frame(last_seq_);
    if (!frame) return false;

    const LvmFrameView& v = frame.view();
    if (!v.data || v.width <= 0 || v.height <= 0) {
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

    // Prefer SDL_LockTexture direct staging upload honoring driver row pitch (zero extra staging
    // copy and strictly immune to Metal/D3D11 row-alignment padding at arbitrary/4K resolutions).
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

void VideoTexture::clear() {
    has_frame_ = false;
    last_seq_ = 0;
}

void VideoTexture::destroy() {
    if (tex_) {
        SDL_DestroyTexture(tex_);
        tex_ = nullptr;
    }
    width_ = 0;
    height_ = 0;
    pixel_format_ = -1;
    last_seq_ = 0;
    has_frame_ = false;
}

}  // namespace lvm::ui
