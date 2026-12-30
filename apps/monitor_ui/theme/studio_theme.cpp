#include "theme/studio_theme.hpp"

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

namespace lvm::ui {

namespace {

constexpr ImVec4 hex(uint32_t rgb, float a = 1.0f) {
    return ImVec4(float((rgb >> 16) & 0xFFu) / 255.0f,
                  float((rgb >> 8) & 0xFFu) / 255.0f,
                  float(rgb & 0xFFu) / 255.0f, a);
}

StudioPalette make_dark_palette() {
    StudioPalette p{};
    p.is_dark = true;
    // Exact hex values sampled from reference LanVid Studio screenshots
    p.bg_canvas = hex(0x1F1F1F);
    p.bg_topbar = hex(0x1F1F1F);
    p.bg_card = hex(0x262626);
    p.bg_card_hover = hex(0x2D2D30);
    p.bg_inset = hex(0x18181A);
    p.bg_pill_track = hex(0x2B2B2E);
    p.bg_pill_active = hex(0x434446);
    p.border = hex(0x343438);
    p.border_subtle = hex(0x2D2D31);

    p.text_primary = hex(0xF2F2F7);
    p.text_secondary = hex(0xA8A8AC);
    p.text_muted = hex(0x78787E);

    p.accent_blue = hex(0x6490E2);
    p.accent_blue_bg = hex(0x27344A);
    p.accent_blue_text = hex(0x88B2FF);

    p.accent_green = hex(0x68CE67);
    p.accent_green_bg = hex(0x1F3524);
    p.accent_green_text = hex(0x68CE67);

    p.accent_purple = hex(0xA46CF5);
    p.accent_amber = hex(0xE5A043);
    p.accent_amber_bg = hex(0x3D2E1B);
    p.accent_red = hex(0xF25F5C);
    p.accent_red_bg = hex(0x3D2223);

    p.btn_primary_bg = hex(0xECECEC);
    p.btn_primary_hover = hex(0xFFFFFF);
    p.btn_primary_text = hex(0x18181A);

    p.btn_secondary_bg = hex(0x2B2B2E);
    p.btn_secondary_hover = hex(0x36363A);

    p.toggle_off_bg = hex(0x3B3B40);
    p.toggle_knob = hex(0xFFFFFF);

    p.logo_circle_bg = hex(0xF2F2F7);
    p.logo_wave_fg = hex(0x1C1C1E);

    p.chart_fill_top = hex(0x4E8BFF, 0.20f);
    p.chart_fill_bot = hex(0x4E8BFF, 0.02f);
    p.chart_grid = hex(0xFFFFFF, 0.06f);
    p.hud_scrim = hex(0x141416, 0.82f);
    return p;
}

StudioPalette make_light_palette() {
    StudioPalette p{};
    p.is_dark = false;
    p.bg_canvas = hex(0xF3F3F6);
    p.bg_topbar = hex(0xFAFAFC);
    p.bg_card = hex(0xFFFFFF);
    p.bg_card_hover = hex(0xF7F7FA);
    p.bg_inset = hex(0xEFEFF4);
    p.bg_pill_track = hex(0xE6E6EC);
    p.bg_pill_active = hex(0xFFFFFF);
    p.border = hex(0xDCDCE2);
    p.border_subtle = hex(0xE8E8EE);

    p.text_primary = hex(0x1C1C1E);
    p.text_secondary = hex(0x525258);
    p.text_muted = hex(0x84848C);

    p.accent_blue = hex(0x3478F6);
    p.accent_blue_bg = hex(0xE5EFFD);
    p.accent_blue_text = hex(0x2362D6);

    p.accent_green = hex(0x2AA844);
    p.accent_green_bg = hex(0xE2F6E7);
    p.accent_green_text = hex(0x1F8A36);

    p.accent_purple = hex(0x8647E5);
    p.accent_amber = hex(0xC97D16);
    p.accent_amber_bg = hex(0xFDF0DC);
    p.accent_red = hex(0xDF3F3B);
    p.accent_red_bg = hex(0xFDE6E6);

    p.btn_primary_bg = hex(0x1C1C1E);
    p.btn_primary_hover = hex(0x303034);
    p.btn_primary_text = hex(0xFFFFFF);

    p.btn_secondary_bg = hex(0xEFEFF4);
    p.btn_secondary_hover = hex(0xE3E3EA);

    p.toggle_off_bg = hex(0xCFCFD6);
    p.toggle_knob = hex(0xFFFFFF);

    p.logo_circle_bg = hex(0x1C1C1E);
    p.logo_wave_fg = hex(0xFFFFFF);

    p.chart_fill_top = hex(0x3478F6, 0.16f);
    p.chart_fill_bot = hex(0x3478F6, 0.01f);
    p.chart_grid = hex(0x000000, 0.07f);
    p.hud_scrim = hex(0x141416, 0.78f);
    return p;
}

std::string find_system_cyrillic_font() {
    namespace fs = std::filesystem;
    const std::vector<const char*> candidates = {
#if defined(__APPLE__)
        "/System/Library/Fonts/SFNS.ttf",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "/System/Library/Fonts/Helvetica.ttc",
#elif defined(_WIN32)
        "C:/Windows/Fonts/segoeui.ttf",
        "C:/Windows/Fonts/arial.ttf",
#else
        "/usr/share/fonts/truetype/inter/Inter-Regular.ttf",
        "/usr/share/fonts/truetype/ubuntu/Ubuntu-R.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/dejavu/DejaVuSans.ttf",
#endif
    };
    for (const char* path : candidates) {
        std::error_code ec;
        if (fs::exists(path, ec)) return std::string(path);
    }
    return {};
}

std::string find_system_symbol_font() {
    namespace fs = std::filesystem;
    const std::vector<const char*> candidates = {
#if defined(_WIN32)
        "C:/Windows/Fonts/seguisym.ttf",
#elif defined(__APPLE__)
        "/System/Library/Fonts/Apple Symbols.ttf",
#else
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
#endif
    };
    for (const char* path : candidates) {
        std::error_code ec;
        if (fs::exists(path, ec)) return std::string(path);
    }
    return {};
}

}  // namespace

const StudioPalette& get_palette(UiThemeMode mode) noexcept {
    static const StudioPalette kDark = make_dark_palette();
    static const StudioPalette kLight = make_light_palette();
    return (mode == UiThemeMode::Light) ? kLight : kDark;
}

void apply_imgui_theme(const StudioPalette& pal, float scale) {
    ImGuiStyle& st = ImGui::GetStyle();
    st = ImGuiStyle();

    st.WindowPadding = ImVec2(0.0f, 0.0f);
    st.FramePadding = ImVec2(10.0f, 6.0f);
    st.CellPadding = ImVec2(8.0f, 6.0f);
    st.ItemSpacing = ImVec2(8.0f, 8.0f);
    st.ItemInnerSpacing = ImVec2(6.0f, 4.0f);
    st.ScrollbarSize = 10.0f;
    st.GrabMinSize = 14.0f;

    st.WindowRounding = 0.0f;
    st.ChildRounding = 12.0f;
    st.FrameRounding = 8.0f;
    st.PopupRounding = 10.0f;
    st.ScrollbarRounding = 6.0f;
    st.GrabRounding = 8.0f;
    st.TabRounding = 8.0f;

    st.WindowBorderSize = 0.0f;
    st.ChildBorderSize = 1.0f;
    st.PopupBorderSize = 1.0f;
    st.FrameBorderSize = 1.0f;

    auto& c = st.Colors;
    c[ImGuiCol_Text] = pal.text_primary;
    c[ImGuiCol_TextDisabled] = pal.text_muted;
    c[ImGuiCol_WindowBg] = pal.bg_canvas;
    c[ImGuiCol_ChildBg] = pal.bg_card;
    c[ImGuiCol_PopupBg] = pal.bg_card;
    c[ImGuiCol_Border] = pal.border;
    c[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_FrameBg] = pal.bg_inset;
    c[ImGuiCol_FrameBgHovered] = pal.bg_card_hover;
    c[ImGuiCol_FrameBgActive] = pal.bg_pill_active;
    c[ImGuiCol_TitleBg] = pal.bg_topbar;
    c[ImGuiCol_TitleBgActive] = pal.bg_topbar;
    c[ImGuiCol_MenuBarBg] = pal.bg_topbar;
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = pal.border;
    c[ImGuiCol_ScrollbarGrabHovered] = pal.text_muted;
    c[ImGuiCol_ScrollbarGrabActive] = pal.text_secondary;
    c[ImGuiCol_CheckMark] = pal.accent_blue;
    c[ImGuiCol_SliderGrab] = pal.toggle_knob;
    c[ImGuiCol_SliderGrabActive] = pal.toggle_knob;
    c[ImGuiCol_Button] = pal.btn_secondary_bg;
    c[ImGuiCol_ButtonHovered] = pal.btn_secondary_hover;
    c[ImGuiCol_ButtonActive] = pal.bg_pill_active;
    c[ImGuiCol_Header] = pal.bg_pill_track;
    c[ImGuiCol_HeaderHovered] = pal.bg_card_hover;
    c[ImGuiCol_HeaderActive] = pal.bg_pill_active;
    c[ImGuiCol_Separator] = pal.border_subtle;
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0.0f, 0.0f, 0.0f, pal.is_dark ? 0.58f : 0.30f);

