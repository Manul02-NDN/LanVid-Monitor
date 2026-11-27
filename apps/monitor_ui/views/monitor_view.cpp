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

void render_overlay_hud(AppState& state, ImVec2 vp0, ImVec2 vp1, const StudioPalette& pal,
                        const StudioFonts& fonts, const MonitorViewCallbacks& cbs) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const LvmTelemetry& tel = state.telemetry;
    const float pad = 14.0f;

    // Top-left active source pill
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

    // Top-right quick HUD action strip
    const char* lbl_src = tr(state.lang, Str::BtnSwitchSource);
    const char* lbl_idr = "IDR";
    const char* lbl_snap = tr(state.lang, Str::BtnSnapshot);
    const char* lbl_fs = state.fullscreen ? tr(state.lang, Str::BtnExitFullscreen)
                                          : tr(state.lang, Str::BtnFullscreen);

    const float btn_h = 30.0f;
    const float w_src = ImGui::CalcTextSize(lbl_src).x + 26.0f;
    const float w_idr = ImGui::CalcTextSize(lbl_idr).x + 20.0f;
    const float w_snap = ImGui::CalcTextSize(lbl_snap).x + 20.0f;
    const float w_fs = ImGui::CalcTextSize(lbl_fs).x + 20.0f;
    const float gap = 6.0f;
    const float total_w = w_src + w_idr + w_snap + w_fs + gap * 3.0f;

    float bx = vp1.x - pad - total_w;
    const float by = vp0.y + pad;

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

    // Instant source switcher popover right on top of the Monitor viewport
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

    // Status pill centered
    const float pulse = 0.65f + 0.35f * std::sin(float(ImGui::GetTime()) * 3.5f);
    const ImVec2 dot_c(cp0.x + card_w * 0.5f, cp0.y + 28.0f);
    dl->AddCircleFilled(dot_c, 9.0f, with_alpha(dot_col, 0.20f * pulse), 20);
    dl->AddCircleFilled(dot_c, 4.5f, to_u32(dot_col), 16);

    // Title
    if (fonts.medium) ImGui::PushFont(fonts.medium);
    const ImVec2 tsz = ImGui::CalcTextSize(title);
    dl->AddText(ImVec2(cp0.x + (card_w - tsz.x) * 0.5f, cp0.y + 46.0f),
                to_u32(pal.text_primary), title);
    if (fonts.medium) ImGui::PopFont();

    // Subtitle wrapped cleanly
    if (fonts.small) ImGui::PushFont(fonts.small);
    ImGui::SetCursorScreenPos(ImVec2(cp0.x + 28.0f, cp0.y + 72.0f));
    ImGui::PushTextWrapPos(cp1.x - 28.0f);
    ImGui::TextColored(pal.text_secondary, "%s", subtitle);
    ImGui::PopTextWrapPos();
    if (fonts.small) ImGui::PopFont();

    // QR Code + endpoint pill when there's vertical space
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

    // Action buttons at bottom of empty card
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

