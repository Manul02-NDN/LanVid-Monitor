#include "views/sources_view.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <imgui.h>

#include "theme/i18n.hpp"
#include "theme/qr_code.hpp"
#include "theme/studio_icons.hpp"
#include "theme/studio_widgets.hpp"
#include "vcam/vcam_registry.hpp"

namespace lvm::ui {

namespace {

int find_assigned_or_pinned_slot(const AppState& state, const std::string& cam_key, uint16_t stream_id = 0) {
    for (size_t i = 0; i < kMaxGridSlots; ++i) {
        const auto& gt = state.grid_tiles[i];
        if (gt.assigned && ((!cam_key.empty() && gt.key == cam_key) ||
                            (stream_id != 0 && gt.stream_id == stream_id))) {
            return int(i);
        }
    }
    if (!cam_key.empty()) {
        for (size_t i = 0; i < kMaxGridSlots; ++i) {
            if (state.pinned_slot_keys[i] == cam_key) return int(i);
        }
    }
    return -1;
}

// Draws compact right-aligned [Slot N ▾] + [VCAM] controls inside a camera row on the Sources page.
// Returns the left X boundary occupied by these controls so the rest of the row never overlaps them.
float draw_row_slot_and_vcam_controls(ImDrawList* dl,
                                      AppState& state,
                                      const StudioPalette& pal,
                                      const StudioFonts& fonts,
                                      const SourcesViewCallbacks& cbs,
                                      const std::string& cam_key,
                                      const std::string& cam_name,
                                      int slot_idx,
                                      float right_x,
                                      float cy) {
    if (fonts.small) ImGui::PushFont(fonts.small);

    const bool has_slot     = (slot_idx >= 0 && size_t(slot_idx) < kMaxGridSlots);
    const bool vcam_enabled = has_slot ? state.grid_tiles[size_t(slot_idx)].vcam_enabled : false;
    const uint32_t readers  = has_slot ? state.grid_tiles[size_t(slot_idx)].vcam_readers : 0u;
    const bool vcam_live    = vcam_enabled && (readers > 0u);
    const std::string dev_name =
        has_slot ? state.grid_tiles[size_t(slot_idx)].vcam_device_name
                 : lvm::vcam::format_virtual_camera_friendly_name(0, cam_name);

    // 1. [VCAM] / [● VCAM LIVE] pill button
    const char* vlbl  = vcam_live ? "VCAM LIVE" : "VCAM";
    const ImVec2 vtsz = ImGui::CalcTextSize(vlbl);
    const float dot_w = vcam_enabled ? 11.0f : 0.0f;
    const float vw    = vtsz.x + dot_w + 16.0f;
    const float vh    = 24.0f;
    float cur_x       = right_x - vw;
    {
        const ImVec2 va(cur_x, cy - vh * 0.5f);
        const ImVec2 vb(cur_x + vw, cy + vh * 0.5f);
        ImGui::SetCursorScreenPos(va);
        if (ImGui::InvisibleButton("##row_vcam_btn", ImVec2(vw, vh))) {
            if (cbs.on_set_camera_vcam) cbs.on_set_camera_vcam(cam_key, !vcam_enabled);
        }
        const bool hov = ImGui::IsItemHovered();
        if (hov) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            ImGui::SetTooltip("%s\n%s",
                              dev_name.c_str(),
                              tr(state.lang, vcam_live ? Str::TipVCamLive
                                                       : (vcam_enabled ? Str::TipVCamReady : Str::TipVCamOff)));
        }

        ImU32 bg = hov ? to_u32(pal.btn_secondary_hover) : to_u32(pal.bg_pill_track);
        ImU32 br = to_u32(pal.border);
        ImU32 fg = to_u32(pal.text_secondary);
        if (vcam_live) {
            bg = IM_COL32(5, 150, 105, 200);
            br = IM_COL32(110, 231, 183, 240);
            fg = IM_COL32(255, 255, 255, 255);
        } else if (vcam_enabled) {
            bg = IM_COL32(37, 99, 235, 185);
            br = IM_COL32(147, 197, 253, 235);
            fg = IM_COL32(255, 255, 255, 255);
        }
        dl->AddRectFilled(va, vb, bg, 7.0f);
        dl->AddRect(va, vb, br, 7.0f);
        float tx = va.x + 8.0f;
        if (vcam_enabled) {
            dl->AddCircleFilled(ImVec2(tx + 3.0f, cy), 3.0f,
                                vcam_live ? IM_COL32(167, 243, 208, 255) : IM_COL32(191, 219, 254, 255), 10);
            tx += dot_w;
        }
        dl->AddText(ImVec2(tx, cy - vtsz.y * 0.5f), fg, vlbl);
    }

