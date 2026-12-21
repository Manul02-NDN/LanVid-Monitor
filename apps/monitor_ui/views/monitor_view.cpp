#include "views/monitor_view.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <imgui.h>

#include "theme/i18n.hpp"
#include "theme/qr_code.hpp"
#include "theme/studio_icons.hpp"
#include "theme/studio_widgets.hpp"

namespace lvm::ui {

namespace {

// Screen rect of the floating ULLC top bar for the current frame (3x3 / 2x2 tiles ignore clicks inside it).
bool s_grid_block_active = false;
ImVec4 s_grid_block_rect(0.0f, 0.0f, 0.0f, 0.0f);

ImVec4 fit_aspect(ImVec2 box_p0, ImVec2 box_p1, int img_w, int img_h) {
    const float bw = std::max(1.0f, box_p1.x - box_p0.x);
    const float bh = std::max(1.0f, box_p1.y - box_p0.y);
    const float aspect = (img_w > 0 && img_h > 0) ? (float(img_w) / float(img_h)) : (16.0f / 9.0f);
    float rw = bw;
    float rh = bw / aspect;
    if (rh > bh) {
        rh = bh;
        rw = bh * aspect;
    }
    const float ox = box_p0.x + (bw - rw) * 0.5f;
    const float oy = box_p0.y + (bh - rh) * 0.5f;
    return ImVec4(ox, oy, ox + rw, oy + rh);
}

// Draws a rounded 3-state Virtual Camera pill ("VCAM" / "● VCAM" / "● VCAM LIVE") with full tooltip.
bool draw_vcam_pill(ImDrawList* dl,
                    const char* btn_id,
                    ImVec2 p0,
                    float height,
                    bool enabled,
                    uint32_t readers,
                    const std::string& device_name,
                    UiLang lang) {
    const bool is_live = enabled && (readers > 0u);
    const char* lbl    = is_live ? "VCAM LIVE" : "VCAM";
    const ImVec2 tsz   = ImGui::CalcTextSize(lbl);
    const float dot_w  = enabled ? 11.0f : 0.0f;
    const float width  = tsz.x + dot_w + 16.0f;
    const ImVec2 p1(p0.x + width, p0.y + height);
    const float cy = (p0.y + p1.y) * 0.5f;

    ImGui::SetCursorScreenPos(p0);
    const bool clicked = ImGui::InvisibleButton(btn_id, ImVec2(width, height));
    const bool hov     = ImGui::IsItemHovered();
    if (hov) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (is_live) {
            ImGui::SetTooltip("%s\n%s (%u)",
                              device_name.c_str(),
                              tr(lang, Str::TipVCamLive),
                              unsigned(readers));
        } else if (enabled) {
            ImGui::SetTooltip("%s\n%s",
                              device_name.c_str(),
                              tr(lang, Str::TipVCamReady));
        } else {
            ImGui::SetTooltip("%s\n%s",
                              device_name.c_str(),
                              tr(lang, Str::TipVCamOff));
        }
    }

    ImU32 bg = hov ? IM_COL32(30, 35, 46, 232) : IM_COL32(15, 18, 24, 196);
    ImU32 br = hov ? IM_COL32(148, 163, 184, 155) : IM_COL32(255, 255, 255, 42);
    ImU32 fg = IM_COL32(203, 213, 225, 230);
    if (is_live) {
        bg = hov ? IM_COL32(16, 185, 129, 215) : IM_COL32(5, 150, 105, 195);
        br = IM_COL32(110, 231, 183, 245);
        fg = IM_COL32(255, 255, 255, 255);
    } else if (enabled) {
        bg = hov ? IM_COL32(37, 99, 235, 205) : IM_COL32(37, 99, 235, 170);
        br = IM_COL32(147, 197, 253, 235);
        fg = IM_COL32(255, 255, 255, 255);
    }