void render_monitor_view(AppState& state, const VideoTexture& video_tex, uint64_t now_ms,
                         const StudioPalette& pal, const StudioFonts& fonts,
                         const MonitorViewCallbacks& cbs) {
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float pad_x = state.fullscreen ? 0.0f : 20.0f;
    const float pad_y = state.fullscreen ? 0.0f : 14.0f;
    const float dock_h = state.fullscreen ? 0.0f : 66.0f;
    const float gap_y = state.fullscreen ? 0.0f : 12.0f;

    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 vp0(origin.x + pad_x, origin.y + pad_y);
    const ImVec2 vp1(origin.x + avail.x - pad_x,
                     std::max(vp0.y + 180.0f, origin.y + avail.y - pad_y - dock_h - gap_y));
    const float vp_w = std::max(100.0f, vp1.x - vp0.x);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float vp_round = state.fullscreen ? 0.0f : 14.0f;
    const ImU32 vp_bg = state.fullscreen ? IM_COL32(10, 10, 12, 255) : to_u32(pal.bg_inset);
    dl->AddRectFilled(vp0, vp1, vp_bg, vp_round);
    if (!state.fullscreen) {
        dl->AddRect(vp0, vp1, to_u32(pal.border), vp_round);
    }

    // Track hover & double-click for Fullscreen toggle
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool vp_hovered = (mouse.x >= vp0.x && mouse.x <= vp1.x && mouse.y >= vp0.y && mouse.y <= vp1.y);
    if (vp_hovered && ImGui::IsMouseDoubleClicked(0) && !ImGui::IsAnyItemHovered()) {
        if (cbs.on_toggle_fullscreen) cbs.on_toggle_fullscreen();
    }

    // Render GPU video frame (aspect-preserving, zero-tear)
    const bool show_video = video_tex.has_frame() &&
                            (state.telemetry.state == LVM_STATE_STREAMING ||
                             state.telemetry.state == LVM_STATE_SIGNAL_LOST ||
                             state.telemetry.state == LVM_STATE_SWITCHING);
    if (show_video) {
        const ImVec4 r = fit_aspect(ImVec2(vp0.x + 2.0f, vp0.y + 2.0f),
                                    ImVec2(vp1.x - 2.0f, vp1.y - 2.0f),
                                    video_tex.width(), video_tex.height());
        dl->AddImage(reinterpret_cast<ImTextureID>(video_tex.texture()),
                     ImVec2(r.x, r.y), ImVec2(r.z, r.w));

        // Dim slightly with clear badge if signal was lost while holding last frame
        if (state.telemetry.state == LVM_STATE_SIGNAL_LOST) {
            dl->AddRectFilled(vp0, vp1, IM_COL32(12, 12, 14, 150), vp_round);
            render_empty_state_card(state, vp0, vp1, pal, fonts, cbs);
        }
    } else {
        render_empty_state_card(state, vp0, vp1, pal, fonts, cbs);
    }

    // Show sleek floating HUD on hover, recent mouse motion, popup open, or pinned
    const bool recent_mouse = (now_ms >= state.last_mouse_move_ms) &&
                              ((now_ms - state.last_mouse_move_ms) < 2200ull);
    const bool popup_open = ImGui::IsPopupOpen("##hud_src_popup");
    const bool show_hud =
        show_video && (state.hud_pinned || popup_open || (vp_hovered && (!state.fullscreen || recent_mouse)));
    if (show_hud) {
        render_overlay_hud(state, vp0, vp1, pal, fonts, cbs);
    }

    if (state.fullscreen) {
        ImGui::SetCursorScreenPos(origin);
        ImGui::Dummy(avail);
        return;
    }

    // ---- Compact Bottom Control Dock (Quick Source Switcher + Stereo Audio Monitor) ----
    const ImVec2 dk0(vp0.x, vp1.y + gap_y);
    ImGui::SetCursorScreenPos(dk0);
    if (begin_studio_card("##monitor_dock", ImVec2(vp_w, dock_h), pal, 14.0f, 14.0f)) {
        const float inner_cy = dk0.y + dock_h * 0.5f;
        const float audio_block_w = 356.0f;
        const float right_start_x = std::max(dk0.x + 280.0f, dk0.x + vp_w - audio_block_w - 14.0f);
        const float max_src_x = right_start_x - 32.0f;

        // Left side: Quick source pills (1..9), precisely centered on inner_cy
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

        // Right side: Stereo VU + Volume Slider + Mute + IDR / Snapshot (all centered on inner_cy)
        ImDrawList* ddl = ImGui::GetWindowDrawList();
        ddl->AddLine(ImVec2(right_start_x - 14.0f, dk0.y + 12.0f),
                     ImVec2(right_start_x - 14.0f, dk0.y + dock_h - 12.0f),
                     to_u32(pal.border_subtle), 1.0f);

        float rx = right_start_x;
        // Speaker mute button (28x28)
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

        // Volume slider (86x22)
        ImGui::SetCursorScreenPos(ImVec2(rx, inner_cy - 11.0f));
        float vol = state.config.audio_volume;
        if (studio_slider_float("##dock_vol", &vol, 0.0f, 1.5f, pal, 86.0f)) {
            if (cbs.on_volume_changed) cbs.on_volume_changed(vol);
        }
        rx += 86.0f + 10.0f;

        // Compact Stereo VU (72x12)
        ImGui::SetCursorScreenPos(ImVec2(rx, inner_cy - 6.0f));
        const float pl = state.config.audio_muted ? -120.0f : state.telemetry.audio_peak_l_dbfs;
        const float pr = state.config.audio_muted ? -120.0f : state.telemetry.audio_peak_r_dbfs;
        studio_vu_bar_horizontal(pl, pr, 72.0f, 12.0f, pal);
        rx += 72.0f + 12.0f;

        // IDR + Snapshot buttons (28 high)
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
