#pragma once
// LanVid Virtual Camera — Pure Integer Studio Rec.709 Color Conversion, Bilinear Scaling & Standby Slate
// Zero floating-point drift, zero external dependencies, cross-platform testable (Windows / macOS / Linux).

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace lvm::vcam {

inline constexpr uint32_t kMaxVirtualCameras = 9u;
inline constexpr uint32_t kVCamMaxWidth      = 1920u;
inline constexpr uint32_t kVCamMaxHeight     = 1080u;
inline constexpr size_t   kVCamMaxNv12Bytes  = size_t(kVCamMaxWidth) * size_t(kVCamMaxHeight) * 3u / 2u;

inline constexpr uint8_t clamp_u8(int v) noexcept {
    return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
}

// Converts BGRA8 (or RGBA8 when is_rgba=true) to BT.709 Studio-Range NV12 (Y in 16..235, UV in 16..240)
// with proper 2x2 chroma averaging. If src dimensions differ from dst (e.g. 4K -> 1080p), performs nearest/box sample.
inline void bgra_to_nv12_bt709(const uint8_t* src,
                               int src_w,
                               int src_h,
                               int src_stride,
                               bool is_rgba,
                               uint8_t* dst_nv12,
                               int dst_w,
                               int dst_h) noexcept {
    if (!src || !dst_nv12 || src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) return;
    dst_w &= ~1;
    dst_h &= ~1;
    if (dst_w <= 0 || dst_h <= 0) return;
    if (src_stride <= 0) src_stride = src_w * 4;

    uint8_t* dst_y  = dst_nv12;
    uint8_t* dst_uv = dst_nv12 + size_t(dst_w) * size_t(dst_h);

    const int idx_r = is_rgba ? 0 : 2;
    const int idx_g = 1;
    const int idx_b = is_rgba ? 2 : 0;

    // BT.709 Limited/Studio Range (8-bit fixed-point Q8):
    //   Y  = (( 47*R + 157*G +  16*B + 128) >> 8) + 16   (0 -> 16, 255 -> 235 exact)
    //   Cb = ((-26*R -  86*G + 112*B + 128) >> 8) + 128  (neutral -> 128 exact)
    //   Cr = ((112*R - 102*G -  10*B + 128) >> 8) + 128  (neutral -> 128 exact)
    if (src_w == dst_w && src_h == dst_h) {
        for (int y = 0; y < dst_h; y += 2) {
            const uint8_t* srow0 = src + size_t(y) * size_t(src_stride);
            const uint8_t* srow1 = src + size_t(y + 1) * size_t(src_stride);
            uint8_t* yrow0 = dst_y + size_t(y) * size_t(dst_w);
            uint8_t* yrow1 = dst_y + size_t(y + 1) * size_t(dst_w);
            uint8_t* uvrow = dst_uv + size_t(y / 2) * size_t(dst_w);

            for (int x = 0; x < dst_w; x += 2) {
                const uint8_t* p00 = srow0 + x * 4;
                const uint8_t* p01 = p00 + 4;
                const uint8_t* p10 = srow1 + x * 4;
                const uint8_t* p11 = p10 + 4;

                const int r00 = p00[idx_r], g00 = p00[idx_g], b00 = p00[idx_b];
                const int r01 = p01[idx_r], g01 = p01[idx_g], b01 = p01[idx_b];
                const int r10 = p10[idx_r], g10 = p10[idx_g], b10 = p10[idx_b];
                const int r11 = p11[idx_r], g11 = p11[idx_g], b11 = p11[idx_b];

                yrow0[x + 0] = clamp_u8(((47 * r00 + 157 * g00 + 16 * b00 + 128) >> 8) + 16);
                yrow0[x + 1] = clamp_u8(((47 * r01 + 157 * g01 + 16 * b01 + 128) >> 8) + 16);
                yrow1[x + 0] = clamp_u8(((47 * r10 + 157 * g10 + 16 * b10 + 128) >> 8) + 16);
                yrow1[x + 1] = clamp_u8(((47 * r11 + 157 * g11 + 16 * b11 + 128) >> 8) + 16);

                const int r_avg = (r00 + r01 + r10 + r11 + 2) >> 2;
                const int g_avg = (g00 + g01 + g10 + g11 + 2) >> 2;
                const int b_avg = (b00 + b01 + b10 + b11 + 2) >> 2;

                uvrow[x + 0] = clamp_u8(((-26 * r_avg - 86 * g_avg + 112 * b_avg + 128) >> 8) + 128);
                uvrow[x + 1] = clamp_u8(((112 * r_avg - 102 * g_avg - 10 * b_avg + 128) >> 8) + 128);
            }
        }
        return;
    }

    // Scaled path (e.g. 4K LVSP stream -> 1080p NV12 SHM buffer)
    for (int y = 0; y < dst_h; y += 2) {
        const int sy0 = std::min(src_h - 1, (y * src_h) / dst_h);
        const int sy1 = std::min(src_h - 1, ((y + 1) * src_h) / dst_h);
        const uint8_t* srow0 = src + size_t(sy0) * size_t(src_stride);
        const uint8_t* srow1 = src + size_t(sy1) * size_t(src_stride);
        uint8_t* yrow0 = dst_y + size_t(y) * size_t(dst_w);
        uint8_t* yrow1 = dst_y + size_t(y + 1) * size_t(dst_w);
        uint8_t* uvrow = dst_uv + size_t(y / 2) * size_t(dst_w);

        for (int x = 0; x < dst_w; x += 2) {
            const int sx0 = std::min(src_w - 1, (x * src_w) / dst_w);
            const int sx1 = std::min(src_w - 1, ((x + 1) * src_w) / dst_w);
            const uint8_t* p00 = srow0 + sx0 * 4;
            const uint8_t* p01 = srow0 + sx1 * 4;
            const uint8_t* p10 = srow1 + sx0 * 4;
            const uint8_t* p11 = srow1 + sx1 * 4;

            const int r00 = p00[idx_r], g00 = p00[idx_g], b00 = p00[idx_b];
            const int r01 = p01[idx_r], g01 = p01[idx_g], b01 = p01[idx_b];
            const int r10 = p10[idx_r], g10 = p10[idx_g], b10 = p10[idx_b];
            const int r11 = p11[idx_r], g11 = p11[idx_g], b11 = p11[idx_b];

            yrow0[x + 0] = clamp_u8(((47 * r00 + 157 * g00 + 16 * b00 + 128) >> 8) + 16);
            yrow0[x + 1] = clamp_u8(((47 * r01 + 157 * g01 + 16 * b01 + 128) >> 8) + 16);
            yrow1[x + 0] = clamp_u8(((47 * r10 + 157 * g10 + 16 * b10 + 128) >> 8) + 16);
            yrow1[x + 1] = clamp_u8(((47 * r11 + 157 * g11 + 16 * b11 + 128) >> 8) + 16);

            const int r_avg = (r00 + r01 + r10 + r11 + 2) >> 2;
            const int g_avg = (g00 + g01 + g10 + g11 + 2) >> 2;
            const int b_avg = (b00 + b01 + b10 + b11 + 2) >> 2;

            uvrow[x + 0] = clamp_u8(((-26 * r_avg - 87 * g_avg + 112 * b_avg + 128) >> 8) + 128);
            uvrow[x + 1] = clamp_u8(((112 * r_avg - 102 * g_avg - 10 * b_avg + 128) >> 8) + 128);
        }
    }
}

// Fast aspect-preserving (letterbox/pillarbox) bilinear NV12 scaler (e.g. 1920x1080 -> 1280x720 or 720p -> 1080p).
inline void scale_nv12_aspect(const uint8_t* src_nv12,
                              int src_w,
                              int src_h,
                              uint8_t* dst_nv12,
                              int dst_w,
                              int dst_h) noexcept {
    if (!src_nv12 || !dst_nv12 || src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) return;
    dst_w &= ~1;
    dst_h &= ~1;
    src_w &= ~1;
    src_h &= ~1;
    if (src_w == dst_w && src_h == dst_h) {
        std::memcpy(dst_nv12, src_nv12, size_t(dst_w) * size_t(dst_h) * 3u / 2u);
        return;
    }

    uint8_t* dst_y  = dst_nv12;
    uint8_t* dst_uv = dst_nv12 + size_t(dst_w) * size_t(dst_h);
    const uint8_t* src_y  = src_nv12;
    const uint8_t* src_uv = src_nv12 + size_t(src_w) * size_t(src_h);

    // Compute aspect-preserving target rectangle inside dst_w x dst_h (even coordinates)
    int fit_w = dst_w;
    int fit_h = (dst_w * src_h) / src_w;
    if (fit_h > dst_h) {
        fit_h = dst_h;
        fit_w = (dst_h * src_w) / src_h;
    }
    fit_w = std::max(2, fit_w & ~1);
    fit_h = std::max(2, fit_h & ~1);
    const int off_x = ((dst_w - fit_w) / 2) & ~1;
    const int off_y = ((dst_h - fit_h) / 2) & ~1;

    if (fit_w != dst_w || fit_h != dst_h) {
        // Fill studio black bars (Y=16, U=128, V=128)
        std::memset(dst_y, 16, size_t(dst_w) * size_t(dst_h));
        std::memset(dst_uv, 128, size_t(dst_w) * size_t(dst_h / 2));
    }

    // Luma bilinear
    for (int y = 0; y < fit_h; ++y) {
        const int sy_fp = (y * (src_h - 1)) << 8;
        const int sy    = (sy_fp / std::max(1, fit_h - 1));
        const int y0    = std::clamp(sy >> 8, 0, src_h - 1);
        const int y1    = std::min(y0 + 1, src_h - 1);
        const int wy    = sy & 0xFF;
        const int iwy   = 256 - wy;

        const uint8_t* r0 = src_y + size_t(y0) * size_t(src_w);
        const uint8_t* r1 = src_y + size_t(y1) * size_t(src_w);
        uint8_t* drow     = dst_y + size_t(off_y + y) * size_t(dst_w) + off_x;

        for (int x = 0; x < fit_w; ++x) {
            const int sx_fp = (x * (src_w - 1)) << 8;
            const int sx    = (sx_fp / std::max(1, fit_w - 1));
            const int x0    = std::clamp(sx >> 8, 0, src_w - 1);
            const int x1    = std::min(x0 + 1, src_w - 1);
            const int wx    = sx & 0xFF;
            const int iwx   = 256 - wx;

            const int top = r0[x0] * iwx + r0[x1] * wx;
            const int bot = r1[x0] * iwx + r1[x1] * wx;
            drow[x] = static_cast<uint8_t>((top * iwy + bot * wy + 32768) >> 16);
        }
    }

    // Chroma UV bilinear
    const int src_cw = src_w / 2;
    const int src_ch = src_h / 2;
    const int fit_cw = fit_w / 2;
    const int fit_ch = fit_h / 2;
    for (int cy = 0; cy < fit_ch; ++cy) {
        const int sy_fp = (cy * std::max(0, src_ch - 1)) << 8;
        const int sy    = (sy_fp / std::max(1, fit_ch - 1));
        const int y0    = std::clamp(sy >> 8, 0, src_ch - 1);
        const int y1    = std::min(y0 + 1, src_ch - 1);
        const int wy    = sy & 0xFF;
        const int iwy   = 256 - wy;

        const uint8_t* r0 = src_uv + size_t(y0) * size_t(src_w);
        const uint8_t* r1 = src_uv + size_t(y1) * size_t(src_w);
        uint8_t* drow     = dst_uv + size_t((off_y / 2) + cy) * size_t(dst_w) + off_x;

        for (int cx = 0; cx < fit_cw; ++cx) {
            const int sx_fp = (cx * std::max(0, src_cw - 1)) << 8;
            const int sx    = (sx_fp / std::max(1, fit_cw - 1));
            const int x0    = std::clamp(sx >> 8, 0, src_cw - 1);
            const int x1    = std::min(x0 + 1, src_cw - 1);
            const int wx    = sx & 0xFF;
            const int iwx   = 256 - wx;

            const int u_top = r0[x0 * 2 + 0] * iwx + r0[x1 * 2 + 0] * wx;
            const int u_bot = r1[x0 * 2 + 0] * iwx + r1[x1 * 2 + 0] * wx;
            const int v_top = r0[x0 * 2 + 1] * iwx + r0[x1 * 2 + 1] * wx;
            const int v_bot = r1[x0 * 2 + 1] * iwx + r1[x1 * 2 + 1] * wx;

            drow[cx * 2 + 0] = static_cast<uint8_t>((u_top * iwy + u_bot * wy + 32768) >> 16);
            drow[cx * 2 + 1] = static_cast<uint8_t>((v_top * iwy + v_bot * wy + 32768) >> 16);
        }
    }
}

// Converts NV12 (4:2:0) -> YUY2 (4:2:2 packed: Y0, U, Y1, V), top-down.
inline void nv12_to_yuy2(const uint8_t* src_nv12,
                         int w,
                         int h,
                         uint8_t* dst_yuy2,
                         int dst_stride = 0) noexcept {
    if (!src_nv12 || !dst_yuy2 || w <= 0 || h <= 0) return;
    w &= ~1;
    h &= ~1;
    if (dst_stride <= 0) dst_stride = w * 2;
    const uint8_t* src_y  = src_nv12;
    const uint8_t* src_uv = src_nv12 + size_t(w) * size_t(h);

    for (int y = 0; y < h; ++y) {
        const uint8_t* yrow  = src_y + size_t(y) * size_t(w);
        const uint8_t* uvrow = src_uv + size_t(y / 2) * size_t(w);
        uint8_t* drow        = dst_yuy2 + size_t(y) * size_t(dst_stride);
        for (int x = 0; x < w; x += 2) {
            drow[x * 2 + 0] = yrow[x + 0];
            drow[x * 2 + 1] = uvrow[x + 0];
            drow[x * 2 + 2] = yrow[x + 1];
            drow[x * 2 + 3] = uvrow[x + 1];
        }
    }
}

// Converts BT.709 Studio-Range NV12 -> BGRA8 (DirectShow MEDIASUBTYPE_RGB32).
// When dst_bottom_up=true (DirectShow positive biHeight > 0), writes rows bottom-to-top so image is upright!
inline void nv12_to_bgra_bt709(const uint8_t* src_nv12,
                               int w,
                               int h,
                               uint8_t* dst_bgra,
                               int dst_stride,
                               bool dst_bottom_up) noexcept {
    if (!src_nv12 || !dst_bgra || w <= 0 || h <= 0) return;
    w &= ~1;
    h &= ~1;
    if (dst_stride <= 0) dst_stride = w * 4;
    const uint8_t* src_y  = src_nv12;
    const uint8_t* src_uv = src_nv12 + size_t(w) * size_t(h);

    for (int y = 0; y < h; ++y) {
        const uint8_t* yrow  = src_y + size_t(y) * size_t(w);
        const uint8_t* uvrow = src_uv + size_t(y / 2) * size_t(w);
        const int dy         = dst_bottom_up ? (h - 1 - y) : y;
        uint8_t* drow        = dst_bgra + size_t(dy) * size_t(dst_stride);

        for (int x = 0; x < w; x += 2) {
            const int cb = int(uvrow[x + 0]) - 128;
            const int cr = int(uvrow[x + 1]) - 128;
            const int r_add = 459 * cr;
            const int g_add = -55 * cb - 136 * cr;
            const int b_add = 541 * cb;

            for (int k = 0; k < 2; ++k) {
                const int c = std::max(0, int(yrow[x + k]) - 16) * 298;
                uint8_t* px = drow + (x + k) * 4;
                px[0] = clamp_u8((c + b_add + 128) >> 8);
                px[1] = clamp_u8((c + g_add + 128) >> 8);
                px[2] = clamp_u8((c + r_add + 128) >> 8);
                px[3] = 255u;
            }
        }
    }
}

namespace detail {

// Compact 5x7 bitmap glyphs for clean broadcast Standby card ("LANVID CAM 1..9 - STANDBY")
inline uint8_t glyph_row_5x7(char ch, int row) noexcept {
    if (row < 0 || row >= 7) return 0u;
    if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - ('a' - 'A'));
    struct G { char c; uint8_t r[7]; };
    static constexpr G kFont[] = {
        {'A', {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
        {'B', {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},
        {'C', {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}},
        {'D', {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C}},
        {'E', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}},
        {'F', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
        {'G', {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}},
        {'H', {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
        {'I', {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}},
        {'K', {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}},
        {'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
        {'M', {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}},
        {'N', {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}},
        {'O', {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
        {'P', {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},
        {'R', {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},
        {'S', {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}},
        {'T', {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
        {'U', {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
        {'V', {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},
        {'W', {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11}},
        {'X', {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}},
        {'Y', {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}},
        {'0', {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}},
        {'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
        {'2', {0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F}},
        {'3', {0x1F, 0x02, 0x04, 0x06, 0x01, 0x11, 0x0E}},
        {'4', {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}},
        {'5', {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
        {'6', {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}},
        {'7', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
        {'8', {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}},
        {'9', {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},
        {'-', {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}},
        {':', {0x00, 0x04, 0x04, 0x00, 0x04, 0x04, 0x00}},
        {'.', {0x00, 0x00, 0x00, 0x00, 0x00, 0x06, 0x06}},
    };
    for (const auto& g : kFont) {
        if (g.c == ch) return g.r[row];
    }
    return 0u;
}

inline void stamp_nv12_text(uint8_t* dst_y,
                            int w,
                            int h,
                            int start_x,
                            int start_y,
                            int scale,
                            uint8_t luma,
                            const char* text) noexcept {
    if (!dst_y || !text || scale <= 0) return;
    int cx = start_x;
    for (const char* p = text; *p; ++p) {
        for (int r = 0; r < 7; ++r) {
            const uint8_t bits = glyph_row_5x7(*p, r);
            if (!bits) continue;
            for (int c = 0; c < 5; ++c) {
                if ((bits & (1u << (4 - c))) == 0u) continue;
                for (int sy = 0; sy < scale; ++sy) {
                    const int py = start_y + r * scale + sy;
                    if (py < 0 || py >= h) continue;
                    uint8_t* row = dst_y + size_t(py) * size_t(w);
                    for (int sx = 0; sx < scale; ++sx) {
                        const int px = cx + c * scale + sx;
                        if (px >= 0 && px < w) row[px] = luma;
                    }
                }
            }
        }
        cx += 6 * scale;
    }
}

}  // namespace detail

// Renders a dark broadcast studio Standby slate directly into NV12 (`w x h`).
inline void render_standby_nv12(uint8_t* dst_nv12,
                                int w,
                                int h,
                                uint32_t slot_idx_zero_based) noexcept {
    if (!dst_nv12 || w <= 0 || h <= 0) return;
    w &= ~1;
    h &= ~1;
    uint8_t* dst_y  = dst_nv12;
    uint8_t* dst_uv = dst_nv12 + size_t(w) * size_t(h);

    // Subtle vertical dark studio slate gradient (Y = 24..34, cool slate UV = 131, 126)
    for (int y = 0; y < h; ++y) {
        const uint8_t y_val = static_cast<uint8_t>(23 + (y * 10) / std::max(1, h));
        std::memset(dst_y + size_t(y) * size_t(w), y_val, size_t(w));
    }
    for (int cy = 0; cy < h / 2; ++cy) {
        uint8_t* uv = dst_uv + size_t(cy) * size_t(w);
        for (int x = 0; x < w; x += 2) {
            uv[x + 0] = 131u;
            uv[x + 1] = 126u;
        }
    }

    // Center card box with subtle blue accent top rule
    const int card_w = std::min(w - 32, std::max(280, (w * 42) / 100)) & ~1;
    const int card_h = std::min(h - 32, std::max(110, (h * 20) / 100)) & ~1;
    const int x0     = ((w - card_w) / 2) & ~1;
    const int y0     = ((h - card_h) / 2) & ~1;
    for (int y = y0; y < y0 + card_h && y < h; ++y) {
        std::memset(dst_y + size_t(y) * size_t(w) + x0, (y < y0 + 4) ? 112 : 36, size_t(card_w));
    }
    for (int cy = y0 / 2; cy < (y0 + 4) / 2 && cy < h / 2; ++cy) {
        uint8_t* uv = dst_uv + size_t(cy) * size_t(w) + x0;
        for (int x = 0; x < card_w; x += 2) {
            uv[x + 0] = 176u;  // Studio LanVid Blue accent
            uv[x + 1] = 104u;
        }
    }

    char title[48];
    std::snprintf(title, sizeof(title), "LANVID CAM %u", unsigned(slot_idx_zero_based + 1u));
    const char* sub = "STANDBY";

    const int sc1 = std::clamp(w / 420, 2, 5);
    const int sc2 = std::clamp(w / 640, 1, 3);
    const int tw1 = int(std::strlen(title)) * 6 * sc1 - sc1;
    const int tw2 = int(std::strlen(sub)) * 6 * sc2 - sc2;

    detail::stamp_nv12_text(dst_y, w, h, (w - tw1) / 2, y0 + card_h / 2 - 6 * sc1, sc1, 218u, title);
    detail::stamp_nv12_text(dst_y, w, h, (w - tw2) / 2, y0 + card_h / 2 + 2 * sc1, sc2, 146u, sub);
}

}  // namespace lvm::vcam