    dl->AddRectFilled(p0, p1, bg, 7.5f);
    dl->AddRect(p0, p1, br, 7.5f, 0, enabled ? 1.25f : 1.0f);
    float tx = p0.x + 8.0f;
    if (enabled) {
        dl->AddCircleFilled(ImVec2(tx + 3.0f, cy), 3.1f,
                            is_live ? IM_COL32(167, 243, 208, 255) : IM_COL32(191, 219, 254, 255), 10);
        tx += dot_w;
    }
    dl->AddText(ImVec2(tx, cy - tsz.y * 0.5f), fg, lbl);
    return clicked;
}

float calc_vcam_pill_width(bool enabled, uint32_t readers) {
    const bool is_live = enabled && (readers > 0u);
    const char* lbl    = is_live ? "VCAM LIVE" : "VCAM";
    const ImVec2 tsz   = ImGui::CalcTextSize(lbl);
    return tsz.x + (enabled ? 11.0f : 0.0f) + 16.0f;
}

void render_grid_layout_popup(AppState& state, const StudioPalette& pal, const MonitorViewCallbacks& cbs) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
    if (ImGui::BeginPopup("##grid_layout_popup")) {
        ImGui::TextColored(pal.text_muted, "%s",
                           state.lang == UiLang::En ? "Multiview Layout" : "Розкладка мультив'ю");
        if (ImGui::MenuItem(state.lang == UiLang::En ? "3×3 Grid (Up to 9 Cameras)"
                                                     : "Сітка 3×3 (до 9 камер)",
                            "G", state.view_mode == MonitorViewMode::Grid3x3)) {
            if (cbs.on_set_view_mode) cbs.on_set_view_mode(MonitorViewMode::Grid3x3);
        }
        if (ImGui::MenuItem(state.lang == UiLang::En ? "2×2 Grid (4 Cameras)"
                                                     : "Сітка 2×2 (4 камери)",
                            nullptr, state.view_mode == MonitorViewMode::Grid2x2)) {
            if (cbs.on_set_view_mode) cbs.on_set_view_mode(MonitorViewMode::Grid2x2);
        }
        ImGui::Separator();
        if (ImGui::MenuItem(state.lang == UiLang::En ? "Solo 1×1 (Active Camera)"
                                                     : "Соло 1×1 (Обрана камера)",
                            "1..9", state.view_mode == MonitorViewMode::Solo)) {
            if (cbs.on_set_view_mode) cbs.on_set_view_mode(MonitorViewMode::Solo);
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

void render_ullc_floating_top_bar(AppState& state, ImVec2 vp0, ImVec2 vp1, const StudioPalette& pal,
                                  const StudioFonts& fonts, const MonitorViewCallbacks& cbs) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float pad = 14.0f;
    const float bar_h = 38.0f;
    const ImVec2 bp0(vp0.x + pad, vp0.y + pad);
    const ImVec2 bp1(vp1.x - pad, bp0.y + bar_h);
    const float cy = (bp0.y + bp1.y) * 0.5f;

    dl->AddRectFilled(bp0, bp1, IM_COL32(18, 20, 26, 214), 12.0f);
    dl->AddRect(bp0, bp1, IM_COL32(255, 255, 255, 34), 12.0f);

    // Background hit-blocker: clicks on empty bar space / telemetry text never leak to the video or 3x3 tiles.
    ImGui::SetCursorScreenPos(bp0);
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("##ullc_topbar_bg", ImVec2(std::max(1.0f, bp1.x - bp0.x), bar_h));

    const char* u_mbps = (state.lang == UiLang::En) ? "Mbps" : "Мбіт/с";
    const char* u_ms = (state.lang == UiLang::En) ? "ms" : "мс";

    if (fonts.small) ImGui::PushFont(fonts.small);

    const float fs_btn_w = 28.0f;
    const float fs_x = bp1.x - 10.0f - fs_btn_w;

    // Split "3x3 Grid | ▾" button right next to Fullscreen (click toggles Solo <-> Grid, ▾ / right-click chooses 3x3 vs 2x2)
    const bool in_grid = is_grid_view_mode(state.view_mode);
    const MonitorViewMode disp_gm = in_grid ? state.view_mode
                                            : (is_grid_view_mode(state.preferred_grid_mode)
                                                   ? state.preferred_grid_mode
                                                   : MonitorViewMode::Grid3x3);
    const char* grid_lbl = (disp_gm == MonitorViewMode::Grid2x2)
                               ? tr(state.lang, Str::BtnGrid2x2)
                               : tr(state.lang, Str::BtnGrid3x3);
    const ImVec2 gsz = ImGui::CalcTextSize(grid_lbl);
    const float chev_w = 20.0f;
    const float grid_main_w = gsz.x + 18.0f;
    const float grid_btn_w = grid_main_w + chev_w;
    const float grid_x = fs_x - 6.0f - grid_btn_w;
    {
        const ImVec2 ga(grid_x, cy - 13.0f);
        const ImVec2 gb(grid_x + grid_btn_w, cy + 13.0f);
        ImGui::SetCursorScreenPos(ga);
        if (ImGui::InvisibleButton("##ullc_grid_btn", ImVec2(grid_main_w, 26.0f))) {
            if (cbs.on_set_view_mode) {
                cbs.on_set_view_mode(in_grid ? MonitorViewMode::Solo : disp_gm);
            }
        }
        const bool hov_main = ImGui::IsItemHovered();
        if (hov_main && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            ImGui::OpenPopup("##grid_layout_popup");
        }

        ImGui::SetCursorScreenPos(ImVec2(ga.x + grid_main_w, ga.y));
        if (ImGui::InvisibleButton("##ullc_grid_menu_btn", ImVec2(chev_w, 26.0f))) {
            ImGui::OpenPopup("##grid_layout_popup");
        }
        const bool hov_chev = ImGui::IsItemHovered();
        if (hov_main || hov_chev) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

        dl->AddRectFilled(ga, gb,
                          in_grid ? IM_COL32(59, 130, 246, 125)
                                  : ((hov_main || hov_chev) ? IM_COL32(255, 255, 255, 32)
                                                            : IM_COL32(255, 255, 255, 16)),
                          8.0f);
        dl->AddRect(ga, gb,
                    in_grid ? IM_COL32(96, 165, 250, 225) : IM_COL32(255, 255, 255, 42),
                    8.0f);
        dl->AddLine(ImVec2(ga.x + grid_main_w, ga.y + 5.0f),
                    ImVec2(ga.x + grid_main_w, gb.y - 5.0f),
                    IM_COL32(255, 255, 255, 42), 1.0f);
        dl->AddText(ImVec2(ga.x + 9.0f, cy - gsz.y * 0.5f),
                    in_grid ? IM_COL32(255, 255, 255, 255) : IM_COL32(226, 232, 240, 235),
                    grid_lbl);
        draw_icon_chevron(dl, ImVec2(ga.x + grid_main_w + chev_w * 0.5f, cy), 9.5f,
                          IM_COL32(226, 232, 240, 225), true);
    }
    render_grid_layout_popup(state, pal, cbs);

    // Rounded FPS & Bitrate Profile pill button right next to "3x3 Grid"
    char prof_lbl[48];
    char p_fps[16];
    char p_br[16];
    if (state.ullc_target_fps > 0) std::snprintf(p_fps, sizeof(p_fps), "%dp", state.ullc_target_fps);
    else std::snprintf(p_fps, sizeof(p_fps), "Auto");
    if (state.ullc_target_kbps > 0) std::snprintf(p_br, sizeof(p_br), "%dM", state.ullc_target_kbps / 1000);
    else std::snprintf(p_br, sizeof(p_br), "AutoM");
    std::snprintf(prof_lbl, sizeof(prof_lbl), "%s · %s", p_fps, p_br);
    const ImVec2 psz = ImGui::CalcTextSize(prof_lbl);
    const float prof_btn_w = psz.x + 18.0f;
    const float prof_x = grid_x - 6.0f - prof_btn_w;
    {
        const ImVec2 pa(prof_x, cy - 13.0f);
        const ImVec2 pb(prof_x + prof_btn_w, cy + 13.0f);
        ImGui::SetCursorScreenPos(pa);
        if (ImGui::InvisibleButton("##ullc_prof_btn", ImVec2(prof_btn_w, 26.0f))) {
            ImGui::OpenPopup("##ullc_profile_popup");
        }
        const bool hov = ImGui::IsItemHovered();
        if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        const bool custom = (state.ullc_target_fps > 0 || state.ullc_target_kbps > 0);
        dl->AddRectFilled(pa, pb,
                          custom ? IM_COL32(37, 99, 235, 95)
                                 : (hov ? IM_COL32(255, 255, 255, 32) : IM_COL32(255, 255, 255, 16)),
                          8.0f);
        dl->AddRect(pa, pb,
                    custom ? IM_COL32(96, 165, 250, 210) : IM_COL32(255, 255, 255, 42),
                    8.0f);
        dl->AddText(ImVec2(pa.x + 9.0f, cy - psz.y * 0.5f),
                    IM_COL32(236, 242, 250, 245),
                    prof_lbl);
    }

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
    if (ImGui::BeginPopup("##ullc_profile_popup")) {
        ImGui::TextColored(pal.text_muted, "%s",
                           state.lang == UiLang::En ? "Frame Rate (FPS)" : "Частота кадрів (FPS)");
        const int fps_opts[6] = {0, 24, 25, 30, 50, 60};
        for (int f : fps_opts) {
            char fl[40];
            if (f == 0) {
                std::snprintf(fl, sizeof(fl), "%s",
                              state.lang == UiLang::En ? "Auto (Camera Selection)" : "Авто (від камери)");
            } else {
                std::snprintf(fl, sizeof(fl), "%d fps", f);
            }
            if (ImGui::MenuItem(fl, nullptr, state.ullc_target_fps == f)) {
                if (cbs.on_set_ullc_profile) cbs.on_set_ullc_profile(f, state.ullc_target_kbps);
            }
        }
        ImGui::Separator();
        ImGui::TextColored(pal.text_muted, "%s",
                           state.lang == UiLang::En ? "ULLC-HE Bitrate" : "Бітрейт ULLC-HE");
        struct BrOpt { int kbps; const char* uk; const char* en; };
        const BrOpt br_opts[8] = {
            {0,     "Авто Tally (40 / 15 Мбіт/с)", "Auto Tally (40 / 15 Mbps)"},
            {6000,  "6 Мбіт/с (Економ Wi-Fi)",     "6 Mbps (Eco Wi-Fi)"},
            {10000, "10 Мбіт/с (Легкий Wi-Fi)",    "10 Mbps (Light Wi-Fi)"},
            {15000, "15 Мбіт/с (Стандарт Wi-Fi)",  "15 Mbps (Standard Wi-Fi)"},
            {25000, "25 Мбіт/с",                   "25 Mbps"},
            {40000, "40 Мбіт/с (Студія HQ)",       "40 Mbps (Studio HQ)"},
            {55000, "55 Мбіт/с",                   "55 Mbps"},
            {65000, "65 Мбіт/с",                   "65 Mbps"},
        };
        for (const auto& bo : br_opts) {
            const char* bl = (state.lang == UiLang::En) ? bo.en : bo.uk;
            if (ImGui::MenuItem(bl, nullptr, state.ullc_target_kbps == bo.kbps)) {
                if (cbs.on_set_ullc_profile) cbs.on_set_ullc_profile(state.ullc_target_fps, bo.kbps);
            }
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();

    // Rounded speaker Mute/Unmute pill
    const float mute_btn_w = 30.0f;
    const float mute_x = prof_x - 6.0f - mute_btn_w;
    {
        const bool muted = (state.config.audio_muted != 0);
        const ImVec2 ma(mute_x, cy - 13.0f);
        const ImVec2 mb(mute_x + mute_btn_w, cy + 13.0f);
        ImGui::SetCursorScreenPos(ma);
        if (ImGui::InvisibleButton("##ullc_mute_btn", ImVec2(mute_btn_w, 26.0f))) {
            if (cbs.on_mute_changed) cbs.on_mute_changed(!muted);
        }
        const bool hov = ImGui::IsItemHovered();
        if (hov) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            ImGui::SetTooltip("%s", muted ? (state.lang == UiLang::En ? "Unmute (M)" : "Увімкнути звук (M)")
                                          : (state.lang == UiLang::En ? "Mute (M)" : "Вимкнути звук (M)"));
        }
        dl->AddRectFilled(ma, mb,
                          muted ? IM_COL32(239, 68, 68, 90)
                                : (hov ? IM_COL32(255, 255, 255, 32) : IM_COL32(255, 255, 255, 16)),
                          8.0f);
        dl->AddRect(ma, mb, muted ? IM_COL32(248, 113, 113, 210) : IM_COL32(255, 255, 255, 42), 8.0f);
        const ImU32 ic = IM_COL32(236, 242, 250, 240);
        const float sx = ma.x + 8.0f;
        dl->AddRectFilled(ImVec2(sx, cy - 3.0f), ImVec2(sx + 4.0f, cy + 3.0f), ic, 1.0f);
        dl->AddTriangleFilled(ImVec2(sx + 4.0f, cy - 3.0f), ImVec2(sx + 9.0f, cy - 7.0f), ImVec2(sx + 9.0f, cy + 7.0f), ic);
        dl->AddTriangleFilled(ImVec2(sx + 4.0f, cy - 3.0f), ImVec2(sx + 9.0f, cy + 7.0f), ImVec2(sx + 4.0f, cy + 3.0f), ic);
        if (muted) {
            dl->AddLine(ImVec2(sx + 11.0f, cy - 4.0f), ImVec2(sx + 17.0f, cy + 4.0f), ic, 1.6f);
            dl->AddLine(ImVec2(sx + 17.0f, cy - 4.0f), ImVec2(sx + 11.0f, cy + 4.0f), ic, 1.6f);
        } else {
            dl->PathArcTo(ImVec2(sx + 9.0f, cy), 5.0f, -0.9f, 0.9f, 8);
            dl->PathStroke(ic, 0, 1.4f);
            dl->PathArcTo(ImVec2(sx + 9.0f, cy), 8.5f, -0.9f, 0.9f, 10);
            dl->PathStroke(ic, 0, 1.4f);
        }
    }

    // Rounded Remote Camera Control pill button ("Камера ▾" / "Cam ▾") right next to Mute
    const char* cam_ctrl_lbl = (state.lang == UiLang::En) ? "Cam ▾" : "Камера ▾";
    const ImVec2 ccsz = ImGui::CalcTextSize(cam_ctrl_lbl);
    const float cam_btn_w = ccsz.x + 18.0f;
    const float cam_btn_x = mute_x - 6.0f - cam_btn_w;
    {
        const ImVec2 ca(cam_btn_x, cy - 13.0f);
        const ImVec2 cb(cam_btn_x + cam_btn_w, cy + 13.0f);
        ImGui::SetCursorScreenPos(ca);
        if (ImGui::InvisibleButton("##ullc_cam_ctrl_btn", ImVec2(cam_btn_w, 26.0f))) {
            ImGui::OpenPopup("##ullc_cam_ctrl_popup");
        }
        const bool hov = ImGui::IsItemHovered();
        if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        const bool active_mod = (state.cam_ctrl_lens != 0 || std::fabs(state.cam_ctrl_zoom - 1.0f) > 0.05f ||
                                 state.cam_ctrl_ev_x10 != 0 || state.cam_ctrl_af_locked || state.cam_ctrl_ae_locked);
        dl->AddRectFilled(ca, cb,
                          active_mod ? IM_COL32(16, 185, 129, 85)
                                     : (hov ? IM_COL32(255, 255, 255, 32) : IM_COL32(255, 255, 255, 16)),
                          8.0f);
        dl->AddRect(ca, cb,
                    active_mod ? IM_COL32(52, 211, 153, 210) : IM_COL32(255, 255, 255, 42),
                    8.0f);
        dl->AddText(ImVec2(ca.x + 9.0f, cy - ccsz.y * 0.5f),
                    IM_COL32(236, 242, 250, 245),
                    cam_ctrl_lbl);
    }

    // Per-Stream Virtual Camera toggle pill in Solo mode (toggles Virtual Camera for the active Solo stream!)
    float controls_left_x = cam_btn_x;
    if (!in_grid) {
        const int si = std::clamp(state.solo_tile_index, 0, int(kMaxGridSlots) - 1);
        const auto& st_tile = state.grid_tiles[size_t(si)];
        const float vcam_w  = calc_vcam_pill_width(st_tile.vcam_enabled, st_tile.vcam_readers);
        const float vcam_x  = cam_btn_x - 6.0f - vcam_w;
        if (draw_vcam_pill(dl, "##ullc_solo_vcam_btn", ImVec2(vcam_x, cy - 13.0f), 26.0f,
                           st_tile.vcam_enabled, st_tile.vcam_readers, st_tile.vcam_device_name,
                           state.lang)) {
            if (cbs.on_toggle_solo_vcam) cbs.on_toggle_solo_vcam();
        }
        controls_left_x = vcam_x;
    }

    // Rounded Studio Auto Camera Match pill ("Автоколір ▾" / "Auto Match ▾")
    {
        const bool cm_on = (state.color_match_mode != 0);
        const char* cm_lbl = (state.lang == UiLang::En)
                                 ? (cm_on ? "Auto Match ●" : "Auto Match ▾")
                                 : (cm_on ? "Автоколір ●" : "Автоколір ▾");
        const ImVec2 cmsz = ImGui::CalcTextSize(cm_lbl);
        const float cm_w  = cmsz.x + 18.0f;
        const float cm_x  = controls_left_x - 6.0f - cm_w;
        const ImVec2 cma(cm_x, cy - 13.0f);
        const ImVec2 cmb(cm_x + cm_w, cy + 13.0f);
        ImGui::SetCursorScreenPos(cma);
        if (ImGui::InvisibleButton("##ullc_color_match_btn", ImVec2(cm_w, 26.0f))) {
            if (!in_grid) {
                state.color_inspect_slot = std::clamp(state.solo_tile_index, 0, int(kMaxGridSlots) - 1);
            }
            ImGui::OpenPopup("##ullc_color_match_popup");
        }
        const bool hov = ImGui::IsItemHovered();
        if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        dl->AddRectFilled(cma, cmb,
                          cm_on ? IM_COL32(217, 119, 6, 130)
                                : (hov ? IM_COL32(255, 255, 255, 32) : IM_COL32(255, 255, 255, 16)),
                          8.0f);
        dl->AddRect(cma, cmb,
                    cm_on ? IM_COL32(251, 191, 36, 230) : IM_COL32(255, 255, 255, 42),
                    8.0f);
        dl->AddText(ImVec2(cma.x + 9.0f, cy - cmsz.y * 0.5f),
                    cm_on ? IM_COL32(254, 243, 199, 255) : IM_COL32(236, 242, 250, 245),
                    cm_lbl);
        controls_left_x = cm_x;
    }

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 11.0f));
    if (ImGui::BeginPopup("##ullc_color_match_popup")) {
        const bool en = (state.lang == UiLang::En);
        ImGui::TextColored(pal.text_primary, "%s",
                           en ? "Studio Auto Camera Match" : "Автозведення камер (Studio Auto Match)");
        if (state.color_ref_hold) {
            ImGui::SameLine(0.0f, 8.0f);
            ImGui::TextColored(ImVec4(0.98f, 0.75f, 0.14f, 1.0f), "%s",
                               en ? "[Ref Hold]" : "[Утримання еталона]");
        } else if (state.color_match_mode == 1) {
            ImGui::SameLine(0.0f, 8.0f);
            ImGui::TextColored(state.color_oneshot_stage == 2 ? ImVec4(0.20f, 0.85f, 0.55f, 1.0f)
                                                              : ImVec4(0.98f, 0.75f, 0.14f, 1.0f),
                               "%s",
                               state.color_oneshot_stage == 2 ? (en ? "[Locked]" : "[Зафіксовано]")
                                                              : (en ? "[ISP Settling...]" : "[Фізика ISP...]"));
        }

        ImGui::Spacing();
        const char* mode_lbls_uk[4] = {"Вимк.", "1 раз (Lock)", "Live", "Авто-норм."};
        const char* mode_lbls_en[4] = {"Off", "One-Shot", "Live", "Neutral"};
        for (int mi = 0; mi < 4; ++mi) {
            if (mi > 0) ImGui::SameLine(0.0f, 5.0f);
            const bool msel = (state.color_match_mode == mi);
            if (msel) ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(217, 119, 6, 215));
            if (ImGui::Button(en ? mode_lbls_en[mi] : mode_lbls_uk[mi], ImVec2(72.0f, 25.0f))) {
                if (cbs.on_set_color_match_mode) cbs.on_set_color_match_mode(mi);
            }
            if (msel) ImGui::PopStyleColor();
        }

        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(16, 185, 129, 195));
        if (ImGui::Button(en ? "Match & Lock All Now" : "Звести всі під еталон (Lock)", ImVec2(212.0f, 27.0f))) {
            if (cbs.on_trigger_color_oneshot) cbs.on_trigger_color_oneshot();
        }
        ImGui::PopStyleColor();
        ImGui::SameLine(0.0f, 6.0f);
        if (ImGui::Button(en ? "Reset All" : "Скинути", ImVec2(85.0f, 27.0f))) {
            if (cbs.on_reset_all_color_match) cbs.on_reset_all_color_match();
        }