    // 2. [Слот 1..9 ▾] selector pill
    char slbl[32];
    if (has_slot) {
        std::snprintf(slbl, sizeof(slbl), "%s %d \xE2\x96\xBE",
                      state.lang == UiLang::En ? "Slot" : "Слот", slot_idx + 1);
    } else {
        std::snprintf(slbl, sizeof(slbl), "%s \xE2\x96\xBE",
                      state.lang == UiLang::En ? "Slot -" : "Слот -");
    }
    const ImVec2 stsz = ImGui::CalcTextSize(slbl);
    const float sw    = stsz.x + 16.0f;
    cur_x -= (8.0f + sw);
    {
        const ImVec2 sa(cur_x, cy - vh * 0.5f);
        const ImVec2 sb(cur_x + sw, cy + vh * 0.5f);
        ImGui::SetCursorScreenPos(sa);
        if (ImGui::InvisibleButton("##row_slot_btn", ImVec2(sw, vh))) {
            ImGui::OpenPopup("##row_slot_popup");
        }
        const bool hov = ImGui::IsItemHovered();
        if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        dl->AddRectFilled(sa, sb, to_u32(hov ? pal.btn_secondary_hover : pal.bg_pill_track), 7.0f);
        dl->AddRect(sa, sb, to_u32(pal.border), 7.0f);
        dl->AddText(ImVec2(sa.x + 8.0f, cy - stsz.y * 0.5f), to_u32(pal.text_secondary), slbl);
    }

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
    if (ImGui::BeginPopup("##row_slot_popup")) {
        ImGui::TextColored(pal.text_muted, "%s",
                           state.lang == UiLang::En ? "3×3 Grid & Virtual Cam Slot"
                                                    : "Слот сітки 3×3 та Віртуальної Камери");
        for (int s = 0; s < int(kMaxGridSlots); ++s) {
            char item[160];
            const auto& gt = state.grid_tiles[size_t(s)];
            if (gt.assigned && gt.key != cam_key) {
                std::snprintf(item, sizeof(item), "%s %d  —  %s",
                              state.lang == UiLang::En ? "Slot" : "Слот", s + 1, gt.name.c_str());
            } else {
                std::snprintf(item, sizeof(item), "%s %d  (LanVid Cam %d)",
                              state.lang == UiLang::En ? "Slot" : "Слот", s + 1, s + 1);
            }
            if (ImGui::MenuItem(item, nullptr, slot_idx == s)) {
                if (cbs.on_assign_camera_slot) cbs.on_assign_camera_slot(cam_key, s);
            }
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();

    if (fonts.small) ImGui::PopFont();
    return cur_x;
}

void draw_source_row(const LvmSourceInfo& s, int row_idx, AppState& state,
                     const StudioPalette& pal, const StudioFonts& fonts,
                     const SourcesViewCallbacks& cbs) {
    ImGui::PushID(row_idx);
    const float row_w = ImGui::GetContentRegionAvail().x;
    const float row_h = 64.0f;
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + row_w, p0.y + row_h);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const std::string cam_key = make_lvsp_camera_key(s);
    const int slot_idx        = find_assigned_or_pinned_slot(state, cam_key);
    const bool in_grid        = is_grid_view_mode(state.view_mode) &&
                                (slot_idx >= 0 && state.grid_tiles[size_t(slot_idx)].assigned);
    const bool selected       = (s.is_selected != 0) || in_grid;

    if (selected) {
        dl->AddRectFilled(p0, p1, with_alpha(pal.accent_blue_bg, pal.is_dark ? 0.35f : 0.45f), 10.0f);
        dl->AddRect(p0, p1, with_alpha(pal.accent_blue, 0.55f), 10.0f);
    }

    const float cy = p0.y + row_h * 0.5f;

    const ImVec2 ic0(p0.x + 12.0f, cy - 16.0f);
    const ImVec2 ic1(ic0.x + 32.0f, ic0.y + 32.0f);
    dl->AddRectFilled(ic0, ic1, to_u32(selected ? pal.accent_blue_bg : pal.bg_pill_track), 8.0f);
    draw_icon_camera(dl, ImVec2((ic0.x + ic1.x) * 0.5f, cy), 14.0f,
                     to_u32(selected ? pal.accent_blue_text : pal.text_secondary));

    const float tx = ic1.x + 12.0f;
    const char* title = format_source_display_name(s);
    dl->AddText(ImVec2(tx, p0.y + 11.0f), to_u32(pal.text_primary), title);
    float bx = tx + ImGui::CalcTextSize(title).x + 8.0f;

    if (selected) {
        ImGui::SetCursorScreenPos(ImVec2(bx, p0.y + 10.0f));
        const char* grid_tag = (state.view_mode == MonitorViewMode::Grid2x2) ? "2\xC3\x97" "2 GRID" : "3\xC3\x97" "3 GRID";
        studio_badge(in_grid ? grid_tag : tr(state.lang, Str::BadgeOnMonitor),
                     pal.accent_blue_bg, pal.accent_blue_text, fonts);
        bx += ImGui::GetItemRectSize().x + 6.0f;
    }
    if (s.codec[0] != '\0') {
        ImGui::SetCursorScreenPos(ImVec2(bx, p0.y + 10.0f));
        studio_badge(s.codec, pal.bg_pill_track, pal.text_secondary, fonts);
        bx += ImGui::GetItemRectSize().x + 6.0f;
    }
    if (slot_idx >= 0 && state.grid_tiles[size_t(slot_idx)].vcam_enabled) {
        char vtag[32];
        std::snprintf(vtag, sizeof(vtag), "LanVid Cam %d", slot_idx + 1);
        ImGui::SetCursorScreenPos(ImVec2(bx, p0.y + 10.0f));
        studio_badge(vtag, pal.accent_green_bg, pal.accent_green_text, fonts);
        bx += ImGui::GetItemRectSize().x + 6.0f;
    }
    if (s.battery_pct >= 0 && s.battery_pct <= 100) {
        char bat[24];
        std::snprintf(bat, sizeof(bat), "%d%%", s.battery_pct);
        ImGui::SetCursorScreenPos(ImVec2(bx, p0.y + 10.0f));
        studio_badge(bat, pal.accent_amber_bg, pal.accent_amber, fonts);
    }

    // Right controls: Toggle + "Показати →" + [VCAM] + [Слот N ▾]
    const float toggle_x = p1.x - 14.0f - 38.0f;
    bool tog_val = (s.is_selected != 0);
    ImGui::SetCursorScreenPos(ImVec2(toggle_x, cy - 10.5f));
    if (studio_toggle("##src_tog", &tog_val, pal)) {
        if (tog_val) {
            if (cbs.on_select_source) cbs.on_select_source(s.source_id);
        } else {
            if (cbs.on_clear_selection) cbs.on_clear_selection();
        }
    }

    const char* act_lbl = (s.is_selected != 0) ? tr(state.lang, Str::BtnShowingAction)
                                               : tr(state.lang, Str::BtnShowAction);
    char act_txt[64];
    std::snprintf(act_txt, sizeof(act_txt), "%s \xE2\x86\x92", act_lbl);
    const ImVec2 asz = ImGui::CalcTextSize(act_txt);
    const float ax = toggle_x - asz.x - 14.0f;
    ImGui::SetCursorScreenPos(ImVec2(ax - 4.0f, cy - 13.0f));
    if (ImGui::InvisibleButton("##src_show", ImVec2(asz.x + 8.0f, 26.0f))) {
        if (cbs.on_select_source) cbs.on_select_source(s.source_id);
        if (cbs.on_switch_to_monitor_tab) cbs.on_switch_to_monitor_tab();
    }
    const bool act_hov = ImGui::IsItemHovered();
    if (act_hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    dl->AddText(ImVec2(ax, cy - asz.y * 0.5f),
                to_u32(act_hov || selected ? pal.text_primary : pal.text_secondary), act_txt);

    float ctrl_left = ax - 10.0f;
    if (s.online) {
        ctrl_left = draw_row_slot_and_vcam_controls(
            dl, state, pal, fonts, cbs, cam_key, title, slot_idx, ax - 12.0f, cy);
    }

    // Bottom technical subtitle line (clipped cleanly before right-hand controls)
    if (fonts.small) ImGui::PushFont(fonts.small);
    const ImVec4 dot_col = s.online ? pal.accent_green : pal.text_muted;
    dl->AddCircleFilled(ImVec2(tx + 3.5f, p0.y + 42.0f), 3.2f, to_u32(dot_col), 10);

    char sub[192];
    if (s.width > 0 && s.height > 0) {
        std::snprintf(sub, sizeof(sub), "%s · %s · %dx%d · %.1f %s · %.1f %s",
                      s.online ? tr(state.lang, Str::BadgeOnline) : tr(state.lang, Str::BadgeOffline),
                      s.sender_ip[0] ? s.sender_ip : s.source_id, s.width, s.height, s.fps,
                      tr(state.lang, Str::UnitFps), s.bitrate_mbps, tr(state.lang, Str::UnitMbps));
    } else {
        std::snprintf(sub, sizeof(sub), "%s · %s",
                      s.online ? tr(state.lang, Str::BadgeOnline) : tr(state.lang, Str::BadgeOffline),
                      s.sender_ip[0] ? s.sender_ip : s.source_id);
    }
    dl->PushClipRect(ImVec2(tx + 10.0f, p0.y + 30.0f), ImVec2(std::max(tx + 40.0f, ctrl_left - 8.0f), p1.y), true);
    dl->AddText(ImVec2(tx + 12.0f, p0.y + 35.5f), to_u32(pal.text_muted), sub);
    dl->PopClipRect();
    if (fonts.small) ImGui::PopFont();

    dl->AddLine(ImVec2(p0.x + 12.0f, p1.y - 1.0f), ImVec2(p1.x - 12.0f, p1.y - 1.0f),
                to_u32(pal.border_subtle), 1.0f);

    ImGui::SetCursorScreenPos(ImVec2(p0.x, p1.y));
    ImGui::Dummy(ImVec2(row_w, 2.0f));
    ImGui::PopID();
}

void draw_ullc_camera_row(const DiscoveredUllcCamera& cam, int row_idx, AppState& state,
                          const StudioPalette& pal, const StudioFonts& fonts,
                          const SourcesViewCallbacks& cbs) {
    ImGui::PushID(500 + row_idx);
    const float row_w = ImGui::GetContentRegionAvail().x;
    const float row_h = 64.0f;
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + row_w, p0.y + row_h);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const int slot_idx = find_assigned_or_pinned_slot(state, cam.uuid, cam.stream_id);
    const GridTileState* match_tile =
        (slot_idx >= 0 && state.grid_tiles[size_t(slot_idx)].assigned)
            ? &state.grid_tiles[size_t(slot_idx)]
            : nullptr;

    const bool in_solo = (state.view_mode == MonitorViewMode::Solo) &&
                         ((slot_idx >= 0 && slot_idx == state.solo_tile_index && match_tile != nullptr) ||
                          (!state.selected_ullc_uuid.empty() && state.selected_ullc_uuid == cam.uuid) ||
                          (state.active_ullc_stream_id != 0 && state.active_ullc_stream_id == cam.stream_id));
    const bool in_grid = is_grid_view_mode(state.view_mode) && (match_tile != nullptr);
    const bool selected = in_solo || in_grid;

    if (selected) {
        dl->AddRectFilled(p0, p1, with_alpha(pal.accent_blue_bg, pal.is_dark ? 0.35f : 0.45f), 10.0f);
        dl->AddRect(p0, p1, with_alpha(pal.accent_blue, 0.55f), 10.0f);
    }

    const float cy = p0.y + row_h * 0.5f;
    const ImVec2 ic0(p0.x + 12.0f, cy - 16.0f);
    const ImVec2 ic1(ic0.x + 32.0f, ic0.y + 32.0f);
    dl->AddRectFilled(ic0, ic1, to_u32(selected ? pal.accent_blue_bg : pal.bg_pill_track), 8.0f);
    draw_icon_camera(dl, ImVec2((ic0.x + ic1.x) * 0.5f, cy), 14.0f,
                     to_u32(selected ? pal.accent_blue_text : pal.text_secondary));

    const float tx = ic1.x + 12.0f;
    const char* title = cam.name.empty() ? "LanVid Camera" : cam.name.c_str();
    dl->AddText(ImVec2(tx, p0.y + 11.0f), to_u32(pal.text_primary), title);
    float bx = tx + ImGui::CalcTextSize(title).x + 8.0f;

    if (selected) {
        ImGui::SetCursorScreenPos(ImVec2(bx, p0.y + 10.0f));
        const char* grid_tag = (state.view_mode == MonitorViewMode::Grid2x2) ? "2\xC3\x97" "2 GRID" : "3\xC3\x97" "3 GRID";
        studio_badge(in_grid ? grid_tag : tr(state.lang, Str::BadgeOnMonitor),
                     pal.accent_blue_bg, pal.accent_blue_text, fonts);
        bx += ImGui::GetItemRectSize().x + 6.0f;
    }
    ImGui::SetCursorScreenPos(ImVec2(bx, p0.y + 10.0f));
    studio_badge("ULLC-HE", pal.accent_green_bg, pal.accent_green_text, fonts);
    bx += ImGui::GetItemRectSize().x + 6.0f;

    if (slot_idx >= 0 && state.grid_tiles[size_t(slot_idx)].vcam_enabled) {
        char vtag[32];
        std::snprintf(vtag, sizeof(vtag), "LanVid Cam %d", slot_idx + 1);
        ImGui::SetCursorScreenPos(ImVec2(bx, p0.y + 10.0f));
        studio_badge(vtag, pal.accent_blue_bg, pal.accent_blue_text, fonts);
        bx += ImGui::GetItemRectSize().x + 6.0f;
    }

    const uint8_t bat_pct = match_tile ? match_tile->battery_pct
                                       : (in_solo ? state.ullc_battery_pct : uint8_t(255));
    if (bat_pct <= 100u) {
        char bat[24];
        std::snprintf(bat, sizeof(bat), "%u%%", unsigned(bat_pct));
        ImGui::SetCursorScreenPos(ImVec2(bx, p0.y + 10.0f));
        studio_badge(bat, pal.accent_amber_bg, pal.accent_amber, fonts);
    }

    const float toggle_x = p1.x - 14.0f - 38.0f;
    bool tog_val = (match_tile != nullptr) || in_solo;
    const bool tog_was = tog_val;
    ImGui::SetCursorScreenPos(ImVec2(toggle_x, cy - 10.5f));
    if (studio_toggle("##ullc_src_tog", &tog_val, pal)) {
        if (tog_val && !tog_was && cbs.on_select_ullc_camera) {
            cbs.on_select_ullc_camera(cam.uuid);
        } else if (!tog_val && tog_was && cbs.on_stop_ullc_camera) {
            cbs.on_stop_ullc_camera(cam.uuid);
        }
    }

    const char* act_lbl = in_solo ? tr(state.lang, Str::BtnShowingAction)
                                  : tr(state.lang, Str::BtnShowAction);
    char act_txt[64];
    std::snprintf(act_txt, sizeof(act_txt), "%s \xE2\x86\x92", act_lbl);
    const ImVec2 asz = ImGui::CalcTextSize(act_txt);
    const float ax = toggle_x - asz.x - 14.0f;
    ImGui::SetCursorScreenPos(ImVec2(ax - 4.0f, cy - 13.0f));
    if (ImGui::InvisibleButton("##ullc_src_show", ImVec2(asz.x + 8.0f, 26.0f))) {
        if (cbs.on_select_ullc_camera) cbs.on_select_ullc_camera(cam.uuid);
        if (cbs.on_switch_to_monitor_tab) cbs.on_switch_to_monitor_tab();
    }
    const bool act_hov = ImGui::IsItemHovered();
    if (act_hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    dl->AddText(ImVec2(ax, cy - asz.y * 0.5f),
                to_u32(act_hov || selected ? pal.text_primary : pal.text_secondary), act_txt);

    const float ctrl_left = draw_row_slot_and_vcam_controls(
        dl, state, pal, fonts, cbs, cam.uuid, title, slot_idx, ax - 12.0f, cy);

    if (fonts.small) ImGui::PushFont(fonts.small);
    dl->AddCircleFilled(ImVec2(tx + 3.5f, p0.y + 42.0f), 3.2f, to_u32(pal.accent_green), 10);

    char sub[192];
    if (match_tile && match_tile->width > 0 && match_tile->height > 0) {
        std::snprintf(sub, sizeof(sub), "%s · %s:%u · %dx%d · %.1f %s · %.1f %s",
                      tr(state.lang, Str::BadgeOnline), cam.ip.c_str(),
                      unsigned(cam.lvsp_port ? cam.lvsp_port : 5029),
                      match_tile->width, match_tile->height, match_tile->fps,
                      tr(state.lang, Str::UnitFps), match_tile->bitrate_mbps,
                      tr(state.lang, Str::UnitMbps));
    } else {
        std::snprintf(sub, sizeof(sub), "%s · %s:%u · SID #%u",
                      tr(state.lang, Str::BadgeOnline), cam.ip.c_str(),
                      unsigned(cam.lvsp_port ? cam.lvsp_port : 5029),
                      unsigned(cam.stream_id));
    }
    dl->PushClipRect(ImVec2(tx + 10.0f, p0.y + 30.0f), ImVec2(std::max(tx + 40.0f, ctrl_left - 8.0f), p1.y), true);
    dl->AddText(ImVec2(tx + 12.0f, p0.y + 35.5f), to_u32(pal.text_muted), sub);
    dl->PopClipRect();
    if (fonts.small) ImGui::PopFont();

    dl->AddLine(ImVec2(p0.x + 12.0f, p1.y - 1.0f), ImVec2(p1.x - 12.0f, p1.y - 1.0f),
                to_u32(pal.border_subtle), 1.0f);

    ImGui::SetCursorScreenPos(ImVec2(p0.x, p1.y));
    ImGui::Dummy(ImVec2(row_w, 2.0f));
    ImGui::PopID();
}

}  // namespace

void render_sources_view(AppState& state, const StudioPalette& pal, const StudioFonts& fonts,
                         const SourcesViewCallbacks& cbs) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::BeginChild("##sources_scroll", ImGui::GetContentRegionAvail(), false);
    ImGui::PopStyleVar();