    st.ScaleAllSizes(std::clamp(scale, 0.75f, 1.50f));
}

StudioFonts load_studio_fonts(float pixel_density) {
    StudioFonts fonts{};
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();

    const float density = std::clamp(pixel_density, 1.0f, 3.0f);
    const std::string font_path = find_system_cyrillic_font();
    const std::string sym_font_path = find_system_symbol_font();

    static ImVector<ImWchar> s_base_ranges;
    static ImVector<ImWchar> s_sym_ranges;
    if (s_base_ranges.empty()) {
        static const ImWchar kExtraRanges[] = {
            0x00A0, 0x00FF,  // Latin-1 Supplement («, », ·, ×)
            0x0400, 0x052F,  // Cyrillic + Ukrainian (І, Ї, Є, Ґ, і, ї, є, ґ)
            0x2010, 0x205E,  // General Punctuation (–, —, …, •, quotes)
            0x2100, 0x218F,  // Letterlike Symbols (№ U+2116)
            0x2190, 0x21FF,  // Arrows (←, →, ↑, ↓)
            0x2200, 0x22FF,  // Mathematical Operators
            0x2300, 0x23FF,  // Misc Technical (⏺)
            0x25A0, 0x25FF,  // Geometric Shapes (■, ▲, ▸, ▼, ▾, ●, ◯)
            0x2600, 0x27BF,  // Misc Symbols & Dingbats (★, ⚙, ⚠, ⚡, ✓, ✔, ✕, ✖)
            0,
        };
        ImFontGlyphRangesBuilder base_b;
        base_b.AddRanges(io.Fonts->GetGlyphRangesDefault());
        base_b.AddRanges(io.Fonts->GetGlyphRangesCyrillic());
        base_b.AddRanges(kExtraRanges);
        base_b.BuildRanges(&s_base_ranges);

        static const ImWchar kSymOnlyRanges[] = {
            0x2010, 0x205E,
            0x2100, 0x218F,
            0x2190, 0x21FF,
            0x2200, 0x22FF,
            0x2300, 0x23FF,
            0x25A0, 0x25FF,
            0x2600, 0x27BF,
            0,
        };
        ImFontGlyphRangesBuilder sym_b;
        sym_b.AddRanges(kSymOnlyRanges);
        sym_b.BuildRanges(&s_sym_ranges);
    }

    auto add_font = [&](float px) -> ImFont* {
        ImFontConfig cfg;
        cfg.OversampleH = 2;
        cfg.OversampleV = 2;
        cfg.PixelSnapH = true;
        cfg.RasterizerDensity = density;
        if (!font_path.empty()) {
            if (ImFont* f = io.Fonts->AddFontFromFileTTF(font_path.c_str(), px, &cfg, s_base_ranges.Data)) {
                if (!sym_font_path.empty()) {
                    ImFontConfig scfg;
                    scfg.MergeMode = true;
                    scfg.OversampleH = 2;
                    scfg.OversampleV = 2;
                    scfg.PixelSnapH = true;
                    scfg.RasterizerDensity = density;
                    io.Fonts->AddFontFromFileTTF(sym_font_path.c_str(), px, &scfg, s_sym_ranges.Data);
                }
                return f;
            }
        }
        cfg.SizePixels = px;
        return io.Fonts->AddFontDefault(&cfg);
    };

    fonts.regular = add_font(14.0f);
    fonts.small = add_font(12.0f);
    fonts.medium = add_font(16.0f);
    fonts.title = add_font(26.0f);
    fonts.kpi = add_font(28.0f);
    io.FontDefault = fonts.regular;
    return fonts;
}

std::string find_system_symbol_font() {
    namespace fs = std::filesystem;
    const std::vector<const char*> candidates = {
#if defined(_WIN32)
        "C:/Windows/Fonts/seguisym.ttf",
#elif defined(__APPLE__)
        "/System/Library/Fonts/Apple Symbols.ttf",
#else
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
#endif
    };
    for (const char* path : candidates) {
        std::error_code ec;
        if (fs::exists(path, ec)) return std::string(path);
    }
    return {};
}

}  // namespace lvm::ui
