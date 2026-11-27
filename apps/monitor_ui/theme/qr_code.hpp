#pragma once
// Self-contained ISO/IEC 18004 QR Code encoder (versions 1..6, ECC level M) & ImGui draw helper.

#include <cstdint>
#include <string>
#include <vector>

namespace lvm::ui {

struct QrCode {
    int size = 0;
    int version = 0;
    std::vector<uint8_t> modules;
    bool dark(int x, int y) const noexcept {
        return x >= 0 && y >= 0 && x < size && y < size && modules[size_t(y) * size_t(size) + size_t(x)] != 0;
    }
};

QrCode qr_encode(const std::string& text);
void draw_qr_box(const std::string& text, float box_px = 180.0f);

}  // namespace lvm::ui