    const float full_w = ImGui::GetContentRegionAvail().x;
    const float content_w = std::min(1260.0f, std::max(640.0f, full_w - 56.0f));
    const float margin_x = std::max(20.0f, (full_w - content_w) * 0.5f);

    ImGui::SetCursorPos(ImVec2(margin_x, 22.0f));
    ImGui::BeginGroup();

    const ImVec2 hdr_start = ImGui::GetCursorScreenPos();
    if (fonts.title) ImGui::PushFont(fonts.title);
    ImGui::TextColored(pal.text_primary, "%s", tr(state.lang, Str::SourcesPageTitle));
    if (fonts.title) ImGui::PopFont();

    const uint32_t total_online_count =
        count_visible_legacy_sources(state.sources, state.ullc_cameras) + uint32_t(state.ullc_cameras.size());
    char subtitle[160];
    std::snprintf(subtitle, sizeof(subtitle), tr(state.lang, Str::SourcesPageSubtitleFmt),
                  total_online_count,
                  state.config.mode == LVM_MODE_DIRECT_RECEIVER
                      ? tr(state.lang, Str::OptModeDirect)
                      : tr(state.lang, Str::OptModeDemux),
                  unsigned(state.ullc_bound_port ? state.ullc_bound_port : state.telemetry.bound_video_port));
    ImGui::TextColored(pal.text_muted, "%s", subtitle);