        bool allow_phys = state.color_allow_physical;
        if (ImGui::Checkbox(en ? "Hybrid Physical ISP/UVC + Virtual GPU"
                               : "Фізичне керування ISP/UVC + віртуальний GPU", &allow_phys)) {
            if (cbs.on_set_color_allow_phys) cbs.on_set_color_allow_phys(allow_phys);
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::TextColored(pal.text_muted, "%s",
                           en ? "Master Reference Camera (★)" : "Еталонна камера (★ Master)");
        int active_cnt = 0;
        for (int ti = 0; ti < int(kMaxGridSlots); ++ti) {
            const auto& gt = state.grid_tiles[size_t(ti)];
            if (!gt.assigned || gt.stream_id == 0u) continue;
            if (active_cnt > 0 && (active_cnt % 3) != 0) ImGui::SameLine(0.0f, 5.0f);
            ++active_cnt;
            const bool is_m = (gt.stream_id == state.color_master_stream_id);
            char mlbl[96];
            std::snprintf(mlbl, sizeof(mlbl), "%s%d. %s##cm_m_%d",
                          is_m ? "★ " : "", ti + 1, gt.name.c_str(), ti);
            if (is_m) ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(217, 119, 6, 220));
            if (ImGui::Button(mlbl, ImVec2(98.0f, 24.0f))) {
                if (cbs.on_set_color_master) cbs.on_set_color_master(gt.stream_id);
            }
            if (is_m) ImGui::PopStyleColor();
        }
        if (active_cnt == 0) {
            ImGui::TextColored(pal.text_muted, "%s", en ? "No active cameras" : "Немає активних камер");
        }

        // Per-Camera Fine Trim & ROI Reference Zone Inspector
        if (active_cnt > 0) {
            ImGui::Spacing();
            ImGui::Separator();
            int insp = std::clamp(state.color_inspect_slot, 0, int(kMaxGridSlots) - 1);
            if (!state.grid_tiles[size_t(insp)].assigned) {
                for (int ti = 0; ti < int(kMaxGridSlots); ++ti) {
                    if (state.grid_tiles[size_t(ti)].assigned) {
                        insp = ti;
                        state.color_inspect_slot = ti;
                        break;
                    }
                }
            }
            const auto& igt = state.grid_tiles[size_t(insp)];
            char preview_cam[96];
            std::snprintf(preview_cam, sizeof(preview_cam), "%d. %s", insp + 1, igt.name.c_str());
            ImGui::SetNextItemWidth(210.0f);
            if (ImGui::BeginCombo(en ? "Inspect" : "Камера", preview_cam)) {
                for (int ti = 0; ti < int(kMaxGridSlots); ++ti) {
                    if (!state.grid_tiles[size_t(ti)].assigned) continue;
                    char cl[96];
                    std::snprintf(cl, sizeof(cl), "%d. %s", ti + 1, state.grid_tiles[size_t(ti)].name.c_str());
                    if (ImGui::Selectable(cl, insp == ti)) {
                        state.color_inspect_slot = ti;
                        insp = ti;
                    }
                }
                ImGui::EndCombo();
            }

            const auto& cgt = state.grid_tiles[size_t(insp)];
            UiStreamColorTrim tr = state.slot_color_trims[size_t(insp)];
            const bool hdmi_raw_only = ((cgt.phys_caps_mask & 0x80u) != 0u) && ((cgt.phys_caps_mask & 0x1Fu) == 0u);
            if (hdmi_raw_only) {
                ImGui::TextColored(ImVec4(0.56f, 0.78f, 0.99f, 1.0f),
                                   en ? "HDMI / Raw Source (100%% GPU Match)  •  dE %.3f"
                                      : "HDMI / Raw без фіз. WB/EV (100%% GPU)  •  dE %.3f",
                                   cgt.delta_e_ok);
            } else {
                ImGui::TextColored(pal.text_secondary,
                                   "ISP: EV %+.2f  •  %dK  •  dE %.3f -> %.3f",
                                   float(cgt.applied_ev_x100) * 0.01f,
                                   cgt.applied_wb_kelvin > 0 ? cgt.applied_wb_kelvin : 5500,
                                   cgt.raw_delta_e_ok, cgt.delta_e_ok);
            }

            bool trim_dirty = false;
            ImGui::SetNextItemWidth(205.0f);
            if (ImGui::SliderFloat(en ? "Strength" : "Сила", &tr.strength, 0.0f, 1.0f, "%.2f")) trim_dirty = true;
            ImGui::SetNextItemWidth(205.0f);
            if (ImGui::SliderFloat("EV Trim", &tr.ev_trim, -1.2f, 1.2f, "%+.2f EV")) trim_dirty = true;
            ImGui::SetNextItemWidth(205.0f);
            if (ImGui::SliderFloat(en ? "Warmth" : "Темп.", &tr.temp_trim, -0.8f, 0.8f, "%+.2f")) trim_dirty = true;
            ImGui::SetNextItemWidth(205.0f);
            if (ImGui::SliderFloat(en ? "Tint" : "Відтінок", &tr.tint_trim, -0.8f, 0.8f, "%+.2f")) trim_dirty = true;
            ImGui::SetNextItemWidth(205.0f);
            if (ImGui::SliderFloat(en ? "Contrast" : "Контраст", &tr.contrast_trim, -0.30f, 0.30f, "%+.2f")) trim_dirty = true;
            ImGui::SetNextItemWidth(205.0f);
            if (ImGui::SliderFloat(en ? "Saturation" : "Насич.", &tr.saturation_trim, -0.35f, 0.35f, "%+.2f")) trim_dirty = true;

            if (ImGui::Checkbox(en ? "GPU Only" : "Лише GPU", &tr.virtual_only)) trim_dirty = true;
            ImGui::SameLine(0.0f, 12.0f);
            const bool pgm_locked = (cgt.tally_state >= 2u);
            if (pgm_locked) {
                tr.preview_split = false;
                ImGui::BeginDisabled(true);
            }
            if (ImGui::Checkbox(en ? "Before/After Split" : "До / Після", &tr.preview_split)) trim_dirty = true;
            if (pgm_locked) {
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    ImGui::SetTooltip("%s", en ? "Blocked while camera is ON AIR (PGM)"
                                               : "Заблоковано в прямому ефірі ON AIR (PGM)");
                }
            }

