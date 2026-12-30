#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <lanvid/fs_utf8.hpp>
#include <string>
#include <string_view>
#include <vector>

#include "lanvid_monitor/monitor_types.h"

namespace lvm::detail {

inline uint64_t now_steady_us() noexcept {
    using namespace std::chrono;
    return uint64_t(duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
}

template <size_t N>
inline void copy_cstr(char (&dst)[N], std::string_view src) noexcept {
    static_assert(N > 0);
    const size_t n = std::min(src.size(), N - 1);
    if (n > 0) std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

inline const char* current_platform_os() noexcept {
#if defined(_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#elif defined(__linux__)
    return "linux";
#else
    return "unknown";
#endif
}

inline void copy_or_swizzle_pixels(const uint8_t* src, int32_t src_stride, LvmPixelFormat src_fmt,
                                   uint8_t* dst, int32_t dst_stride, LvmPixelFormat dst_fmt,
                                   int32_t width, int32_t height) noexcept {
    if (!src || !dst || width <= 0 || height <= 0) return;
    const size_t row_bytes = size_t(width) * 4u;
    if (src_stride <= 0) src_stride = int32_t(row_bytes);
    if (dst_stride <= 0) dst_stride = int32_t(row_bytes);

    if (src_fmt == dst_fmt) {
        if (src_stride == dst_stride && size_t(src_stride) == row_bytes) {
            std::memcpy(dst, src, row_bytes * size_t(height));
        } else {
            for (int32_t y = 0; y < height; ++y) {
                std::memcpy(dst + size_t(y) * size_t(dst_stride),
                            src + size_t(y) * size_t(src_stride), row_bytes);
            }
        }
        return;
    }

    // BGRA8888 <-> RGBA8888 channel swap (R <-> B)
    for (int32_t y = 0; y < height; ++y) {
        const uint8_t* s = src + size_t(y) * size_t(src_stride);
        uint8_t* d = dst + size_t(y) * size_t(dst_stride);
        for (int32_t x = 0; x < width; ++x) {
            d[x * 4 + 0] = s[x * 4 + 2];
            d[x * 4 + 1] = s[x * 4 + 1];
            d[x * 4 + 2] = s[x * 4 + 0];
            d[x * 4 + 3] = s[x * 4 + 3];
        }
    }
}

inline bool write_ppm_p6(const std::string& path, const uint8_t* data, int32_t width,
                         int32_t height, int32_t stride, LvmPixelFormat fmt) {
    if (path.empty() || !data || width <= 0 || height <= 0) return false;
    if (stride <= 0) stride = width * 4;

    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path target = lanvid::fs::utf8_to_path(path);
    if (target.has_parent_path()) {
        fs::create_directories(target.parent_path(), ec);
    }

    const fs::path tmp = lanvid::fs::utf8_to_path(path + ".tmp");
    std::ofstream out = lanvid::fs::open_ofstream_utf8(path + ".tmp", std::ios::binary | std::ios::trunc);
    if (!out.is_open()) return false;

    char header[64];
    const int hlen = std::snprintf(header, sizeof(header), "P6\n%d %d\n255\n", width, height);
    out.write(header, hlen);

    std::vector<uint8_t> row(size_t(width) * 3u);
    const bool is_bgra = (fmt == LVM_PIXEL_BGRA8888);
    for (int32_t y = 0; y < height; ++y) {
        const uint8_t* s = data + size_t(y) * size_t(stride);
        for (int32_t x = 0; x < width; ++x) {
            if (is_bgra) {
                row[size_t(x) * 3 + 0] = s[size_t(x) * 4 + 2];
                row[size_t(x) * 3 + 1] = s[size_t(x) * 4 + 1];
                row[size_t(x) * 3 + 2] = s[size_t(x) * 4 + 0];
            } else {
                row[size_t(x) * 3 + 0] = s[size_t(x) * 4 + 0];
                row[size_t(x) * 3 + 1] = s[size_t(x) * 4 + 1];
                row[size_t(x) * 3 + 2] = s[size_t(x) * 4 + 2];
            }
        }
        out.write(reinterpret_cast<const char*>(row.data()), std::streamsize(row.size()));
    }
    out.flush();
    if (!out.good()) {
        out.close();
        fs::remove(tmp, ec);
        return false;
    }
    out.close();

    fs::remove(target, ec);
    ec.clear();
    fs::rename(tmp, target, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

}  // namespace lvm::detail