    const char* qr_lbl = tr(state.lang, Str::BtnQrConnect);
    const char* ip_lbl = tr(state.lang, Str::BtnByIpPort);
    const float qr_w = ImGui::CalcTextSize(qr_lbl).x + 26.0f;
    const float ip_w = ImGui::CalcTextSize(ip_lbl).x + 24.0f;
    const float ref_w = 34.0f;
    const float right_total = ref_w + 8.0f + ip_w + 8.0f + qr_w;
    ImGui::SetCursorScreenPos(ImVec2(hdr_start.x + content_w - right_total, hdr_start.y + 8.0f));

    {
        const ImVec2 rp = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##src_refresh", ImVec2(ref_w, 32.0f))) {
            if (cbs.on_refresh_scan) cbs.on_refresh_scan();
        }
        const bool hov = ImGui::IsItemHovered();
        if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(rp, ImVec2(rp.x + ref_w, rp.y + 32.0f),
                          to_u32(hov ? pal.btn_secondary_hover : pal.btn_secondary_bg), 8.5f);
        dl->AddRect(rp, ImVec2(rp.x + ref_w, rp.y + 32.0f), to_u32(pal.border), 8.5f);
        draw_icon_refresh(dl, ImVec2(rp.x + ref_w * 0.5f, rp.y + 16.0f), 14.0f,
                          to_u32(pal.text_primary));
    }
    ImGui::SameLine(0.0f, 8.0f);
    if (studio_secondary_button("##src_manual_btn", ip_lbl, pal, 32.0f, ip_w)) {
        state.edit_video_port = int(state.telemetry.bound_video_port ? state.telemetry.bound_video_port
                                                                     : state.config.video_port);
        state.show_manual_modal = true;
    }
    ImGui::SameLine(0.0f, 8.0f);
    if (studio_primary_button("##src_qr_btn", qr_lbl, pal, 32.0f, qr_w)) {
        state.show_qr_modal = true;
    }