            // ROI Reference Zone presets + interactive drag mode
            ImGui::TextColored(pal.text_muted, "%s [%.0f%%..%.0f%%, %.0f%%..%.0f%%]",
                               en ? "Reference ROI" : "Зона аналізу ROI",
                               tr.roi_rect[0] * 100.0f, tr.roi_rect[2] * 100.0f,
                               tr.roi_rect[1] * 100.0f, tr.roi_rect[3] * 100.0f);
            if (ImGui::Button(en ? "Full Frame" : "Весь кадр", ImVec2(92.0f, 23.0f))) {
                tr.roi_rect[0] = 0.0f; tr.roi_rect[1] = 0.0f; tr.roi_rect[2] = 1.0f; tr.roi_rect[3] = 1.0f;
                state.roi_drag_mode = false;
                trim_dirty = true;
            }
            ImGui::SameLine(0.0f, 5.0f);
            if (ImGui::Button(en ? "Center 50%" : "Центр 50%", ImVec2(92.0f, 23.0f))) {
                tr.roi_rect[0] = 0.25f; tr.roi_rect[1] = 0.25f; tr.roi_rect[2] = 0.75f; tr.roi_rect[3] = 0.75f;
                trim_dirty = true;
            }
            ImGui::SameLine(0.0f, 5.0f);
            if (state.roi_drag_mode) ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(14, 165, 233, 210));
            if (ImGui::Button(en ? "Drag ROI" : "Мишею ROI", ImVec2(105.0f, 23.0f))) {
                state.roi_drag_mode = !state.roi_drag_mode;
            }
            if (state.roi_drag_mode) ImGui::PopStyleColor();

            if (trim_dirty && cbs.on_update_slot_color_trim) {
                cbs.on_update_slot_color_trim(insp, tr);
            }

            if (ImGui::Button(en ? "Reset This Camera" : "Скинути цю камеру", ImVec2(299.0f, 24.0f))) {
                if (cbs.on_reset_slot_color_match) cbs.on_reset_slot_color_match(insp);
            }
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 10.0f));
    if (ImGui::BeginPopup("##ullc_cam_ctrl_popup")) {
        ImGui::TextColored(pal.text_muted, "%s",
                           state.lang == UiLang::En ? "Remote Lens Switch" : "Об'єктив камери (LVSP)");
        struct LensOpt { int id; int zoom_x100; const char* lbl; };
        const LensOpt lenses[4] = {
            {1, 50,  "0.5×"},
            {0, 100, "1×"},
            {2, 500, "5×"},
            {3, 100, "Front"},
        };
        for (int li = 0; li < 4; ++li) {
            if (li > 0) ImGui::SameLine(0.0f, 6.0f);
            const bool sel = (state.cam_ctrl_lens == lenses[li].id);
            if (sel) ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(37, 99, 235, 200));
            if (ImGui::Button(lenses[li].lbl, ImVec2(52.0f, 26.0f))) {
                if (cbs.on_camera_ctrl) {
                    RemoteCameraCtrlAction a{};
                    a.lens = lenses[li].id;
                    a.zoom_x100 = lenses[li].zoom_x100;
                    cbs.on_camera_ctrl(a);
                }
            }
            if (sel) ImGui::PopStyleColor();
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::TextColored(pal.text_muted, "%s",
                           state.lang == UiLang::En ? "Optical / Digital Zoom" : "Плавний зум");
        float z_val = state.cam_ctrl_zoom;
        ImGui::SetNextItemWidth(226.0f);
        if (ImGui::SliderFloat("##rem_cam_zoom", &z_val, 0.5f, 6.0f, "%.1f×")) {
            state.cam_ctrl_zoom = z_val;
            if (cbs.on_camera_ctrl) {
                RemoteCameraCtrlAction a{};
                a.zoom_x100 = std::clamp(int(std::lround(z_val * 100.0f)), 50, 600);
                cbs.on_camera_ctrl(a);
            }
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::TextColored(pal.text_muted, "%s",
                           state.lang == UiLang::En ? "Focus & Exposure Lock" : "Фокус та експозиція");
        if (ImGui::Button(state.lang == UiLang::En ? "Auto AF" : "Авто AF", ImVec2(72.0f, 25.0f))) {
            if (cbs.on_camera_ctrl) {
                RemoteCameraCtrlAction a{};
                a.af_mode = 1;
                cbs.on_camera_ctrl(a);
            }
        }
        ImGui::SameLine(0.0f, 6.0f);
        const bool af_lk = state.cam_ctrl_af_locked;
        if (af_lk) ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(217, 119, 6, 200));
        if (ImGui::Button("AF Lock", ImVec2(72.0f, 25.0f))) {
            if (cbs.on_camera_ctrl) {
                RemoteCameraCtrlAction a{};
                a.af_mode = af_lk ? 1 : 2;
                cbs.on_camera_ctrl(a);
            }
        }
        if (af_lk) ImGui::PopStyleColor();
        ImGui::SameLine(0.0f, 6.0f);
        const bool ae_lk = state.cam_ctrl_ae_locked;
        if (ae_lk) ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(217, 119, 6, 200));
        if (ImGui::Button("AE Lock", ImVec2(70.0f, 25.0f))) {
            if (cbs.on_camera_ctrl) {
                RemoteCameraCtrlAction a{};
                a.ae_lock = ae_lk ? 0 : 1;
                cbs.on_camera_ctrl(a);
            }
        }
        if (ae_lk) ImGui::PopStyleColor();

        ImGui::Spacing();
        ImGui::TextColored(pal.text_muted, "%s",
                           state.lang == UiLang::En ? "Exposure Bias (EV)" : "Корекція експозиції (EV)");
        const int ev_steps[5] = {-10, -5, 0, 5, 10};
        const char* ev_lbls[5] = {"-1.0", "-0.5", "0.0", "+0.5", "+1.0"};
        for (int ei = 0; ei < 5; ++ei) {
            if (ei > 0) ImGui::SameLine(0.0f, 5.0f);
            const bool esel = (state.cam_ctrl_ev_x10 == ev_steps[ei]);
            if (esel) ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(37, 99, 235, 200));
            if (ImGui::Button(ev_lbls[ei], ImVec2(41.0f, 24.0f))) {
                if (cbs.on_camera_ctrl) {
                    RemoteCameraCtrlAction a{};
                    a.ev_x10 = ev_steps[ei];
                    cbs.on_camera_ctrl(a);
                }
            }
            if (esel) ImGui::PopStyleColor();
        }

        ImGui::Spacing();
        ImGui::Separator();
        if (ImGui::Button(state.lang == UiLang::En ? "Reset Camera to Auto (1×)"
                                                   : "Скинути в Авто (1×, AF, 0 EV)",
                          ImVec2(226.0f, 26.0f))) {
            if (cbs.on_camera_ctrl) {
                RemoteCameraCtrlAction a{};
                a.reset_auto = true;
                cbs.on_camera_ctrl(a);
            }
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();

    char right_txt[260];
    const char* mode_lbl = state.ullc_is_primary ? "Primary" : "Shared Zero-Copy (OBS)";
    char port_part[24] = "";
    if (state.ullc_is_primary && state.ullc_bound_port > 0) {
        std::snprintf(port_part, sizeof(port_part), " (:%u)", unsigned(state.ullc_bound_port));
    }
    char health_part[80] = "";
    if (state.ullc_wifi_link_grade == 2u) {
        std::snprintf(health_part, sizeof(health_part), "  •  Wi-Fi %u%%",
                      unsigned(state.ullc_wifi_scale_pct));
    } else if (state.ullc_wifi_link_grade == 1u) {
        std::snprintf(health_part, sizeof(health_part), "  •  FEC");
    }
    if (state.ullc_battery_pct <= 100u) {
        char bat_tmp[24];
        std::snprintf(bat_tmp, sizeof(bat_tmp), "  •  %u%%%s",
                      unsigned(state.ullc_battery_pct),
                      state.ullc_battery_charging ? "+" : "");
        std::strncat(health_part, bat_tmp, sizeof(health_part) - std::strlen(health_part) - 1);
    }
    if (state.ullc_thermal_level >= 4u) {
        std::strncat(health_part, " CRIT", sizeof(health_part) - std::strlen(health_part) - 1);
    } else if (state.ullc_thermal_level >= 3u) {
        std::strncat(health_part, " SEV", sizeof(health_part) - std::strlen(health_part) - 1);
    }
    std::snprintf(right_txt, sizeof(right_txt),
                  "%s%s  •  %.0f fps  •  %.1f %s  •  QDel %.1f %s%s",
                  mode_lbl, port_part,
                  state.telemetry.fps,
                  state.ullc_bitrate_mbps, u_mbps,
                  state.ullc_qdel_p99_ms, u_ms,
                  health_part);
    ImVec2 rsz = ImGui::CalcTextSize(right_txt);
    if (controls_left_x - 12.0f - rsz.x < bp0.x + 220.0f) {
        std::snprintf(right_txt, sizeof(right_txt),
                      "%.0f fps  •  %.1f %s%s",
                      state.telemetry.fps,
                      state.ullc_bitrate_mbps, u_mbps,
                      health_part);
        rsz = ImGui::CalcTextSize(right_txt);
    }

    {
        const ImVec2 fa(fs_x, cy - 13.0f);
        ImGui::SetCursorScreenPos(fa);
        if (ImGui::InvisibleButton("##ullc_fs_btn", ImVec2(fs_btn_w, 26.0f))) {
            if (cbs.on_toggle_fullscreen) cbs.on_toggle_fullscreen();
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            dl->AddRectFilled(fa, ImVec2(fa.x + fs_btn_w, fa.y + 26.0f), IM_COL32(255, 255, 255, 24), 7.0f);
        }
        draw_icon_fullscreen(dl, ImVec2(fa.x + fs_btn_w * 0.5f, cy), 13.0f,
                             IM_COL32(230, 232, 240, 240), state.fullscreen);
    }

    const float right_txt_x = std::max(bp0.x + 150.0f, controls_left_x - 12.0f - rsz.x);
    if (right_txt_x < controls_left_x - 8.0f && state.ullc_active) {
        dl->PushClipRect(ImVec2(right_txt_x, bp0.y), ImVec2(controls_left_x - 6.0f, bp1.y), true);
        dl->AddText(ImVec2(right_txt_x, cy - rsz.y * 0.5f), IM_COL32(226, 232, 240, 240), right_txt);
        dl->PopClipRect();
    }

    // Left: 1-click Camera Selector chips (supports up to 9 assigned slots / cameras cleanly!)
    float lx = bp0.x + 10.0f;
    const float max_cam_x = (state.ullc_active ? right_txt_x : controls_left_x) - 14.0f;
    int active_tiles_count = 0;
    for (const auto& gt : state.grid_tiles) {
        if (gt.assigned) ++active_tiles_count;
    }

    if (active_tiles_count == 0 && state.ullc_cameras.empty()) {
        const char* scan_txt = state.lang == UiLang::En
                                   ? "Scanning LAN for LanVid Cameras (_lanvid._tcp)..."
                                   : "Автопошук камер LanVid (_lanvid._tcp)...";
        const ImVec2 ssz = ImGui::CalcTextSize(scan_txt);
        dl->AddText(ImVec2(lx + 4.0f, cy - ssz.y * 0.5f), IM_COL32(170, 178, 194, 230), scan_txt);
    } else if (active_tiles_count > 0) {
        const bool compact_chips = (active_tiles_count >= 4);
        for (int ti = 0; ti < int(kMaxGridSlots); ++ti) {
            const auto& gt = state.grid_tiles[size_t(ti)];
            if (!gt.assigned) continue;

            char chip_lbl[160];
            if (compact_chips) {
                std::snprintf(chip_lbl, sizeof(chip_lbl), "%d. %s", ti + 1, gt.name.c_str());
            } else {
                const char* t_tag = (gt.tally_state == 2) ? "ON AIR" : (gt.tally_state == 1 ? "PVW" : "READY");
                std::snprintf(chip_lbl, sizeof(chip_lbl), "%d. %s (%s)", ti + 1, gt.name.c_str(), t_tag);
            }
            const ImVec2 csz = ImGui::CalcTextSize(chip_lbl);
            const float cw = csz.x + 26.0f;
            if (lx + cw > max_cam_x) break;

            const bool selected = (!in_grid && state.solo_tile_index == ti);
            const ImVec2 ca(lx, cy - 13.5f);
            const ImVec2 cb(lx + cw, cy + 13.5f);
            char cid[40];
            std::snprintf(cid, sizeof(cid), "##ullc_slot_chip_%d", ti);
            ImGui::SetCursorScreenPos(ca);
            if (ImGui::InvisibleButton(cid, ImVec2(cw, 27.0f))) {
                if (cbs.on_open_tile_solo) cbs.on_open_tile_solo(ti);
            }
            const bool hov = ImGui::IsItemHovered();
            if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

            const ImU32 chip_bg = selected ? IM_COL32(59, 130, 246, 105)
                                           : (hov ? IM_COL32(255, 255, 255, 32) : IM_COL32(255, 255, 255, 16));
            const ImU32 chip_br = (gt.tally_state == 2)
                                      ? IM_COL32(239, 68, 68, selected ? 235 : 155)
                                      : ((gt.tally_state == 1)
                                             ? IM_COL32(34, 197, 94, selected ? 225 : 140)
                                             : (selected ? IM_COL32(96, 165, 250, 210) : IM_COL32(255, 255, 255, 36)));
            dl->AddRectFilled(ca, cb, chip_bg, 8.5f);
            dl->AddRect(ca, cb, chip_br, 8.5f);

            const ImU32 dot_c = (gt.tally_state == 2)
                                    ? IM_COL32(239, 68, 68, 255)
                                    : (gt.tally_state == 1 ? IM_COL32(34, 197, 94, 255) : IM_COL32(148, 163, 184, 220));
            dl->AddCircleFilled(ImVec2(ca.x + 10.0f, cy), 3.5f, dot_c, 12);
            dl->AddText(ImVec2(ca.x + 18.0f, cy - csz.y * 0.5f),
                        selected ? IM_COL32(255, 255, 255, 255) : IM_COL32(226, 232, 240, 230),
                        chip_lbl);
            lx += cw + 5.0f;
        }
    }

    if (fonts.small) ImGui::PopFont();
}

void render_diagnostics_banners(const AppState& state, ImVec2 vp0, ImVec2 vp1, const StudioFonts& fonts) {
    struct DiagMsg {
        std::string text;
        bool is_error;
    };
    std::vector<DiagMsg> msgs;
    if (state.ullc_firewall_blocked) {
        if (state.lang == UiLang::En) {
            msgs.push_back({"LVSP connected, but UDP video packets 51220-51235 not arriving > 1.5 s - check Windows Firewall or router AP Isolation", true});
        } else {
            msgs.push_back({"LVSP підключено, але пакети відео UDP 51220–51235 не надходять > 1.5 с — перевірте Windows Firewall або AP Isolation на роутері", true});
        }
    }
    if (state.diag_igpu_with_dgpu) {
        if (state.lang == UiLang::En) {
            msgs.push_back({"Warning: rendering on integrated iGPU while a discrete GPU is available - select High-Performance GPU", false});
        } else {
            msgs.push_back({"Увага: рендер працює на інтегрованій iGPU за наявності дискретної відеокарти — оберіть High-Performance GPU", false});
        }
    }
    if (state.diag_qwave_stopped) {
        if (state.lang == UiLang::En) {
            msgs.push_back({"QWAVE service is stopped - reverse C(t) channel running without CS6 / DSCP 48 priority", false});
        } else {
            msgs.push_back({"Служба QWAVE зупинена — зворотний канал C(t) працює без пріоритету CS6 / DSCP 48", false});
        }
    }
    if (msgs.empty()) return;

    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (fonts.small) ImGui::PushFont(fonts.small);
    float cur_y = vp1.y - 16.0f;
    for (int i = int(msgs.size()) - 1; i >= 0; --i) {
        const auto& m = msgs[size_t(i)];
        const ImVec2 msz = ImGui::CalcTextSize(m.text.c_str());
        const float bw = std::min(vp1.x - vp0.x - 32.0f, msz.x + 32.0f);
        const float bh = 34.0f;
        const ImVec2 bp0(vp0.x + ((vp1.x - vp0.x) - bw) * 0.5f, cur_y - bh);
        const ImVec2 bp1(bp0.x + bw, cur_y);
        const ImU32 bg = m.is_error ? IM_COL32(127, 29, 29, 232) : IM_COL32(120, 53, 15, 228);
        const ImU32 br = m.is_error ? IM_COL32(248, 113, 113, 240) : IM_COL32(251, 191, 36, 230);
        const ImU32 fg = m.is_error ? IM_COL32(254, 242, 242, 255) : IM_COL32(254, 249, 195, 255);
        dl->AddRectFilled(bp0, bp1, bg, 10.0f);
        dl->AddRect(bp0, bp1, br, 10.0f, 0, 1.25f);
        dl->PushClipRect(ImVec2(bp0.x + 10.0f, bp0.y), ImVec2(bp1.x - 10.0f, bp1.y), true);
        dl->AddText(ImVec2(bp0.x + std::max(14.0f, (bw - msz.x) * 0.5f), bp0.y + (bh - msz.y) * 0.5f),
                    fg, m.text.c_str());
        dl->PopClipRect();
        cur_y -= (bh + 6.0f);
    }
    if (fonts.small) ImGui::PopFont();
}

