#include "views/top_bar_view.hpp"

#include <algorithm>
#include <cstdio>
#include <imgui.h>

#include "theme/i18n.hpp"
#include "theme/studio_icons.hpp"

namespace lvm::ui {

void render_top_bar(AppState& state, const StudioPalette& pal, const StudioFonts& fonts,
                    const TopBarCallbacks& cbs) {
    const float win_w = ImGui::GetWindowWidth();
    const float bar_h = 54.0f;
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + win_w, p0.y + bar_h);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    dl->AddRectFilled(p0, p1, to_u32(pal.bg_topbar));
    dl->AddLine(ImVec2(p0.x, p1.y - 1.0f), ImVec2(p1.x, p1.y - 1.0f), to_u32(pal.border_subtle), 1.0f);

    const float cy = p0.y + bar_h * 0.5f;

    // ---- Left: Circular LanVid wave emblem + brand name ----
    const float left_x = p0.x + 20.0f;
    draw_logo_mark(dl, ImVec2(left_x + 11.0f, cy), 11.0f,
                   to_u32(pal.logo_circle_bg), to_u32(pal.logo_wave_fg));

    if (fonts.medium) ImGui::PushFont(fonts.medium);
    const char* brand = tr(state.lang, Str::AppTitle);
    const ImVec2 bsz = ImGui::CalcTextSize(brand);
    dl->AddText(ImVec2(left_x + 30.0f, cy - bsz.y * 0.5f), to_u32(pal.text_primary), brand);
    if (fonts.medium) ImGui::PopFont();

    // Subtle "Monitor" tag next to LanVid (hide on very compact windows < 760 px)
    float brand_end_x = left_x + 30.0f + bsz.x + 8.0f;
    if (win_w >= 760.0f) {
        if (fonts.small) ImGui::PushFont(fonts.small);
        const char* sub_tag = "Monitor";
        const ImVec2 ssz = ImGui::CalcTextSize(sub_tag);
        const ImVec2 tp0(brand_end_x, cy - (ssz.y + 4.0f) * 0.5f);
        const ImVec2 tp1(tp0.x + ssz.x + 12.0f, tp0.y + ssz.y + 4.0f);
        dl->AddRectFilled(tp0, tp1, to_u32(pal.bg_pill_track), 6.0f);
        dl->AddText(ImVec2(tp0.x + 6.0f, tp0.y + 2.0f), to_u32(pal.text_secondary), sub_tag);
        brand_end_x = tp1.x + 10.0f;
        if (fonts.small) ImGui::PopFont();
    }