    ImGui::SetCursorScreenPos(ImVec2(hdr_start.x, hdr_start.y + 66.0f));

    // ---- Two-Column Layout (Left: Available Sources 62%, Right: Connect to Monitor 38%) ----
    const float col_gap = 18.0f;
    const float left_w = std::floor((content_w - col_gap) * 0.62f);
    const float right_w = content_w - col_gap - left_w;
    const ImVec2 cols_top = ImGui::GetCursorScreenPos();

    // LEFT COLUMN
    ImGui::BeginGroup();
    if (fonts.small) ImGui::PushFont(fonts.small);
    ImGui::TextColored(pal.text_secondary, "%s", tr(state.lang, Str::ColNetworkSources));
    if (fonts.small) ImGui::PopFont();
    ImGui::Dummy(ImVec2(0.0f, 4.0f));

    if (begin_studio_card("##sources_list_card", ImVec2(left_w, 0.0f), pal, 16.0f, 14.0f, true)) {
        char proto_lbl[64];
        std::snprintf(proto_lbl, sizeof(proto_lbl), "LanVid LVSP v1 · UDP :%u",
                      unsigned(state.telemetry.bound_video_port));
        studio_badge(proto_lbl, pal.accent_blue_bg, pal.accent_blue_text, fonts);

        uint32_t vcam_on_cnt = 0;
        for (const auto& gt : state.grid_tiles) {
            if (gt.vcam_enabled) ++vcam_on_cnt;
        }
        if (vcam_on_cnt > 0) {
            ImGui::SameLine(0.0f, 6.0f);
            char vcam_sum[48];
            std::snprintf(vcam_sum, sizeof(vcam_sum), "VCAM: %u / %u",
                          unsigned(vcam_on_cnt), unsigned(kMaxGridSlots));
            studio_badge(vcam_sum, pal.accent_green_bg, pal.accent_green_text, fonts);
        }

        if (!state.ullc_active) {
            ImGui::SameLine();
            if (studio_secondary_button("##src_card_idr", tr(state.lang, Str::BtnRequestIdr), pal, 24.0f)) {
                if (cbs.on_request_idr) cbs.on_request_idr();
            }
        }

        ImGui::Dummy(ImVec2(0.0f, 8.0f));

        std::vector<const LvmSourceInfo*> online_list;
        std::vector<const LvmSourceInfo*> offline_list;
        for (const auto& s : state.sources) {
            if (is_shadowed_by_ullc_camera(s, state.ullc_cameras)) continue;
            if (s.online) online_list.push_back(&s);
            else offline_list.push_back(&s);
        }

        if (state.ullc_cameras.empty() && online_list.empty() && offline_list.empty()) {
            ImGui::Dummy(ImVec2(0.0f, 18.0f));
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + left_w - 40.0f);
            ImGui::TextColored(pal.text_muted, "%s", tr(state.lang, Str::EmptySourcesHint));
            ImGui::PopTextWrapPos();
            ImGui::Dummy(ImVec2(0.0f, 22.0f));
        } else {
            if (!state.ullc_cameras.empty()) {
                if (fonts.small) ImGui::PushFont(fonts.small);
                ImGui::TextColored(pal.text_muted, "%s", tr(state.lang, Str::GroupActiveStreams));
                if (fonts.small) ImGui::PopFont();
                ImGui::Dummy(ImVec2(0.0f, 4.0f));
                int uidx = 0;
                for (const auto& ucam : state.ullc_cameras) {
                    draw_ullc_camera_row(ucam, uidx++, state, pal, fonts, cbs);
                }
            }
            if (!online_list.empty()) {
                if (state.ullc_cameras.empty()) {
                    if (fonts.small) ImGui::PushFont(fonts.small);
                    ImGui::TextColored(pal.text_muted, "%s", tr(state.lang, Str::GroupActiveStreams));
                    if (fonts.small) ImGui::PopFont();
                    ImGui::Dummy(ImVec2(0.0f, 4.0f));
                }
                int idx = 0;
                for (const LvmSourceInfo* sp : online_list) {
                    draw_source_row(*sp, idx++, state, pal, fonts, cbs);
                }
            }
            if (!offline_list.empty()) {
                ImGui::Dummy(ImVec2(0.0f, 10.0f));
                if (fonts.small) ImGui::PushFont(fonts.small);
                ImGui::TextColored(pal.text_muted, "%s", tr(state.lang, Str::GroupOfflineSources));
                if (fonts.small) ImGui::PopFont();
                ImGui::Dummy(ImVec2(0.0f, 4.0f));
                int idx = 100;
                for (const LvmSourceInfo* sp : offline_list) {
                    draw_source_row(*sp, idx++, state, pal, fonts, cbs);
                }
            }
        }
    }
    end_studio_card();
    ImGui::EndGroup();

    // RIGHT COLUMN (Connect to Monitor card + Pin Sender IP)
    ImGui::SetCursorScreenPos(ImVec2(cols_top.x + left_w + col_gap, cols_top.y));
    ImGui::BeginGroup();
    if (fonts.small) ImGui::PushFont(fonts.small);
    ImGui::TextColored(pal.text_secondary, "%s", tr(state.lang, Str::ColConnectToMonitor));
    if (fonts.small) ImGui::PopFont();
    ImGui::Dummy(ImVec2(0.0f, 4.0f));

    if (begin_studio_card("##connect_monitor_card", ImVec2(right_w, 0.0f), pal, 18.0f, 14.0f, true)) {
        const float inner_w = ImGui::GetContentRegionAvail().x;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 hp = ImGui::GetCursorScreenPos();
        dl->AddRectFilled(hp, ImVec2(hp.x + 34.0f, hp.y + 34.0f), to_u32(pal.accent_amber_bg), 9.0f);
        draw_icon_monitor(dl, ImVec2(hp.x + 17.0f, hp.y + 17.0f), 15.0f, to_u32(pal.accent_amber));
        dl->AddText(ImVec2(hp.x + 46.0f, hp.y + 1.0f), to_u32(pal.text_primary),
                    state.config.device_name[0] ? state.config.device_name : "LanVid Monitor");
        if (fonts.small) ImGui::PushFont(fonts.small);
        char ep[96];
        std::snprintf(ep, sizeof(ep), "UDP :%u · Tally :%u",
                      unsigned(state.telemetry.bound_video_port),
                      unsigned(state.telemetry.bound_tally_port));
        dl->AddCircleFilled(ImVec2(hp.x + 50.0f, hp.y + 25.0f), 3.2f, to_u32(pal.accent_green), 10);
        dl->AddText(ImVec2(hp.x + 58.0f, hp.y + 18.5f), to_u32(pal.text_muted), ep);
        if (fonts.small) ImGui::PopFont();
        ImGui::Dummy(ImVec2(inner_w, 42.0f));

        const float qr_px = 152.0f;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (inner_w - qr_px) * 0.5f));
        draw_qr_box(state.qr_uri, qr_px);
        ImGui::Dummy(ImVec2(0.0f, 6.0f));

        if (fonts.small) ImGui::PushFont(fonts.small);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + inner_w);
        ImGui::TextColored(pal.text_muted, "%s", tr(state.lang, Str::ConnectQrHint));
        ImGui::PopTextWrapPos();
        if (fonts.small) ImGui::PopFont();

        ImGui::Dummy(ImVec2(0.0f, 8.0f));
        if (studio_secondary_button("##copy_addr_btn", tr(state.lang, Str::ConnectCopyAddress),
                                    pal, 30.0f, inner_w)) {
            if (cbs.on_copy_address) cbs.on_copy_address();
        }

        ImGui::Dummy(ImVec2(0.0f, 14.0f));
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0.0f, 10.0f));

        if (fonts.small) ImGui::PushFont(fonts.small);
        ImGui::TextColored(pal.text_muted, "%s", tr(state.lang, Str::ConnectDiscoveryServices));
        if (fonts.small) ImGui::PopFont();
        ImGui::Dummy(ImVec2(0.0f, 4.0f));

        studio_badge("UDP :5023",
                     state.config.enable_discovery ? pal.accent_green_bg : pal.bg_pill_track,
                     state.config.enable_discovery ? pal.accent_green_text : pal.text_muted, fonts);
        ImGui::SameLine(0.0f, 6.0f);
        studio_badge("UDP :5099",
                     state.config.enable_discovery ? pal.accent_green_bg : pal.bg_pill_track,
                     state.config.enable_discovery ? pal.accent_green_text : pal.text_muted, fonts);
        ImGui::SameLine(0.0f, 6.0f);
        studio_badge("mDNS _lanvid._udp",
                     state.config.enable_mdns ? pal.accent_blue_bg : pal.bg_pill_track,
                     state.config.enable_mdns ? pal.accent_blue_text : pal.text_muted, fonts);

        ImGui::Dummy(ImVec2(0.0f, 14.0f));
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0.0f, 10.0f));

        ImGui::TextColored(pal.text_primary, "%s", tr(state.lang, Str::ConnectPinTitle));
        if (fonts.small) ImGui::PushFont(fonts.small);
        ImGui::TextColored(pal.text_muted, "%s", tr(state.lang, Str::ConnectPinSubtitle));
        if (fonts.small) ImGui::PopFont();
        ImGui::Dummy(ImVec2(0.0f, 6.0f));

        ImGui::SetNextItemWidth(std::max(120.0f, inner_w - 170.0f));
        ImGui::InputTextWithHint("##pin_ip_in", tr(state.lang, Str::ConnectPinPlaceholder),
                                 state.pin_ip_buf, sizeof(state.pin_ip_buf));
        ImGui::SameLine(0.0f, 6.0f);
        if (studio_secondary_button("##pin_apply", tr(state.lang, Str::BtnApply), pal, 28.0f, 84.0f)) {
            if (cbs.on_pin_ip) cbs.on_pin_ip(state.pin_ip_buf);
        }
        ImGui::SameLine(0.0f, 6.0f);
        if (studio_secondary_button("##pin_clear", tr(state.lang, Str::BtnReset), pal, 28.0f, 70.0f)) {
            state.pin_ip_buf[0] = '\0';
            if (cbs.on_pin_ip) cbs.on_pin_ip("");
        }
    }
    end_studio_card();
    ImGui::EndGroup();

    ImGui::Dummy(ImVec2(0.0f, 24.0f));
    ImGui::EndGroup();

    if (state.show_manual_modal) {
        ImGui::OpenPopup("##modal_manual_connect");
        state.show_manual_modal = false;
    }
    ImGui::SetNextWindowSize(ImVec2(420.0f, 0.0f), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20.0f, 18.0f));
    if (ImGui::BeginPopupModal("##modal_manual_connect", nullptr,
                               ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize)) {
        if (fonts.medium) ImGui::PushFont(fonts.medium);
        ImGui::TextColored(pal.text_primary, "%s", tr(state.lang, Str::ModalManualTitle));
        if (fonts.medium) ImGui::PopFont();
        if (fonts.small) ImGui::PushFont(fonts.small);
        ImGui::TextWrapped("%s", tr(state.lang, Str::ModalManualDesc));
        if (fonts.small) ImGui::PopFont();
        ImGui::Dummy(ImVec2(0.0f, 10.0f));

        static int s_mode = 0;
        if (ImGui::IsWindowAppearing()) s_mode = state.config.mode;
        ImGui::TextColored(pal.text_secondary, "%s", tr(state.lang, Str::ModalManualMode));
        const char* modes[2] = {tr(state.lang, Str::OptModeDemux), tr(state.lang, Str::OptModeDirect)};
        if (studio_segmented("##mod_mode", modes, 2, &s_mode, pal, 30.0f)) {
            state.edit_video_port = (s_mode == LVM_MODE_DIRECT_RECEIVER) ? 5000 : 5006;
        }
        ImGui::Dummy(ImVec2(0.0f, 6.0f));

        ImGui::TextColored(pal.text_secondary, "%s", tr(state.lang, Str::ModalManualPort));
        ImGui::SetNextItemWidth(110.0f);
        ImGui::InputInt("##mod_port", &state.edit_video_port, 0, 0);
        state.edit_video_port = std::clamp(state.edit_video_port, 1024, 65535);
        ImGui::Dummy(ImVec2(0.0f, 6.0f));

        ImGui::TextColored(pal.text_secondary, "%s", tr(state.lang, Str::ModalManualPinIp));
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##mod_pin", "198.51.100.10", state.pin_ip_buf, sizeof(state.pin_ip_buf));
        ImGui::Dummy(ImVec2(0.0f, 14.0f));

        if (studio_primary_button("##mod_ok", tr(state.lang, Str::BtnApply), pal, 32.0f, 120.0f)) {
            if (cbs.on_apply_manual_connect) {
                cbs.on_apply_manual_connect(LvmMode(s_mode), uint16_t(state.edit_video_port),
                                            state.pin_ip_buf);
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine(0.0f, 8.0f);
        if (studio_secondary_button("##mod_cancel", tr(state.lang, Str::BtnCancel), pal, 32.0f, 100.0f)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();

    if (state.show_qr_modal) {
        ImGui::OpenPopup("##modal_qr_pair");
        state.show_qr_modal = false;
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24.0f, 20.0f));
    if (ImGui::BeginPopupModal("##modal_qr_pair", nullptr,
                               ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_AlwaysAutoResize)) {
        if (fonts.medium) ImGui::PushFont(fonts.medium);
        ImGui::TextColored(pal.text_primary, "%s", tr(state.lang, Str::ModalQrTitle));
        if (fonts.medium) ImGui::PopFont();
        ImGui::Dummy(ImVec2(0.0f, 10.0f));
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 30.0f);
        draw_qr_box(state.qr_uri, 220.0f);
        ImGui::Dummy(ImVec2(0.0f, 8.0f));
        if (fonts.small) ImGui::PushFont(fonts.small);
        ImGui::TextColored(pal.text_muted, "%s", state.qr_uri.c_str());
        if (fonts.small) ImGui::PopFont();
        ImGui::Dummy(ImVec2(0.0f, 12.0f));
        if (studio_primary_button("##qr_copy", tr(state.lang, Str::ConnectCopyAddress), pal, 30.0f, 150.0f)) {
            if (cbs.on_copy_address) cbs.on_copy_address();
        }
        ImGui::SameLine(0.0f, 8.0f);
        if (studio_secondary_button("##qr_close", tr(state.lang, Str::BtnCancel), pal, 30.0f, 100.0f)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();

    ImGui::EndChild();
}

}  // namespace lvm::ui