void draw_compact_audio_meter(ImDrawList* dl, ImVec2 p0, ImVec2 p1, float peak_dbfs, float rms_dbfs) {
    const float w = std::max(1.0f, p1.x - p0.x);
    const float h = std::max(1.0f, p1.y - p0.y);
    dl->AddRectFilled(p0, p1, IM_COL32(15, 18, 24, 220), 3.0f);

    const auto norm = [](float db) {
        return std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f);
    };
    const float rms_n = norm(rms_dbfs);
    const float peak_n = norm(peak_dbfs);

    if (rms_n > 0.01f) {
        const float fill_h = h * rms_n;
        const ImU32 col = (peak_dbfs >= -1.5f)
                              ? IM_COL32(239, 68, 68, 245)
                              : ((peak_dbfs >= -12.0f) ? IM_COL32(245, 158, 11, 240)
                                                       : IM_COL32(34, 197, 94, 235));
        dl->AddRectFilled(ImVec2(p0.x + 1.0f, p1.y - fill_h), ImVec2(p1.x - 1.0f, p1.y - 1.0f), col, 2.0f);
    }
    if (peak_n > 0.02f) {
        const float py = std::clamp(p1.y - h * peak_n, p0.y + 1.0f, p1.y - 2.0f);
        const ImU32 pcol = (peak_dbfs >= -1.5f) ? IM_COL32(254, 202, 202, 255) : IM_COL32(226, 232, 240, 235);
        dl->AddLine(ImVec2(p0.x + 1.0f, py), ImVec2(p1.x - 1.0f, py), pcol, 1.5f);
    }
    (void)w;
}