    // ---- Visible Top-Bar File Menu ("Файли ▾") + Quick Snapshot Button ("Знімок") ----
    float files_end_x = brand_end_x;
    {
        const float fbtn_h = 28.0f;
        const char* files_lbl = (state.lang == UiLang::Uk) ? "Файли ▾" : "Files ▾";
        const ImVec2 flsz = ImGui::CalcTextSize(files_lbl);
        const float files_w = flsz.x + 18.0f;
        const ImVec2 fa(files_end_x, cy - fbtn_h * 0.5f);
        const ImVec2 fb(fa.x + files_w, fa.y + fbtn_h);
        ImGui::SetCursorScreenPos(fa);
        if (ImGui::InvisibleButton("##topbar_files_btn", ImVec2(files_w, fbtn_h))) {
            ImGui::OpenPopup("##topbar_files_menu");
        }
        const bool fhov = ImGui::IsItemHovered();
        const bool fopen = ImGui::IsPopupOpen("##topbar_files_menu");
        if (fhov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        dl->AddRectFilled(fa, fb, to_u32((fhov || fopen) ? pal.bg_pill_active : pal.bg_pill_track), 7.5f);
        dl->AddRect(fa, fb, to_u32(fopen ? pal.accent_blue : pal.border), 7.5f);
        dl->AddText(ImVec2(fa.x + 9.0f, cy - flsz.y * 0.5f),
                    to_u32((fhov || fopen) ? pal.text_primary : pal.text_secondary), files_lbl);
        files_end_x = fb.x + 6.0f;

        // Quick 1-click Snapshot button next to Files menu (on windows >= 860 px)
        if (win_w >= 860.0f) {
            const char* snap_lbl = (state.lang == UiLang::Uk) ? "Знімок (S)" : "Snapshot (S)";
            const ImVec2 snsz = ImGui::CalcTextSize(snap_lbl);
            const float snap_w = snsz.x + 16.0f;
            const ImVec2 sa(files_end_x, cy - fbtn_h * 0.5f);
            const ImVec2 sb(sa.x + snap_w, sa.y + fbtn_h);
            ImGui::SetCursorScreenPos(sa);
            if (ImGui::InvisibleButton("##topbar_snap_btn", ImVec2(snap_w, fbtn_h))) {
                if (cbs.on_save_snapshot) cbs.on_save_snapshot();
            }
            const bool shov = ImGui::IsItemHovered();
            if (shov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            dl->AddRectFilled(sa, sb, to_u32(shov ? pal.accent_blue_bg : pal.bg_pill_track), 7.5f);
            dl->AddRect(sa, sb, to_u32(shov ? pal.accent_blue : pal.border), 7.5f);
            dl->AddText(ImVec2(sa.x + 8.0f, cy - snsz.y * 0.5f),
                        to_u32(shov ? pal.accent_blue_text : pal.text_secondary), snap_lbl);
            files_end_x = sb.x + 8.0f;
        }

        // Top-Z-Layer Files Popup Menu
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 9.0f));
        if (ImGui::BeginPopup("##topbar_files_menu")) {
            const bool uk = (state.lang == UiLang::Uk);
            if (ImGui::MenuItem(uk ? "Зробити знімок кадру" : "Take Frame Snapshot", "S / Ctrl+S")) {
                if (cbs.on_save_snapshot) cbs.on_save_snapshot();
            }
            if (ImGui::MenuItem(uk ? "Відкрити папку знімків у Провіднику" : "Open Snapshots Folder in Explorer")) {
                if (cbs.on_open_snapshot_dir) cbs.on_open_snapshot_dir();
            }
            if (ImGui::MenuItem(uk ? "Змінити папку знімків..." : "Change Snapshots Folder...")) {
                if (cbs.on_pick_snapshot_dir) cbs.on_pick_snapshot_dir();
            }
            if (!state.snapshot_dir.empty()) {
                if (fonts.small) ImGui::PushFont(fonts.small);
                ImGui::TextColored(pal.text_muted, "  %s", state.snapshot_dir.c_str());
                if (fonts.small) ImGui::PopFont();
            }
            ImGui::Separator();
            if (ImGui::MenuItem(uk ? "Відкрити конфігурацію камер (.lvmon)..." : "Open Camera Preset (.lvmon)...", "Ctrl+O")) {
                if (cbs.on_open_camera_preset) cbs.on_open_camera_preset();
            }
            if (ImGui::MenuItem(uk ? "Зберегти конфігурацію камер як..." : "Save Camera Preset As...", "Ctrl+Shift+S")) {
                if (cbs.on_save_camera_preset_as) cbs.on_save_camera_preset_as();
            }
            if (!state.active_preset_name.empty()) {
                if (fonts.small) ImGui::PushFont(fonts.small);
                ImGui::TextColored(pal.accent_blue_text, uk ? "  Профіль: %s" : "  Preset: %s",
                                   state.active_preset_name.c_str());
                if (fonts.small) ImGui::PopFont();
            }
            ImGui::Separator();
            if (ImGui::MenuItem(uk ? "Експорт звіту діагностики (.lvdiag)..." : "Export Diagnostics Report (.lvdiag)...")) {
                if (cbs.on_export_diagnostics) cbs.on_export_diagnostics();
            }
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar();
    }

    // ---- Center: Segmented Navigation Pill Bar (Монітор | Джерела | Моніторинг) ----
    struct TabItem {
        ActiveTab tab;
        const char* label;
    };
    const TabItem tabs[3] = {
        {ActiveTab::Monitor, tr(state.lang, Str::TabMonitor)},
        {ActiveTab::Sources, tr(state.lang, Str::TabSources)},
        {ActiveTab::Telemetry, tr(state.lang, Str::TabTelemetry)},
    };

    const uint32_t total_online_sources =
        count_visible_legacy_sources(state.sources, state.ullc_cameras) + uint32_t(state.ullc_cameras.size());

    const float tab_h = 34.0f;
    const float inner_pad = 3.0f;
    const float icon_w = 16.0f;
    float tab_widths[3]{};
    float pill_w = inner_pad * 2.0f;
    for (int i = 0; i < 3; ++i) {
        const ImVec2 tsz = ImGui::CalcTextSize(tabs[i].label);
        tab_widths[i] = tsz.x + icon_w + 30.0f;
        if (i == 1 && total_online_sources > 0) {
            tab_widths[i] += 20.0f;
        }
        pill_w += tab_widths[i];
    }

    const float left_guard = files_end_x + 8.0f;
    const float pill_x = std::max(left_guard, p0.x + (win_w - pill_w) * 0.5f);
    const float pill_y = cy - tab_h * 0.5f;
    dl->AddRectFilled(ImVec2(pill_x, pill_y), ImVec2(pill_x + pill_w, pill_y + tab_h),
                      to_u32(pal.bg_pill_track), 10.0f);
    dl->AddRect(ImVec2(pill_x, pill_y), ImVec2(pill_x + pill_w, pill_y + tab_h),
                to_u32(pal.border), 10.0f);

    float tx = pill_x + inner_pad;
    for (int i = 0; i < 3; ++i) {
        const float tw = tab_widths[i];
        const ImVec2 a(tx, pill_y + inner_pad);
        const ImVec2 b(tx + tw, pill_y + tab_h - inner_pad);
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID(100 + i);
        const bool clicked = ImGui::InvisibleButton("##navtab", ImVec2(tw, tab_h - inner_pad * 2.0f));
        const bool hovered = ImGui::IsItemHovered();
        if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (clicked && state.tab != tabs[i].tab) {
            state.tab = tabs[i].tab;
            if (cbs.on_tab_changed) cbs.on_tab_changed(state.tab);
        }
        const bool active = (state.tab == tabs[i].tab);
        if (active) {
            dl->AddRectFilled(a, b, to_u32(pal.bg_pill_active), 7.5f);
            if (!pal.is_dark) dl->AddRect(a, b, to_u32(pal.border), 7.5f);
        } else if (hovered) {
            dl->AddRectFilled(a, b, with_alpha(pal.bg_pill_active, 0.45f), 7.5f);
        }

        const ImU32 fg = to_u32(active ? pal.text_primary : pal.text_secondary);
        const ImVec2 tsz = ImGui::CalcTextSize(tabs[i].label);
        const float content_w = icon_w + 7.0f + tsz.x +
                                ((i == 1 && total_online_sources > 0) ? 20.0f : 0.0f);
        const float cx0 = a.x + (tw - content_w) * 0.5f;
        const float tcy = (a.y + b.y) * 0.5f;
        const ImVec2 ic(cx0 + icon_w * 0.5f, tcy);
        if (i == 0) draw_icon_monitor(dl, ic, 13.5f, fg);
        else if (i == 1) draw_icon_devices(dl, ic, 14.0f, fg);
        else draw_icon_telemetry(dl, ic, 13.5f, fg);

        dl->AddText(ImVec2(cx0 + icon_w + 7.0f, tcy - tsz.y * 0.5f), fg, tabs[i].label);

        if (i == 1 && total_online_sources > 0) {
            char cnt[12];
            std::snprintf(cnt, sizeof(cnt), "%u", total_online_sources);
            if (fonts.small) ImGui::PushFont(fonts.small);
            const ImVec2 csz = ImGui::CalcTextSize(cnt);
            const float bx = cx0 + icon_w + 7.0f + tsz.x + 6.0f;
            dl->AddRectFilled(ImVec2(bx, tcy - 8.0f), ImVec2(bx + std::max(16.0f, csz.x + 8.0f), tcy + 8.0f),
                              to_u32(pal.accent_blue_bg), 8.0f);
            dl->AddText(ImVec2(bx + (std::max(16.0f, csz.x + 8.0f) - csz.x) * 0.5f, tcy - csz.y * 0.5f),
                        to_u32(pal.accent_blue_text), cnt);
            if (fonts.small) ImGui::PopFont();
        }
        ImGui::PopID();
        tx += tw;
    }

    // ---- Right: Status Pill + UI Scale (- 100% +) + Fullscreen + Theme + More (...) ----
    float rx = p1.x - 16.0f;
    const float icon_btn = 28.0f;

    // 1. Overflow menu (...)
    rx -= icon_btn;
    {
        const ImVec2 a(rx, cy - icon_btn * 0.5f);
        ImGui::SetCursorScreenPos(a);
        if (ImGui::InvisibleButton("##more_btn", ImVec2(icon_btn, icon_btn))) {
            ImGui::OpenPopup("##topbar_overflow");
        }
        const bool hov = ImGui::IsItemHovered();
        if (hov) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            dl->AddRectFilled(a, ImVec2(a.x + icon_btn, a.y + icon_btn), to_u32(pal.bg_pill_track), 7.0f);
        }
        draw_icon_more(dl, ImVec2(a.x + icon_btn * 0.5f, cy), 14.0f,
                       to_u32(hov ? pal.text_primary : pal.text_secondary));
    }

