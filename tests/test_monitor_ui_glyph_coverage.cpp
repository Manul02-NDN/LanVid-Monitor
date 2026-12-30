#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <imgui.h>

#include "theme/studio_theme.hpp"

namespace {

// Minimal UTF-8 decoder for string literal scanning
uint32_t next_utf8(const std::string& s, size_t& i) {
    const unsigned char c0 = static_cast<unsigned char>(s[i]);
    if (c0 < 0x80u) { ++i; return c0; }
    if ((c0 & 0xE0u) == 0xC0u && i + 1 < s.size()) {
        uint32_t cp = ((c0 & 0x1Fu) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu);
        i += 2;
        return cp;
    }
    if ((c0 & 0xF0u) == 0xE0u && i + 2 < s.size()) {
        uint32_t cp = ((c0 & 0x0Fu) << 12) |
                      ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 6) |
                      (static_cast<unsigned char>(s[i + 2]) & 0x3Fu);
        i += 3;
        return cp;
    }
    if ((c0 & 0xF8u) == 0xF0u && i + 3 < s.size()) {
        uint32_t cp = ((c0 & 0x07u) << 18) |
                      ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 12) |
                      ((static_cast<unsigned char>(s[i + 2]) & 0x3Fu) << 6) |
                      (static_cast<unsigned char>(s[i + 3]) & 0x3Fu);
        i += 4;
        return cp;
    }
    ++i;
    return 0xFFFDu;
}

void extract_string_literal_codepoints(const std::string& src, std::set<uint32_t>& out) {
    bool in_str = false;
    bool in_line_comment = false;
    bool in_block_comment = false;
    for (size_t i = 0; i < src.size();) {
        if (in_line_comment) {
            if (src[i] == '\n') in_line_comment = false;
            ++i;
            continue;
        }
        if (in_block_comment) {
            if (src[i] == '*' && i + 1 < src.size() && src[i + 1] == '/') {
                in_block_comment = false;
                i += 2;
            } else {
                ++i;
            }
            continue;
        }
        if (!in_str) {
            if (src[i] == '/' && i + 1 < src.size() && src[i + 1] == '/') {
                in_line_comment = true;
                i += 2;
                continue;
            }
            if (src[i] == '/' && i + 1 < src.size() && src[i + 1] == '*') {
                in_block_comment = true;
                i += 2;
                continue;
            }
            if (src[i] == '"') {
                in_str = true;
            }
            ++i;
            continue;
        }
        // Inside string literal
        if (src[i] == '\\' && i + 1 < src.size()) {
            i += 2; // skip escaped char
            continue;
        }
        if (src[i] == '"') {
            in_str = false;
            ++i;
            continue;
        }
        uint32_t cp = next_utf8(src, i);
        if (cp >= 0x20u && cp != 0x7Fu) {
            out.insert(cp);
        }
    }
}

}  // namespace

int main() {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();

    lvm::ui::StudioFonts fonts = lvm::ui::load_studio_fonts(1.0f);
    ImGuiIO& io = ImGui::GetIO();
    unsigned char* tex_pixels = nullptr;
    int tex_w = 0, tex_h = 0;
    io.Fonts->GetTexDataAsRGBA32(&tex_pixels, &tex_w, &tex_h);

    if (!fonts.regular || !tex_pixels || tex_w <= 0 || tex_h <= 0) {
        std::cerr << "FAIL: ImFontAtlas failed to build\n";
        ImGui::DestroyContext();
        return 1;
    }

    // 1. Scan ALL .hpp and .cpp files in apps/monitor_ui/
    namespace fs = std::filesystem;
    std::set<uint32_t> ui_cps;
    int files_scanned = 0;
    const fs::path ui_root(LVM_MONITOR_UI_SRC_DIR);
    for (const auto& entry : fs::recursive_directory_iterator(ui_root)) {
        if (!entry.is_regular_file()) continue;
        const auto ext = entry.path().extension().string();
        if (ext != ".cpp" && ext != ".hpp" && ext != ".h") continue;
        std::ifstream ifs(entry.path(), std::ios::binary);
        if (!ifs.is_open()) continue;
        std::ostringstream ss;
        ss << ifs.rdbuf();
        extract_string_literal_codepoints(ss.str(), ui_cps);
        ++files_scanned;
    }

    // 2. Also explicitly verify key typography & symbol glyphs (Ukrainian + arrows + technical)
    const uint32_t required_extras[] = {
        0x2116u, // №
        0x25BEu, // ▾
        0x25CFu, // ●
        0x2605u, // ★
        0x2192u, // →
        0x2014u, // —
        0x2013u, // –
        0x2022u, // •
        0x2026u, // …
        0x00ABu, // «
        0x00BBu, // »
        0x00D7u, // ×
        0x2713u, // ✓
        0x2699u, // ⚙
        0x26A0u, // ⚠
    };
    for (uint32_t cp : required_extras) ui_cps.insert(cp);

    int missing = 0;
    for (uint32_t cp : ui_cps) {
        if (cp > 0xFFFFu || fonts.regular->FindGlyphNoFallback(static_cast<ImWchar>(cp)) == nullptr) {
            std::cerr << "MISSING GLYPH: U+" << std::hex << cp << std::dec << "\n";
            ++missing;
        }
    }

    ImGui::DestroyContext();
    if (missing > 0) {
        std::cerr << "FAIL: " << missing << " UI codepoint(s) fell back to '?' across " << files_scanned << " files\n";
        return 1;
    }

    std::cout << "PASS: test_monitor_ui_glyph_coverage (files=" << files_scanned
              << ", unique_codepoints=" << ui_cps.size()
              << ", missing_glyphs=0, atlas=" << tex_w << "x" << tex_h << ")\n";
    return 0;
}