void render_grid_multiview(AppState& state,
                           const std::array<const VideoTexture*, kMaxGridSlots>& grid_textures,
                           ImVec2 vp0, ImVec2 vp1, const StudioPalette& pal, const StudioFonts& fonts,
                           const MonitorViewCallbacks& cbs) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const bool is_3x3 = (state.view_mode == MonitorViewMode::Grid3x3);
    const int grid_dim   = is_3x3 ? 3 : 2;
    const int tile_count = grid_dim * grid_dim;  // 9 in 3x3, 4 in 2x2

    const float gutter  = is_3x3 ? 6.0f : 8.0f;
    const float pad     = 6.0f;
    const float inner_w = std::max(120.0f, (vp1.x - vp0.x) - pad * 2.0f - gutter * float(grid_dim - 1));
    const float inner_h = std::max(120.0f, (vp1.y - vp0.y) - pad * 2.0f - gutter * float(grid_dim - 1));
    const float cell_w  = inner_w / float(grid_dim);
    const float cell_h  = inner_h / float(grid_dim);
    const float round   = is_3x3 ? 9.0f : 10.0f;

    for (int i = 0; i < tile_count; ++i) {
        const int col = i % grid_dim;
        const int row = i / grid_dim;
        const ImVec2 c0(vp0.x + pad + float(col) * (cell_w + gutter),
                        vp0.y + pad + float(row) * (cell_h + gutter));
        const ImVec2 c1(c0.x + cell_w, c0.y + cell_h);

        const auto& tile = state.grid_tiles[size_t(i)];
        const VideoTexture* tex = grid_textures[size_t(i)];

        // Cell background
        dl->AddRectFilled(c0, c1, IM_COL32(14, 16, 22, 255), round);

        // Compute top-right VCAM button rect up front so clicking [VCAM] NEVER triggers Solo jump!
        const bool show_vcam_btn = tile.assigned || tile.vcam_enabled;
        ImVec4 vcam_rect(0.0f, 0.0f, 0.0f, 0.0f);
        if (show_vcam_btn) {
            if (fonts.small) ImGui::PushFont(fonts.small);
            const float vw = calc_vcam_pill_width(tile.vcam_enabled, tile.vcam_readers);
            if (fonts.small) ImGui::PopFont();
            const float vh = is_3x3 ? 22.0f : 24.0f;
            // Shift top-row VCAM buttons safely below the auto-hiding floating top bar when it is visible!
            const float top_clear_y = (row == 0 && s_grid_block_active)
                                          ? std::max(c0.y + 8.0f, s_grid_block_rect.w + 6.0f)
                                          : (c0.y + 8.0f);
            const float vx = c1.x - 8.0f - vw;
            vcam_rect = ImVec4(vx, top_clear_y, vx + vw, top_clear_y + vh);
        }

        // Compute top-left Master/Color-Match star pill rect so clicking [★] sets Master without triggering Solo!
        const bool show_star_btn = tile.assigned && (tile.stream_id != 0u);
        ImVec4 star_rect(0.0f, 0.0f, 0.0f, 0.0f);
        if (show_star_btn) {
            const float top_clear_y = (row == 0 && s_grid_block_active)
                                          ? std::max(c0.y + 8.0f, s_grid_block_rect.w + 6.0f)
                                          : (c0.y + 8.0f);
            const float sw = tile.is_color_master ? 84.0f : (tile.color_matched ? 64.0f : 26.0f);
            const float sh = is_3x3 ? 22.0f : 24.0f;
            star_rect = ImVec4(c0.x + 8.0f, top_clear_y, c0.x + 8.0f + sw, top_clear_y + sh);
        }

        // Clickable tile hit area (instant jump to Solo on click!)
        char btn_id[32];
        std::snprintf(btn_id, sizeof(btn_id), "##grid_tile_%d", i);
        ImGui::SetCursorScreenPos(c0);
        ImGui::SetNextItemAllowOverlap();
        const bool clicked_raw = ImGui::InvisibleButton(btn_id, ImVec2(cell_w, cell_h));
        const ImVec2 mp = ImGui::GetIO().MousePos;
        const bool under_bar = s_grid_block_active &&
                               mp.x >= s_grid_block_rect.x && mp.x <= s_grid_block_rect.z &&
                               mp.y >= s_grid_block_rect.y && mp.y <= s_grid_block_rect.w;
        const bool under_vcam = show_vcam_btn &&
                                mp.x >= vcam_rect.x && mp.x <= vcam_rect.z &&
                                mp.y >= vcam_rect.y && mp.y <= vcam_rect.w;
        const bool under_star = show_star_btn &&
                                mp.x >= star_rect.x && mp.x <= star_rect.z &&
                                mp.y >= star_rect.y && mp.y <= star_rect.w;
        const bool blocked = state.roi_drag_mode || under_bar || under_vcam || under_star ||
                             ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
        const bool clicked = clicked_raw && !blocked;
        const bool hovered = ImGui::IsItemHovered() && !blocked;
        if (tile.assigned && hovered) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        }
        if (tile.assigned && clicked && cbs.on_open_tile_solo) {
            cbs.on_open_tile_solo(i);
        }

        if (tile.assigned && tex && tex->has_frame()) {
            const ImVec4 r = fit_aspect(ImVec2(c0.x + 2.0f, c0.y + 2.0f),
                                        ImVec2(c1.x - 2.0f, c1.y - 2.0f),
                                        tex->width(), tex->height());
            dl->AddImage(tex->imgui_texture_id(), ImVec2(r.x, r.y), ImVec2(r.z, r.w));

            // Interactive ROI reference rectangle overlay & drag-to-select on tile
            auto& tr = state.slot_color_trims[size_t(i)];
            const bool custom_roi = (tr.roi_rect[0] > 0.01f || tr.roi_rect[1] > 0.01f ||
                                     tr.roi_rect[2] < 0.99f || tr.roi_rect[3] < 0.99f);
            if (state.roi_drag_mode || (custom_roi && state.color_inspect_slot == i)) {
                const float rw = std::max(1.0f, r.z - r.x);
                const float rh = std::max(1.0f, r.w - r.y);
                if (state.roi_drag_mode && !under_bar && !under_vcam && !under_star &&
                    !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) &&
                    mp.x >= r.x && mp.x <= r.z && mp.y >= r.y && mp.y <= r.w) {
                    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
                    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                        state.roi_dragging = true;
                        state.roi_drag_slot = i;
                        state.color_inspect_slot = i;
                        state.roi_drag_x0 = std::clamp((mp.x - r.x) / rw, 0.0f, 1.0f);
                        state.roi_drag_y0 = std::clamp((mp.y - r.y) / rh, 0.0f, 1.0f);
                    }
                }
                if (state.roi_dragging && state.roi_drag_slot == i) {
                    const float nx1 = std::clamp((mp.x - r.x) / rw, 0.0f, 1.0f);
                    const float ny1 = std::clamp((mp.y - r.y) / rh, 0.0f, 1.0f);
                    tr.roi_rect[0] = std::min(state.roi_drag_x0, nx1);
                    tr.roi_rect[1] = std::min(state.roi_drag_y0, ny1);
                    tr.roi_rect[2] = std::max(tr.roi_rect[0] + 0.05f, std::max(state.roi_drag_x0, nx1));
                    tr.roi_rect[3] = std::max(tr.roi_rect[1] + 0.05f, std::max(state.roi_drag_y0, ny1));
                    tr.roi_rect[2] = std::min(1.0f, tr.roi_rect[2]);
                    tr.roi_rect[3] = std::min(1.0f, tr.roi_rect[3]);
                    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                        state.roi_dragging = false;
                        state.roi_drag_mode = false;
                        if (cbs.on_update_slot_color_trim) cbs.on_update_slot_color_trim(i, tr);
                    }
                }
                const ImVec2 rp0(r.x + tr.roi_rect[0] * rw, r.y + tr.roi_rect[1] * rh);
                const ImVec2 rp1(r.x + tr.roi_rect[2] * rw, r.y + tr.roi_rect[3] * rh);
                dl->AddRect(rp0, rp1, IM_COL32(56, 189, 248, 235), 4.0f, 0, 1.8f);
                dl->AddRectFilled(rp0, rp1, IM_COL32(56, 189, 248, 28), 4.0f);
            }
        } else if (tile.assigned) {
            if (fonts.small) ImGui::PushFont(fonts.small);
            char wait_txt[96];
            std::snprintf(wait_txt, sizeof(wait_txt), "%d. %s — %s",
                          i + 1, tile.name.c_str(),
                          state.lang == UiLang::En ? "Connecting..." : "Підключення...");
            const ImVec2 wsz = ImGui::CalcTextSize(wait_txt);
            dl->AddText(ImVec2(c0.x + (cell_w - wsz.x) * 0.5f, c0.y + (cell_h - wsz.y) * 0.5f),
                        IM_COL32(148, 163, 184, 220), wait_txt);
            if (fonts.small) ImGui::PopFont();
        } else {
            // Empty slot: clean dark mDNS waiting card (0 GPU/CPU load, no flicker)
            const ImVec2 center(c0.x + cell_w * 0.5f, c0.y + cell_h * 0.5f);
            const float circ_r = is_3x3 ? 13.5f : 16.0f;
            dl->AddCircle(ImVec2(center.x, center.y - 12.0f), circ_r, IM_COL32(100, 116, 139, 70), 24, 1.5f);
            if (fonts.small) ImGui::PushFont(fonts.small);
            char slot_num[8];
            std::snprintf(slot_num, sizeof(slot_num), "%d", i + 1);
            const ImVec2 nsz = ImGui::CalcTextSize(slot_num);
            dl->AddText(ImVec2(center.x - nsz.x * 0.5f, center.y - 12.0f - nsz.y * 0.5f),
                        IM_COL32(148, 163, 184, 165), slot_num);
            const char* empty_msg = state.lang == UiLang::En ? "Waiting for camera..." : "Очікування камери...";
            const ImVec2 esz = ImGui::CalcTextSize(empty_msg);
            if (esz.x < cell_w - 16.0f) {
                dl->AddText(ImVec2(center.x - esz.x * 0.5f, center.y + 8.0f),
                            IM_COL32(100, 116, 139, 185), empty_msg);
            }
            if (fonts.small) ImGui::PopFont();
        }

        // Thin rounded Tally border around tile: Red = ON AIR, Green = PREVIEW, Neutral Gray = STANDBY
        ImU32 border_col = IM_COL32(100, 116, 139, 95);
        float border_thick = 1.25f;
        if (tile.assigned) {
            if (tile.tally_state == 2u) {
                border_col = IM_COL32(239, 68, 68, 240);
                border_thick = is_3x3 ? 2.2f : 2.6f;
            } else if (tile.tally_state == 1u) {
                border_col = IM_COL32(34, 197, 94, 220);
                border_thick = is_3x3 ? 1.8f : 2.0f;
            } else {
                border_col = hovered ? IM_COL32(148, 163, 184, 200) : IM_COL32(100, 116, 139, 140);
                border_thick = 1.4f;
            }
        }
        dl->AddRect(ImVec2(c0.x + 1.0f, c0.y + 1.0f), ImVec2(c1.x - 1.0f, c1.y - 1.0f),
                    border_col, round, 0, border_thick);

        // Per-tile [★ Master / Auto ΔE] pill in top-left corner
        if (show_star_btn && (tile.is_color_master || tile.color_matched || hovered || under_star)) {
            if (fonts.small) ImGui::PushFont(fonts.small);
            char sbtn_id[32];
            std::snprintf(sbtn_id, sizeof(sbtn_id), "##tile_star_%d", i);
            const ImVec2 sa(star_rect.x, star_rect.y);
            const ImVec2 sb(star_rect.z, star_rect.w);
            ImGui::SetCursorScreenPos(sa);
            if (ImGui::InvisibleButton(sbtn_id, ImVec2(sb.x - sa.x, sb.y - sa.y))) {
                state.color_inspect_slot = i;
                if (cbs.on_set_color_master) cbs.on_set_color_master(tile.stream_id);
            }
            const bool shov = ImGui::IsItemHovered();
            if (shov) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                ImGui::SetTooltip("%s", state.lang == UiLang::En
                                            ? "Set as Master Reference Camera (★)"
                                            : "Обрати еталонною камерою (★ Master)");
            }
            char slbl[40];
            ImU32 sbg = IM_COL32(15, 18, 24, 195);
            ImU32 sbr = IM_COL32(255, 255, 255, 48);
            ImU32 sfg = IM_COL32(226, 232, 240, 235);
            if (tile.is_color_master) {
                std::snprintf(slbl, sizeof(slbl), "%s", state.lang == UiLang::En ? "★ MASTER" : "★ ЕТАЛОН");
                sbg = IM_COL32(180, 83, 9, 215);
                sbr = IM_COL32(251, 191, 36, 245);
                sfg = IM_COL32(254, 243, 199, 255);
            } else if (tile.color_matched) {
                std::snprintf(slbl, sizeof(slbl), "dE %.2f", tile.delta_e_ok);
                sbg = IM_COL32(6, 95, 70, 205);
                sbr = IM_COL32(52, 211, 153, 230);
                sfg = IM_COL32(209, 250, 229, 255);
            } else {
                std::snprintf(slbl, sizeof(slbl), "★");
            }
            const ImVec2 stsz = ImGui::CalcTextSize(slbl);
            dl->AddRectFilled(sa, sb, sbg, 7.0f);
            dl->AddRect(sa, sb, sbr, 7.0f);
            dl->AddText(ImVec2(sa.x + ((sb.x - sa.x) - stsz.x) * 0.5f,
                               sa.y + ((sb.y - sa.y) - stsz.y) * 0.5f),
                        sfg, slbl);
            if (fonts.small) ImGui::PopFont();
        }

        // Per-tile [VCAM] button in top-right corner
        if (show_vcam_btn) {
            if (fonts.small) ImGui::PushFont(fonts.small);
            char vbtn_id[32];
            std::snprintf(vbtn_id, sizeof(vbtn_id), "##tile_vcam_%d", i);
            if (draw_vcam_pill(dl, vbtn_id, ImVec2(vcam_rect.x, vcam_rect.y),
                               vcam_rect.w - vcam_rect.y, tile.vcam_enabled,
                               tile.vcam_readers, tile.vcam_device_name, state.lang)) {
                if (cbs.on_toggle_tile_vcam) cbs.on_toggle_tile_vcam(i);
            }
            if (fonts.small) ImGui::PopFont();
        }

        // Minimalist adaptive bottom HUD pill + live audio meter bar on assigned tiles
        if (tile.assigned) {
            if (fonts.small) ImGui::PushFont(fonts.small);

            const float inset = is_3x3 ? 7.0f : 10.0f;
            const float meter_w = is_3x3 ? 7.0f : 8.0f;
            const float meter_h = std::clamp(cell_h * 0.34f, 34.0f, 74.0f);
            const ImVec2 mp0(c1.x - inset - meter_w, c1.y - inset - meter_h);
            const ImVec2 mp1(c1.x - inset, c1.y - inset);
            draw_compact_audio_meter(dl, mp0, mp1, tile.audio_peak_dbfs, tile.audio_rms_dbfs);

            char res_part[32] = "";
            if (tile.height > 0) {
                std::snprintf(res_part, sizeof(res_part), "%dp%.0f", tile.height,
                              tile.fps > 1.0f ? tile.fps : 60.0f);
            } else {
                std::snprintf(res_part, sizeof(res_part), "--");
            }

            char pill_txt[220];
            if (cell_w >= 430.0f) {
                char bat_part[32] = "";
                if (tile.battery_pct <= 100u) {
                    std::snprintf(bat_part, sizeof(bat_part), " • %u%%%s",
                                  unsigned(tile.battery_pct), tile.battery_charging ? "+" : "");
                }
                char therm_part[40] = "";
                if (tile.wifi_link_grade == 2u) {
                    std::snprintf(therm_part, sizeof(therm_part), " • Wi-Fi %u%%", unsigned(tile.wifi_rate_scale_pct));
                } else if (tile.wifi_link_grade == 1u) {
                    std::snprintf(therm_part, sizeof(therm_part), " • FEC");
                }
                if (tile.thermal_level >= 4u) {
                    std::strncat(therm_part, " • CRIT", sizeof(therm_part) - std::strlen(therm_part) - 1);
                } else if (tile.thermal_level >= 3u) {
                    std::strncat(therm_part, " • SEV", sizeof(therm_part) - std::strlen(therm_part) - 1);
                }
                const char* role_lbl = tile.is_ullc ? (tile.is_primary ? "PRI" : "SHM") : tile.codec.c_str();
                std::snprintf(pill_txt, sizeof(pill_txt), "%d. %s  •  %s  •  %.1fM  •  %s%s%s",
                              i + 1, tile.name.c_str(), res_part, tile.bitrate_mbps,
                              role_lbl, bat_part, therm_part);
            } else {
                // Compact 3x3 pill so narrow windows stay crisp without truncated noise
                char warn_sfx[16] = "";
                if (tile.thermal_level >= 4u) std::snprintf(warn_sfx, sizeof(warn_sfx), " • CRIT");
                else if (tile.thermal_level >= 3u) std::snprintf(warn_sfx, sizeof(warn_sfx), " • SEV");
                else if (tile.battery_pct <= 15u) std::snprintf(warn_sfx, sizeof(warn_sfx), " • %u%%", unsigned(tile.battery_pct));
                std::snprintf(pill_txt, sizeof(pill_txt), "%d. %s • %s • %.1fM%s",
                              i + 1, tile.name.c_str(), res_part, tile.bitrate_mbps, warn_sfx);
            }

            const ImVec2 tsz = ImGui::CalcTextSize(pill_txt);
            const float max_pw = std::max(70.0f, (mp0.x - 6.0f) - (c0.x + inset));
            const float pw = std::min(max_pw, tsz.x + 26.0f);
            const float ph = is_3x3 ? 23.0f : 26.0f;
            const ImVec2 pp0(c0.x + inset, c1.y - inset - ph);
            const ImVec2 pp1(pp0.x + pw, c1.y - inset);

            const bool warn_health = (tile.battery_pct <= 15u && !tile.battery_charging) ||
                                     (tile.thermal_level >= 3u);
            dl->AddRectFilled(pp0, pp1, IM_COL32(15, 18, 24, 212), 7.5f);
            dl->AddRect(pp0, pp1,
                        warn_health ? IM_COL32(245, 158, 11, 210) : IM_COL32(255, 255, 255, 34),
                        7.5f);

            const ImU32 dot_c = (tile.tally_state == 2u)
                                    ? IM_COL32(239, 68, 68, 255)
                                    : (tile.tally_state == 1u ? IM_COL32(34, 197, 94, 255)
                                                              : IM_COL32(148, 163, 184, 220));
            dl->AddCircleFilled(ImVec2(pp0.x + 9.5f, (pp0.y + pp1.y) * 0.5f), 3.4f, dot_c, 12);
            dl->PushClipRect(ImVec2(pp0.x + 17.0f, pp0.y), ImVec2(pp1.x - 6.0f, pp1.y), true);
            dl->AddText(ImVec2(pp0.x + 18.0f, pp0.y + (ph - tsz.y) * 0.5f),
                        warn_health ? IM_COL32(253, 230, 138, 255) : IM_COL32(241, 245, 249, 245),
                        pill_txt);
            dl->PopClipRect();

            if (fonts.small) ImGui::PopFont();
        }
    }
    (void)pal;
}