    // Overflow popup menu
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
    if (ImGui::BeginPopup("##topbar_overflow")) {
        ImGui::TextColored(pal.text_muted, "%s", tr(state.lang, Str::MenuLanguage));
        if (ImGui::MenuItem("Українська", nullptr, state.lang == UiLang::Uk)) {
            state.lang = UiLang::Uk;
            if (cbs.on_lang_changed) cbs.on_lang_changed(UiLang::Uk);
        }
        if (ImGui::MenuItem("English", nullptr, state.lang == UiLang::En)) {
            state.lang = UiLang::En;
            if (cbs.on_lang_changed) cbs.on_lang_changed(UiLang::En);
        }
        ImGui::Separator();
        if (ImGui::MenuItem(state.theme == UiThemeMode::Dark ? tr(state.lang, Str::MenuThemeLight)
                                                             : tr(state.lang, Str::MenuThemeDark))) {
            if (cbs.on_toggle_theme) cbs.on_toggle_theme();
        }
        if (ImGui::MenuItem(tr(state.lang, Str::MenuCleanFeed), "F", state.fullscreen)) {
            if (cbs.on_toggle_fullscreen) cbs.on_toggle_fullscreen();
        }
        if (ImGui::MenuItem(tr(state.lang, Str::MenuPinHud), nullptr, state.hud_pinned)) {
            state.hud_pinned = !state.hud_pinned;
            if (cbs.on_hud_pin_changed) cbs.on_hud_pin_changed();
        }
        if (ImGui::MenuItem(tr(state.lang, Str::MenuResetScale))) {
            if (cbs.on_scale_changed) cbs.on_scale_changed(1.0f);
        }
        ImGui::Separator();
        if (ImGui::MenuItem(tr(state.lang, Str::MenuSaveConfig))) {
            if (cbs.on_save_config) cbs.on_save_config();
        }
        ImGui::Separator();
        ImGui::TextColored(pal.text_muted, "LanVid Monitor v%s · SDK v%s (%s)",
                           state.runtime_info.monitor_version, state.runtime_info.sdk_version,
                           state.runtime_info.simd_info);
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();

    // 2. Theme toggle button (moon/sun)
    rx -= (icon_btn + 4.0f);
    {
        const ImVec2 a(rx, cy - icon_btn * 0.5f);
        ImGui::SetCursorScreenPos(a);
        if (ImGui::InvisibleButton("##theme_btn", ImVec2(icon_btn, icon_btn))) {
            if (cbs.on_toggle_theme) cbs.on_toggle_theme();
        }
        const bool hov = ImGui::IsItemHovered();
        if (hov) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            dl->AddRectFilled(a, ImVec2(a.x + icon_btn, a.y + icon_btn), to_u32(pal.bg_pill_track), 7.0f);
        }
        draw_icon_theme(dl, ImVec2(a.x + icon_btn * 0.5f, cy), 14.0f,
                        to_u32(hov ? pal.text_primary : pal.text_secondary),
                        state.theme == UiThemeMode::Dark);
    }

