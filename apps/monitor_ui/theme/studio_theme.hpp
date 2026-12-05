#pragma once
// Dual-theme (Dark Studio + Light Studio) color tokens matching the 4 LanVid reference screenshots,
// plus Retina HiDPI font loading with full Latin + Ukrainian Cyrillic glyph coverage.

#include <imgui.h>

#include "app/app_state.hpp"

namespace lvm::ui {

struct StudioPalette {
    ImVec4 bg_canvas;
    ImVec4 bg_topbar;
    ImVec4 bg_card;
    ImVec4 bg_card_hover;
    ImVec4 bg_inset;
    ImVec4 bg_pill_track;
    ImVec4 bg_pill_active;
    ImVec4 border;
    ImVec4 border_subtle;

    ImVec4 text_primary;
    ImVec4 text_secondary;
    ImVec4 text_muted;

    ImVec4 accent_blue;
    ImVec4 accent_blue_bg;
    ImVec4 accent_blue_text;

    ImVec4 accent_green;
    ImVec4 accent_green_bg;
    ImVec4 accent_green_text;

    ImVec4 accent_purple;
    ImVec4 accent_amber;
    ImVec4 accent_amber_bg;
    ImVec4 accent_red;
    ImVec4 accent_red_bg;

    ImVec4 btn_primary_bg;
    ImVec4 btn_primary_hover;
    ImVec4 btn_primary_text;

    ImVec4 btn_secondary_bg;
    ImVec4 btn_secondary_hover;

    ImVec4 toggle_off_bg;
    ImVec4 toggle_knob;

    ImVec4 logo_circle_bg;
    ImVec4 logo_wave_fg;

    ImVec4 chart_fill_top;
    ImVec4 chart_fill_bot;
    ImVec4 chart_grid;
    ImVec4 hud_scrim;

    bool is_dark = true;
};

#ifdef small
#undef small
#endif

struct StudioFonts {
    ImFont* regular = nullptr;  // 14 px
    ImFont* small = nullptr;    // 12 px
    ImFont* medium = nullptr;   // 16 px
    ImFont* title = nullptr;    // 26 px
    ImFont* kpi = nullptr;      // 28 px
};

const StudioPalette& get_palette(UiThemeMode mode) noexcept;
void apply_imgui_theme(const StudioPalette& pal, float scale);
StudioFonts load_studio_fonts(float pixel_density);

inline ImU32 to_u32(const ImVec4& c) noexcept {
    return ImGui::ColorConvertFloat4ToU32(c);
}

inline ImU32 with_alpha(const ImVec4& c, float a) noexcept {
    return ImGui::ColorConvertFloat4ToU32(ImVec4(c.x, c.y, c.z, a));
}

}  // namespace lvm::ui