void render_overlay_hud(AppState& state, ImVec2 vp0, ImVec2 vp1, const StudioPalette& pal,
                        const StudioFonts& fonts, const MonitorViewCallbacks& cbs) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const LvmTelemetry& tel = state.telemetry;
    const float pad = 14.0f;

    char src_line[160];
    const char* sname = tel.active_source_name[0]
                            ? tel.active_source_name
                            : (tel.active_source_id[0] ? tel.active_source_id : "LanVid");
    for (const auto& s : state.sources) {
        if (s.is_selected) {
            sname = format_source_display_name(s);
            break;
        }
    }
    if (tel.width > 0 && tel.height > 0) {
        std::snprintf(src_line, sizeof(src_line), "%s  ·  %dx%d  ·  %.1f %s  ·  %s%s",
                      sname, tel.width, tel.height, tel.fps, tr(state.lang, Str::UnitFps),
                      tel.codec_name[0] ? tel.codec_name : "DCT",
                      tel.codec_is_hardware ? " HW" : "");
    } else {
        std::snprintf(src_line, sizeof(src_line), "%s", sname);
    }

    if (fonts.small) ImGui::PushFont(fonts.small);
    const ImVec2 lsz = ImGui::CalcTextSize(src_line);
    const ImVec2 lp0(vp0.x + pad, vp0.y + pad);
    const ImVec2 lp1(lp0.x + lsz.x + 32.0f, lp0.y + 30.0f);
    dl->AddRectFilled(lp0, lp1, to_u32(pal.hud_scrim), 9.0f);
    dl->AddRect(lp0, lp1, with_alpha(pal.border, 0.7f), 9.0f);
    const ImVec4 dot_col = (tel.state == LVM_STATE_STREAMING)
                               ? pal.accent_green
                               : ((tel.state == LVM_STATE_SIGNAL_LOST) ? pal.accent_red : pal.accent_amber);
    dl->AddCircleFilled(ImVec2(lp0.x + 12.0f, (lp0.y + lp1.y) * 0.5f), 4.0f, to_u32(dot_col), 12);
    dl->AddText(ImVec2(lp0.x + 22.0f, lp0.y + (30.0f - lsz.y) * 0.5f),
                IM_COL32(242, 242, 247, 255), src_line);

    // Top-right quick HUD action strip (including VCAM + 3x3 Grid!)
    const int si = std::clamp(state.solo_tile_index, 0, int(kMaxGridSlots) - 1);
    const auto& st_tile = state.grid_tiles[size_t(si)];
    const float w_vcam  = calc_vcam_pill_width(st_tile.vcam_enabled, st_tile.vcam_readers);
    const char* lbl_grid = tr(state.lang, Str::BtnGrid3x3);
    const char* lbl_src  = tr(state.lang, Str::BtnSwitchSource);
    const char* lbl_idr  = "IDR";
    const char* lbl_snap = tr(state.lang, Str::BtnSnapshot);
    const char* lbl_fs   = state.fullscreen ? tr(state.lang, Str::BtnExitFullscreen)
                                            : tr(state.lang, Str::BtnFullscreen);

    const float btn_h  = 30.0f;
    const float w_grid = ImGui::CalcTextSize(lbl_grid).x + 20.0f;
    const float w_src  = ImGui::CalcTextSize(lbl_src).x + 26.0f;
    const float w_idr  = ImGui::CalcTextSize(lbl_idr).x + 20.0f;
    const float w_snap = ImGui::CalcTextSize(lbl_snap).x + 20.0f;
    const float w_fs   = ImGui::CalcTextSize(lbl_fs).x + 20.0f;
    const float gap    = 6.0f;
    const float total_w = w_vcam + w_grid + w_src + w_idr + w_snap + w_fs + gap * 5.0f;

    float bx = vp1.x - pad - total_w;
    const float by = vp0.y + pad;

    if (draw_vcam_pill(dl, "##hud_vcam", ImVec2(bx, by), btn_h,
                       st_tile.vcam_enabled, st_tile.vcam_readers, st_tile.vcam_device_name,
                       state.lang)) {
        if (cbs.on_toggle_solo_vcam) cbs.on_toggle_solo_vcam();
    }
    bx += w_vcam + gap;

    auto hud_btn = [&](const char* id, const char* label, float w, bool chevron = false) -> bool {
        const ImVec2 a(bx, by);
        const ImVec2 b(bx + w, by + btn_h);
        ImGui::SetCursorScreenPos(a);
        const bool clk = ImGui::InvisibleButton(id, ImVec2(w, btn_h));
        const bool hov = ImGui::IsItemHovered();
        if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        dl->AddRectFilled(a, b, hov ? IM_COL32(48, 48, 54, 230) : to_u32(pal.hud_scrim), 8.5f);
        dl->AddRect(a, b, with_alpha(pal.border, 0.75f), 8.5f);
        const ImVec2 ts = ImGui::CalcTextSize(label);
        const float tx = chevron ? (a.x + 10.0f) : (a.x + (w - ts.x) * 0.5f);
        dl->AddText(ImVec2(tx, a.y + (btn_h - ts.y) * 0.5f), IM_COL32(242, 242, 247, 255), label);
        if (chevron) {
            draw_icon_chevron(dl, ImVec2(b.x - 11.0f, a.y + btn_h * 0.5f), 11.0f,
                              IM_COL32(190, 190, 196, 255), true);
        }
        bx += w + gap;
        return clk;
    };

    if (hud_btn("##hud_grid3x3", lbl_grid, w_grid)) {
        if (cbs.on_set_view_mode) {
            const MonitorViewMode gm = is_grid_view_mode(state.preferred_grid_mode)
                                           ? state.preferred_grid_mode
                                           : MonitorViewMode::Grid3x3;
            cbs.on_set_view_mode(gm);
        }
    }
    if (hud_btn("##hud_src", lbl_src, w_src, true)) {
        ImGui::OpenPopup("##hud_src_popup");
    }
    if (hud_btn("##hud_idr", lbl_idr, w_idr)) {
        if (cbs.on_request_idr) cbs.on_request_idr();
    }
    if (hud_btn("##hud_snap", lbl_snap, w_snap)) {
        if (cbs.on_save_snapshot) cbs.on_save_snapshot();
    }
    if (hud_btn("##hud_fs", lbl_fs, w_fs)) {
        if (cbs.on_toggle_fullscreen) cbs.on_toggle_fullscreen();
    }
    if (fonts.small) ImGui::PopFont();

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
    if (ImGui::BeginPopup("##hud_src_popup")) {
        if (state.sources.empty()) {
            ImGui::TextColored(pal.text_muted, "%s", tr(state.lang, Str::NoSourcesYet));
        } else {
            for (const auto& s : state.sources) {
                char item[160];
                std::snprintf(item, sizeof(item), "%s (%s) · %dx%d",
                              format_source_display_name(s),
                              s.sender_ip[0] ? s.sender_ip : s.source_id, s.width, s.height);
                if (ImGui::MenuItem(item, nullptr, s.is_selected != 0)) {
                    if (cbs.on_select_source) cbs.on_select_source(s.source_id);
                }
            }
        }
        ImGui::Separator();
        if (ImGui::MenuItem(tr(state.lang, Str::BtnOpenSources))) {
            if (cbs.on_open_sources_tab) cbs.on_open_sources_tab();
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

void render_empty_state_card(AppState& state, ImVec2 vp0, ImVec2 vp1, const StudioPalette& pal,
                             const StudioFonts& fonts, const MonitorViewCallbacks& cbs) {
    const float vw = vp1.x - vp0.x;
    const float vh = vp1.y - vp0.y;
    const float card_w = std::min(460.0f, vw - 40.0f);
    const float card_h = std::min(340.0f, vh - 32.0f);
    const ImVec2 cp0(vp0.x + (vw - card_w) * 0.5f, vp0.y + (vh - card_h) * 0.5f);
    const ImVec2 cp1(cp0.x + card_w, cp0.y + card_h);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(cp0, cp1, to_u32(pal.bg_card), 16.0f);
    dl->AddRect(cp0, cp1, to_u32(pal.border), 16.0f);

    const LvmState st = LvmState(state.telemetry.state);
    const char* title = tr(state.lang, Str::NoSignalTitle);
    const char* subtitle = tr(state.lang, Str::NoSignalSubtitle);
    ImVec4 dot_col = pal.accent_blue;
    if (st == LVM_STATE_SWITCHING) {
        title = tr(state.lang, Str::SwitchingTitle);
        subtitle = tr(state.lang, Str::SwitchingSubtitle);
        dot_col = pal.accent_amber;
    } else if (st == LVM_STATE_SIGNAL_LOST) {
        title = tr(state.lang, Str::SignalLostTitle);
        subtitle = tr(state.lang, Str::SignalLostSubtitle);
        dot_col = pal.accent_red;
    }

    ImGui::SetCursorScreenPos(ImVec2(cp0.x + 22.0f, cp0.y + 20.0f));
    ImGui::BeginGroup();

    const float pulse = 0.65f + 0.35f * std::sin(float(ImGui::GetTime()) * 3.5f);
    const ImVec2 dot_c(cp0.x + card_w * 0.5f, cp0.y + 28.0f);
    dl->AddCircleFilled(dot_c, 9.0f, with_alpha(dot_col, 0.20f * pulse), 20);
    dl->AddCircleFilled(dot_c, 4.5f, to_u32(dot_col), 16);

    if (fonts.medium) ImGui::PushFont(fonts.medium);
    const ImVec2 tsz = ImGui::CalcTextSize(title);
    dl->AddText(ImVec2(cp0.x + (card_w - tsz.x) * 0.5f, cp0.y + 46.0f),
                to_u32(pal.text_primary), title);
    if (fonts.medium) ImGui::PopFont();

    if (fonts.small) ImGui::PushFont(fonts.small);
    ImGui::SetCursorScreenPos(ImVec2(cp0.x + 28.0f, cp0.y + 72.0f));
    ImGui::PushTextWrapPos(cp1.x - 28.0f);
    ImGui::TextColored(pal.text_secondary, "%s", subtitle);
    ImGui::PopTextWrapPos();
    if (fonts.small) ImGui::PopFont();

    if (card_h >= 270.0f && !state.qr_uri.empty()) {
        const float qr_px = std::min(126.0f, card_h - 170.0f);
        ImGui::SetCursorScreenPos(ImVec2(cp0.x + (card_w - qr_px) * 0.5f, cp0.y + 112.0f));
        draw_qr_box(state.qr_uri, qr_px);

        if (fonts.small) ImGui::PushFont(fonts.small);
        char addr_lbl[96];
        std::snprintf(addr_lbl, sizeof(addr_lbl), "UDP :%u · Tally :%u",
                      unsigned(state.telemetry.bound_video_port),
                      unsigned(state.telemetry.bound_tally_port));
        const ImVec2 asz = ImGui::CalcTextSize(addr_lbl);
        dl->AddText(ImVec2(cp0.x + (card_w - asz.x) * 0.5f, cp0.y + 112.0f + qr_px + 8.0f),
                    to_u32(pal.text_muted), addr_lbl);
        if (fonts.small) ImGui::PopFont();
    }

    const float btn_y = cp1.y - 46.0f;
    const char* primary_lbl = (st == LVM_STATE_SIGNAL_LOST) ? tr(state.lang, Str::BtnRequestIdr)
                                                            : tr(state.lang, Str::BtnOpenSources);
    const char* sec_lbl = tr(state.lang, Str::ConnectCopyAddress);
    const float pw = ImGui::CalcTextSize(primary_lbl).x + 28.0f;
    const float sw = ImGui::CalcTextSize(sec_lbl).x + 24.0f;
    const float row_w = pw + 10.0f + sw;
    ImGui::SetCursorScreenPos(ImVec2(cp0.x + (card_w - row_w) * 0.5f, btn_y));
    if (studio_primary_button("##empty_primary", primary_lbl, pal, 30.0f, pw)) {
        if (st == LVM_STATE_SIGNAL_LOST) {
            if (cbs.on_request_idr) cbs.on_request_idr();
        } else {
            if (cbs.on_open_sources_tab) cbs.on_open_sources_tab();
        }
    }
    ImGui::SameLine(0.0f, 10.0f);
    if (studio_secondary_button("##empty_copy", sec_lbl, pal, 30.0f, sw)) {
        if (cbs.on_copy_address) cbs.on_copy_address();
    }

    ImGui::EndGroup();
}

}  // namespace

void render_monitor_view(AppState& state, const VideoTexture& video_tex,
                         const std::array<const VideoTexture*, kMaxGridSlots>& grid_textures,
                         uint64_t now_ms, const StudioPalette& pal, const StudioFonts& fonts,
                         const MonitorViewCallbacks& cbs) {
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    bool any_grid_frame = false;
    for (const VideoTexture* gt : grid_textures) {
        if (gt && gt->has_frame()) any_grid_frame = true;
    }
    const bool any_live = video_tex.has_frame() || any_grid_frame;
    const bool any_popup_open = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
    const bool grid_mode = is_grid_view_mode(state.view_mode);
    const bool mouse_idle_hide = (state.ullc_active || grid_mode) && any_live && !state.hud_pinned &&
                                 !any_popup_open && (now_ms > state.last_mouse_move_ms + 2500ull);
    const bool edge_to_edge = state.fullscreen || mouse_idle_hide;
    const float pad_x = edge_to_edge ? 0.0f : 20.0f;
    const float pad_y = edge_to_edge ? 0.0f : 14.0f;
    const float dock_h = (edge_to_edge || state.ullc_active || grid_mode) ? 0.0f : 66.0f;
    const float gap_y = (dock_h > 0.0f) ? 12.0f : 0.0f;

    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 vp0(origin.x + pad_x, origin.y + pad_y);
    const ImVec2 vp1(origin.x + avail.x - pad_x,
                     std::max(vp0.y + 180.0f, origin.y + avail.y - pad_y - dock_h - gap_y));
    const float vp_w = std::max(100.0f, vp1.x - vp0.x);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float vp_round = edge_to_edge ? 0.0f : 14.0f;
    const ImU32 vp_bg = edge_to_edge ? IM_COL32(10, 10, 12, 255) : to_u32(pal.bg_inset);
    dl->AddRectFilled(vp0, vp1, vp_bg, vp_round);
    if (!edge_to_edge) {
        dl->AddRect(vp0, vp1, to_u32(pal.border), vp_round);
    }

    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool vp_hovered = (mouse.x >= vp0.x && mouse.x <= vp1.x && mouse.y >= vp0.y && mouse.y <= vp1.y);
    const bool show_video = grid_mode
                                ? true
                                : (video_tex.has_frame() &&
                                   (state.telemetry.state == LVM_STATE_STREAMING ||
                                    state.telemetry.state == LVM_STATE_SIGNAL_LOST ||
                                    state.telemetry.state == LVM_STATE_SWITCHING));

    const bool recent_mouse = (now_ms <= state.last_mouse_move_ms + 2500ull);
    const bool ullc_bar_mode = state.ullc_active || !state.ullc_cameras.empty() || grid_mode;
    const bool topbar_visible = ullc_bar_mode &&
                                (state.hud_pinned || any_popup_open || recent_mouse || !show_video);
    s_grid_block_active = topbar_visible;
    s_grid_block_rect = ImVec4(vp0.x + 14.0f, vp0.y + 14.0f, vp1.x - 14.0f, vp0.y + 52.0f);
    const bool topbar_hovered = topbar_visible &&
                                mouse.x >= s_grid_block_rect.x && mouse.x <= s_grid_block_rect.z &&
                                mouse.y >= s_grid_block_rect.y && mouse.y <= s_grid_block_rect.w;

    if (vp_hovered && ImGui::IsWindowHovered() && !any_popup_open && !topbar_hovered &&
        ImGui::IsMouseDoubleClicked(0) && !ImGui::IsAnyItemHovered() && !grid_mode) {
        if (cbs.on_toggle_fullscreen) cbs.on_toggle_fullscreen();
    }

    if (grid_mode) {
        render_grid_multiview(state, grid_textures, vp0, vp1, pal, fonts, cbs);
    } else if (show_video) {
        const ImVec4 r = fit_aspect(ImVec2(vp0.x + 2.0f, vp0.y + 2.0f),
                                    ImVec2(vp1.x - 2.0f, vp1.y - 2.0f),
                                    video_tex.width(), video_tex.height());
        dl->AddImage(video_tex.imgui_texture_id(),
                     ImVec2(r.x, r.y), ImVec2(r.z, r.w));

        // Interactive ROI reference rectangle overlay & drag-to-select in Solo view
        const int solo_si = std::clamp(state.solo_tile_index, 0, int(kMaxGridSlots) - 1);
        auto& solo_tr = state.slot_color_trims[size_t(solo_si)];
        const bool solo_custom_roi = (solo_tr.roi_rect[0] > 0.01f || solo_tr.roi_rect[1] > 0.01f ||
                                      solo_tr.roi_rect[2] < 0.99f || solo_tr.roi_rect[3] < 0.99f);
        if (state.roi_drag_mode || (solo_custom_roi && any_popup_open)) {
            const float rw = std::max(1.0f, r.z - r.x);
            const float rh = std::max(1.0f, r.w - r.y);
            if (state.roi_drag_mode && !topbar_hovered && !any_popup_open &&
                mouse.x >= r.x && mouse.x <= r.z && mouse.y >= r.y && mouse.y <= r.w) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    state.roi_dragging = true;
                    state.roi_drag_slot = solo_si;
                    state.color_inspect_slot = solo_si;
                    state.roi_drag_x0 = std::clamp((mouse.x - r.x) / rw, 0.0f, 1.0f);
                    state.roi_drag_y0 = std::clamp((mouse.y - r.y) / rh, 0.0f, 1.0f);
                }
            }
            if (state.roi_dragging && state.roi_drag_slot == solo_si) {
                const float nx1 = std::clamp((mouse.x - r.x) / rw, 0.0f, 1.0f);
                const float ny1 = std::clamp((mouse.y - r.y) / rh, 0.0f, 1.0f);
                solo_tr.roi_rect[0] = std::min(state.roi_drag_x0, nx1);
                solo_tr.roi_rect[1] = std::min(state.roi_drag_y0, ny1);
                solo_tr.roi_rect[2] = std::min(1.0f, std::max(solo_tr.roi_rect[0] + 0.05f, std::max(state.roi_drag_x0, nx1)));
                solo_tr.roi_rect[3] = std::min(1.0f, std::max(solo_tr.roi_rect[1] + 0.05f, std::max(state.roi_drag_y0, ny1)));
                if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                    state.roi_dragging = false;
                    state.roi_drag_mode = false;
                    if (cbs.on_update_slot_color_trim) cbs.on_update_slot_color_trim(solo_si, solo_tr);
                }
            }
            const ImVec2 rp0(r.x + solo_tr.roi_rect[0] * rw, r.y + solo_tr.roi_rect[1] * rh);
            const ImVec2 rp1(r.x + solo_tr.roi_rect[2] * rw, r.y + solo_tr.roi_rect[3] * rh);
            dl->AddRect(rp0, rp1, IM_COL32(56, 189, 248, 235), 5.0f, 0, 2.0f);
            dl->AddRectFilled(rp0, rp1, IM_COL32(56, 189, 248, 26), 5.0f);
        }

        if (state.telemetry.state == LVM_STATE_SIGNAL_LOST) {
            dl->AddRectFilled(vp0, vp1, IM_COL32(12, 12, 14, 150), vp_round);
            render_empty_state_card(state, vp0, vp1, pal, fonts, cbs);
        }
    } else {
        render_empty_state_card(state, vp0, vp1, pal, fonts, cbs);
    }

    if (!grid_mode && state.ullc_active && show_video) {
        if (state.ullc_tally_state == 2) {
            dl->AddRect(ImVec2(vp0.x + 1.0f, vp0.y + 1.0f), ImVec2(vp1.x - 1.0f, vp1.y - 1.0f),
                        IM_COL32(239, 68, 68, 235), vp_round, 0, 2.5f);
        } else if (state.ullc_tally_state == 1) {
            dl->AddRect(ImVec2(vp0.x + 1.0f, vp0.y + 1.0f), ImVec2(vp1.x - 1.0f, vp1.y - 1.0f),
                        IM_COL32(34, 197, 94, 210), vp_round, 0, 2.0f);
        }
    }

    render_diagnostics_banners(state, vp0, vp1, fonts);

    if (ullc_bar_mode) {
        if (topbar_visible) {
            render_ullc_floating_top_bar(state, vp0, vp1, pal, fonts, cbs);
        }
    } else {
        const bool show_hud =
            show_video && (state.hud_pinned || any_popup_open || (vp_hovered && (!state.fullscreen || recent_mouse)));
        if (show_hud) {
            render_overlay_hud(state, vp0, vp1, pal, fonts, cbs);
        }
    }

    if (edge_to_edge || dock_h <= 0.0f) {
        ImGui::SetCursorScreenPos(origin);
        ImGui::Dummy(avail);
        return;
    }

    // ---- Compact Bottom Control Dock (Quick Source Switcher 1..9 + Stereo Audio Monitor) ----
    const ImVec2 dk0(vp0.x, vp1.y + gap_y);
    ImGui::SetCursorScreenPos(dk0);
    if (begin_studio_card("##monitor_dock", ImVec2(vp_w, dock_h), pal, 14.0f, 14.0f)) {
        const float inner_cy = dk0.y + dock_h * 0.5f;
        const float audio_block_w = 356.0f;
        const float right_start_x = std::max(dk0.x + 280.0f, dk0.x + vp_w - audio_block_w - 14.0f);
        const float max_src_x = right_start_x - 32.0f;

        float lx = dk0.x + 14.0f;
        if (fonts.small) ImGui::PushFont(fonts.small);
        const char* qlabel = tr(state.lang, Str::QuickSourcesLabel);
        const ImVec2 ql_sz = ImGui::CalcTextSize(qlabel);
        ImGui::SetCursorScreenPos(ImVec2(lx, inner_cy - ql_sz.y * 0.5f));
        ImGui::TextColored(pal.text_muted, "%s", qlabel);
        if (fonts.small) ImGui::PopFont();
        lx += ql_sz.x + 12.0f;

        if (state.sources.empty()) {
            const char* empty_lbl = tr(state.lang, Str::NoSourcesYet);
            const ImVec2 esz = ImGui::CalcTextSize(empty_lbl);
            ImGui::SetCursorScreenPos(ImVec2(lx, inner_cy - esz.y * 0.5f));
            ImGui::TextColored(pal.text_muted, "%s", empty_lbl);
        } else {
            int idx = 1;
            for (const auto& s : state.sources) {
                if (lx > max_src_x) break;
                char lbl[80];
                std::snprintf(lbl, sizeof(lbl), "%d. %s", idx, format_source_display_name(s));
                char btn_id[48];
                std::snprintf(btn_id, sizeof(btn_id), "##qsrc_%d", idx);
                ImGui::SetCursorScreenPos(ImVec2(lx, inner_cy - 13.0f));
                if (studio_preset_chip(btn_id, lbl, s.is_selected != 0, pal, fonts)) {
                    if (cbs.on_select_source) cbs.on_select_source(s.source_id);
                }
                lx += ImGui::GetItemRectSize().x + 6.0f;
                ++idx;
            }
        }

        ImDrawList* ddl = ImGui::GetWindowDrawList();
        ddl->AddLine(ImVec2(right_start_x - 14.0f, dk0.y + 12.0f),
                     ImVec2(right_start_x - 14.0f, dk0.y + dock_h - 12.0f),
                     to_u32(pal.border_subtle), 1.0f);

        float rx = right_start_x;
        {
            const ImVec2 sp(rx, inner_cy - 14.0f);
            ImGui::SetCursorScreenPos(sp);
            if (ImGui::InvisibleButton("##dock_mute", ImVec2(28.0f, 28.0f))) {
                const bool next_m = (state.config.audio_muted == 0);
                if (cbs.on_mute_changed) cbs.on_mute_changed(next_m);
            }
            const bool hov = ImGui::IsItemHovered();
            if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            const bool muted = (state.config.audio_muted != 0);
            ddl->AddRectFilled(sp, ImVec2(sp.x + 28.0f, sp.y + 28.0f),
                               to_u32(muted ? pal.accent_red_bg : (hov ? pal.btn_secondary_hover : pal.bg_pill_track)),
                               7.0f);
            draw_icon_speaker(ddl, ImVec2(sp.x + 14.0f, sp.y + 14.0f), 13.5f,
                              to_u32(muted ? pal.accent_red : pal.text_primary), muted);
            rx += 28.0f + 10.0f;
        }

        ImGui::SetCursorScreenPos(ImVec2(rx, inner_cy - 11.0f));
        float vol = state.config.audio_volume;
        if (studio_slider_float("##dock_vol", &vol, 0.0f, 1.5f, pal, 86.0f)) {
            if (cbs.on_volume_changed) cbs.on_volume_changed(vol);
        }
        rx += 86.0f + 10.0f;

        ImGui::SetCursorScreenPos(ImVec2(rx, inner_cy - 6.0f));
        const float pl = state.config.audio_muted ? -120.0f : state.telemetry.audio_peak_l_dbfs;
        const float pr = state.config.audio_muted ? -120.0f : state.telemetry.audio_peak_r_dbfs;
        studio_vu_bar_horizontal(pl, pr, 72.0f, 12.0f, pal);
        rx += 72.0f + 12.0f;

        ImGui::SetCursorScreenPos(ImVec2(rx, inner_cy - 14.0f));
        if (studio_secondary_button("##dock_idr", "IDR", pal, 28.0f, 48.0f)) {
            if (cbs.on_request_idr) cbs.on_request_idr();
        }
        rx += 48.0f + 6.0f;
        ImGui::SetCursorScreenPos(ImVec2(rx, inner_cy - 14.0f));
        if (studio_secondary_button("##dock_snap", tr(state.lang, Str::BtnSnapshot), pal, 28.0f, 78.0f)) {
            if (cbs.on_save_snapshot) cbs.on_save_snapshot();
        }
    }
    end_studio_card();
}

}  // namespace lvm::ui