    // 3. Fullscreen Clean Feed toggle button
    rx -= (icon_btn + 4.0f);
    {
        const ImVec2 a(rx, cy - icon_btn * 0.5f);
        ImGui::SetCursorScreenPos(a);
        if (ImGui::InvisibleButton("##fs_btn", ImVec2(icon_btn, icon_btn))) {
            if (cbs.on_toggle_fullscreen) cbs.on_toggle_fullscreen();
        }
        const bool hov = ImGui::IsItemHovered();
        if (hov) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            dl->AddRectFilled(a, ImVec2(a.x + icon_btn, a.y + icon_btn), to_u32(pal.bg_pill_track), 7.0f);
        }
        draw_icon_fullscreen(dl, ImVec2(a.x + icon_btn * 0.5f, cy), 14.0f,
                             to_u32(hov ? pal.text_primary : pal.text_secondary), state.fullscreen);
    }

    // 4. UI Scale Pill (- 100% +) — hide cleanly on narrow windows so it never overlaps center tabs
    const float scale_w = 88.0f;
    const float scale_h = 26.0f;
    if (rx - (scale_w + 10.0f) > pill_x + pill_w + 10.0f) {
        rx -= (scale_w + 10.0f);
        const ImVec2 a(rx, cy - scale_h * 0.5f);
        const ImVec2 b(a.x + scale_w, a.y + scale_h);
        dl->AddRectFilled(a, b, to_u32(pal.bg_pill_track), 8.0f);
        dl->AddRect(a, b, to_u32(pal.border), 8.0f);

        if (fonts.small) ImGui::PushFont(fonts.small);
        // '-' button
        ImGui::SetCursorScreenPos(a);
        if (ImGui::InvisibleButton("##zoom_minus", ImVec2(24.0f, scale_h))) {
            const float ns = std::clamp(state.ui_scale - 0.05f, 0.75f, 1.50f);
            if (cbs.on_scale_changed) cbs.on_scale_changed(ns);
        }
        if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        dl->AddText(ImVec2(a.x + 9.0f, cy - 6.0f), to_u32(pal.text_secondary), "-");

        // Center percentage (click resets to 100%)
        char pct[16];
        std::snprintf(pct, sizeof(pct), "%d%%", int(state.ui_scale * 100.0f + 0.5f));
        const ImVec2 psz = ImGui::CalcTextSize(pct);
        ImGui::SetCursorScreenPos(ImVec2(a.x + 24.0f, a.y));
        if (ImGui::InvisibleButton("##zoom_reset", ImVec2(40.0f, scale_h))) {
            if (cbs.on_scale_changed) cbs.on_scale_changed(1.0f);
        }
        if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        dl->AddText(ImVec2(a.x + (scale_w - psz.x) * 0.5f, cy - psz.y * 0.5f),
                    to_u32(pal.accent_blue_text), pct);

        // '+' button
        ImGui::SetCursorScreenPos(ImVec2(b.x - 24.0f, a.y));
        if (ImGui::InvisibleButton("##zoom_plus", ImVec2(24.0f, scale_h))) {
            const float ns = std::clamp(state.ui_scale + 0.05f, 0.75f, 1.50f);
            if (cbs.on_scale_changed) cbs.on_scale_changed(ns);
        }
        if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        dl->AddText(ImVec2(b.x - 15.0f, cy - 6.0f), to_u32(pal.text_secondary), "+");
        if (fonts.small) ImGui::PopFont();
    }

    // 5. Status Pill (● Онлайн  1080p60 · 12 мс)
    const LvmTelemetry& tel = state.telemetry;
    const char* st_txt = tr(state.lang, Str::StatusListening);
    ImVec4 dot_col = pal.accent_blue;
    if (tel.state == LVM_STATE_STREAMING) {
        st_txt = tr(state.lang, Str::StatusOnline);
        dot_col = pal.accent_green;
    } else if (tel.state == LVM_STATE_SWITCHING) {
        st_txt = tr(state.lang, Str::StatusSwitching);
        dot_col = pal.accent_amber;
    } else if (tel.state == LVM_STATE_SIGNAL_LOST) {
        st_txt = tr(state.lang, Str::StatusSignalLost);
        dot_col = pal.accent_red;
    } else if (tel.state == LVM_STATE_ERROR) {
        st_txt = tr(state.lang, Str::StatusError);
        dot_col = pal.accent_red;
    }

    char detail_txt[64];
    if (tel.state == LVM_STATE_STREAMING && tel.height > 0) {
        const double eff_buf = (tel.effective_playout_ms > 0.01) ? tel.effective_playout_ms
                                                                 : double(tel.playout_delay_ms);
        std::snprintf(detail_txt, sizeof(detail_txt), "%dp%.0f · %.0f %s",
                      tel.height, tel.fps > 0.1 ? tel.fps : 60.0,
                      tel.latency_p50_ms + eff_buf, tr(state.lang, Str::UnitMs));
    } else {
        std::snprintf(detail_txt, sizeof(detail_txt), "UDP :%u", unsigned(tel.bound_video_port));
    }

    if (fonts.small) ImGui::PushFont(fonts.small);
    const ImVec2 st_sz = ImGui::CalcTextSize(st_txt);
    const ImVec2 dt_sz = ImGui::CalcTextSize(detail_txt);
    const float sp_w = 24.0f + st_sz.x + 8.0f + dt_sz.x + 12.0f;
    const float sp_h = 26.0f;
    rx -= (sp_w + 10.0f);
    if (rx > pill_x + pill_w + 12.0f) {
        const ImVec2 a(rx, cy - sp_h * 0.5f);
        const ImVec2 b(a.x + sp_w, a.y + sp_h);
        dl->AddRectFilled(a, b, to_u32(pal.bg_pill_track), 13.0f);
        dl->AddRect(a, b, to_u32(pal.border), 13.0f);
        dl->AddCircleFilled(ImVec2(a.x + 12.0f, cy), 3.8f, to_u32(dot_col), 12);
        dl->AddText(ImVec2(a.x + 21.0f, cy - st_sz.y * 0.5f), to_u32(pal.text_primary), st_txt);
        dl->AddText(ImVec2(a.x + 21.0f + st_sz.x + 8.0f, cy - dt_sz.y * 0.5f),
                    to_u32(pal.text_muted), detail_txt);
    }
    if (fonts.small) ImGui::PopFont();

    ImGui::SetCursorScreenPos(ImVec2(p0.x, p1.y));
    ImGui::Dummy(ImVec2(win_w, 0.0f));
}

}  // namespace lvm::ui
