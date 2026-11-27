#include "theme/studio_widgets.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_map>

#include "theme/i18n.hpp"

namespace lvm::ui {

namespace {

float dbfs_to_norm(float dbfs) noexcept {
    // Map -60..0 dBFS -> 0..1 with slight visual curve for lively studio metering
    const float clamped = std::clamp(dbfs, -60.0f, 0.0f);
    return (clamped + 60.0f) / 60.0f;
}

float gain_to_db(float vol) noexcept {
    if (vol <= 0.001f) return -60.0f;
    return 20.0f * std::log10(vol);
}

}  // namespace

bool begin_studio_card(const char* id, ImVec2 size, const StudioPalette& pal,
                       float padding, float rounding, bool auto_resize_y) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, pal.bg_card);
    ImGui::PushStyleColor(ImGuiCol_Border, pal.border);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, rounding);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(padding, padding));
    ImGuiChildFlags cflags = ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding;
    if (auto_resize_y) cflags |= ImGuiChildFlags_AutoResizeY;
    return ImGui::BeginChild(id, size, cflags, ImGuiWindowFlags_NoScrollbar);
}

void end_studio_card() {
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

bool studio_toggle(const char* id, bool* value, const StudioPalette& pal) {
    if (!value) return false;
    const float h = 21.0f;
    const float w = 38.0f;
    const float r = h * 0.5f;

    ImGui::PushID(id);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton("##tog", ImVec2(w, h));
    if (clicked) *value = !(*value);
    const bool hovered = ImGui::IsItemHovered();
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

    // Smooth per-ID knob animation
    static std::unordered_map<ImGuiID, float> s_anim;
    const ImGuiID gid = ImGui::GetItemID();
    float& t = s_anim[gid];
    const float target = *value ? 1.0f : 0.0f;
    const float dt = std::min(ImGui::GetIO().DeltaTime, 0.05f);
    t += (target - t) * std::min(1.0f, dt * 18.0f);
    if (std::fabs(t - target) < 0.005f) t = target;

    ImVec4 bg_v(
        pal.toggle_off_bg.x + (pal.accent_blue.x - pal.toggle_off_bg.x) * t,
        pal.toggle_off_bg.y + (pal.accent_blue.y - pal.toggle_off_bg.y) * t,
        pal.toggle_off_bg.z + (pal.accent_blue.z - pal.toggle_off_bg.z) * t,
        1.0f);
    if (hovered) {
        bg_v.x = std::min(1.0f, bg_v.x + 0.04f);
        bg_v.y = std::min(1.0f, bg_v.y + 0.04f);
        bg_v.z = std::min(1.0f, bg_v.z + 0.04f);
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(pos, ImVec2(pos.x + w, pos.y + h), to_u32(bg_v), r);
    const float knob_r = r - 2.4f;
    const float kx = pos.x + r + t * (w - h);
    dl->AddCircleFilled(ImVec2(kx, pos.y + r), knob_r, to_u32(pal.toggle_knob), 20);
    ImGui::PopID();
    return clicked;
}

bool studio_segmented(const char* id, const char* const* labels, int count, int* current,
                      const StudioPalette& pal, float height) {
    if (!labels || count <= 0 || !current) return false;
    bool changed = false;
    ImGui::PushID(id);

    const float pad_x = 12.0f;
    const float inner_pad = 3.0f;
    float total_w = inner_pad * 2.0f;
    std::vector<float> widths(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) {
        widths[size_t(i)] = ImGui::CalcTextSize(labels[i]).x + pad_x * 2.0f;
        total_w += widths[size_t(i)];
    }

    const ImVec2 start = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(start, ImVec2(start.x + total_w, start.y + height), to_u32(pal.bg_pill_track), 9.0f);
    dl->AddRect(start, ImVec2(start.x + total_w, start.y + height), to_u32(pal.border), 9.0f);

    float x = start.x + inner_pad;
    for (int i = 0; i < count; ++i) {
        const float sw = widths[size_t(i)];
        const ImVec2 p0(x, start.y + inner_pad);
        const ImVec2 p1(x + sw, start.y + height - inner_pad);
        ImGui::SetCursorScreenPos(p0);
        ImGui::PushID(i);
        const bool clicked = ImGui::InvisibleButton("##seg", ImVec2(sw, height - inner_pad * 2.0f));
        const bool hovered = ImGui::IsItemHovered();
        if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (clicked && *current != i) {
            *current = i;
            changed = true;
        }
        const bool active = (*current == i);
        if (active) {
            dl->AddRectFilled(p0, p1, to_u32(pal.bg_pill_active), 6.5f);
            if (!pal.is_dark) {
                dl->AddRect(p0, p1, to_u32(pal.border), 6.5f);
            }
        } else if (hovered) {
            dl->AddRectFilled(p0, p1, with_alpha(pal.bg_pill_active, 0.45f), 6.5f);
        }
        const ImVec2 ts = ImGui::CalcTextSize(labels[i]);
        const ImVec2 tpos(p0.x + (sw - ts.x) * 0.5f, p0.y + (height - inner_pad * 2.0f - ts.y) * 0.5f);
        dl->AddText(tpos, to_u32(active ? pal.text_primary : pal.text_secondary), labels[i]);
        ImGui::PopID();
        x += sw;
    }

    ImGui::SetCursorScreenPos(ImVec2(start.x, start.y));
    ImGui::Dummy(ImVec2(total_w, height));
    ImGui::PopID();
    return changed;
}

void studio_badge(const char* text, const ImVec4& bg_col, const ImVec4& text_col,
                  const StudioFonts& fonts, const ImVec4* border_col) {
    if (!text || !*text) return;
    if (fonts.small) ImGui::PushFont(fonts.small);
    const ImVec2 ts = ImGui::CalcTextSize(text);
    const float px = 7.5f;
    const float py = 2.5f;
    const ImVec2 sz(ts.x + px * 2.0f, ts.y + py * 2.0f);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + sz.x, p0.y + sz.y);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, p1, to_u32(bg_col), 6.0f);
    if (border_col) dl->AddRect(p0, p1, to_u32(*border_col), 6.0f);
    dl->AddText(ImVec2(p0.x + px, p0.y + py), to_u32(text_col), text);
    ImGui::Dummy(sz);
    if (fonts.small) ImGui::PopFont();
}

bool studio_preset_chip(const char* id, const char* label, bool selected,
                        const StudioPalette& pal, const StudioFonts& fonts) {
    ImGui::PushID(id);
    if (fonts.small) ImGui::PushFont(fonts.small);
    const ImVec2 ts = ImGui::CalcTextSize(label);
    const float px = 11.0f;
    const float h = 28.0f;
    const ImVec2 sz(ts.x + px * 2.0f, h);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + sz.x, p0.y + sz.y);
    const bool clicked = ImGui::InvisibleButton("##chip", sz);
    const bool hovered = ImGui::IsItemHovered();
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec4 bg = selected ? pal.accent_blue_bg : (hovered ? pal.btn_secondary_hover : pal.btn_secondary_bg);
    const ImVec4 br = selected ? pal.accent_blue : pal.border;
    const ImVec4 tc = selected ? pal.accent_blue_text : pal.text_primary;
    dl->AddRectFilled(p0, p1, to_u32(bg), 8.0f);
    dl->AddRect(p0, p1, to_u32(br), 8.0f);
    dl->AddText(ImVec2(p0.x + px, p0.y + (h - ts.y) * 0.5f), to_u32(tc), label);

    if (fonts.small) ImGui::PopFont();
    ImGui::PopID();
    return clicked;
}

bool studio_primary_button(const char* id, const char* label, const StudioPalette& pal,
                           float height, float min_width) {
    ImGui::PushID(id);
    const ImVec2 ts = ImGui::CalcTextSize(label);
    const float w = std::max(min_width, ts.x + 24.0f);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + w, p0.y + height);
    const bool clicked = ImGui::InvisibleButton("##pbtn", ImVec2(w, height));
    const bool hovered = ImGui::IsItemHovered();
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, p1, to_u32(hovered ? pal.btn_primary_hover : pal.btn_primary_bg), 9.0f);
    dl->AddText(ImVec2(p0.x + (w - ts.x) * 0.5f, p0.y + (height - ts.y) * 0.5f),
                to_u32(pal.btn_primary_text), label);
    ImGui::PopID();
    return clicked;
}

bool studio_secondary_button(const char* id, const char* label, const StudioPalette& pal,
                             float height, float min_width, bool active) {
    ImGui::PushID(id);
    const ImVec2 ts = ImGui::CalcTextSize(label);
    const float w = std::max(min_width, ts.x + 22.0f);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + w, p0.y + height);
    const bool clicked = ImGui::InvisibleButton("##sbtn", ImVec2(w, height));
    const bool hovered = ImGui::IsItemHovered();
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec4 bg = active ? pal.accent_blue_bg : (hovered ? pal.btn_secondary_hover : pal.btn_secondary_bg);
    const ImVec4 br = active ? pal.accent_blue : pal.border;
    const ImVec4 tc = active ? pal.accent_blue_text : pal.text_primary;
    dl->AddRectFilled(p0, p1, to_u32(bg), 8.5f);
    dl->AddRect(p0, p1, to_u32(br), 8.5f);
    dl->AddText(ImVec2(p0.x + (w - ts.x) * 0.5f, p0.y + (height - ts.y) * 0.5f), to_u32(tc), label);
    ImGui::PopID();
    return clicked;
}

bool studio_slider_float(const char* id, float* value, float min_v, float max_v,
                         const StudioPalette& pal, float width) {
    if (!value || max_v <= min_v) return false;
    ImGui::PushID(id);
    const float h = 22.0f;
    const float track_h = 4.0f;
    const float thumb_r = 7.0f;
    const ImVec2 p0 = ImGui::GetCursorScreenPos();

    ImGui::InvisibleButton("##sl", ImVec2(width, h));
    const bool active = ImGui::IsItemActive();
    const bool hovered = ImGui::IsItemHovered();
    if (hovered || active) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

    bool changed = false;
    if (active) {
        const float mx = ImGui::GetIO().MousePos.x;
        const float t = std::clamp((mx - (p0.x + thumb_r)) / std::max(1.0f, width - 2.0f * thumb_r),
                                   0.0f, 1.0f);
        const float nv = min_v + t * (max_v - min_v);
        if (std::fabs(nv - *value) > 1e-4f) {
            *value = nv;
            changed = true;
        }
    }

    const float t = std::clamp((*value - min_v) / (max_v - min_v), 0.0f, 1.0f);
    const float cy = p0.y + h * 0.5f;
    const float tx0 = p0.x + thumb_r;
    const float tx1 = p0.x + width - thumb_r;
    const float kx = tx0 + t * (tx1 - tx0);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(tx0, cy - track_h * 0.5f), ImVec2(tx1, cy + track_h * 0.5f),
                      to_u32(pal.toggle_off_bg), track_h * 0.5f);
    dl->AddRectFilled(ImVec2(tx0, cy - track_h * 0.5f), ImVec2(kx, cy + track_h * 0.5f),
                      to_u32(pal.accent_blue), track_h * 0.5f);
    dl->AddCircleFilled(ImVec2(kx, cy), thumb_r, to_u32(pal.toggle_knob), 20);
    if (!pal.is_dark) {
        dl->AddCircle(ImVec2(kx, cy), thumb_r, to_u32(pal.border), 20, 1.0f);
    }

    ImGui::PopID();
    return changed;
}

bool studio_slider_int(const char* id, int* value, int min_v, int max_v,
                       const StudioPalette& pal, float width) {
    if (!value) return false;
    float fv = float(*value);
    if (studio_slider_float(id, &fv, float(min_v), float(max_v), pal, width)) {
        const int nv = int(std::lround(fv));
        if (nv != *value) {
            *value = std::clamp(nv, min_v, max_v);
            return true;
        }
    }
    return false;
}

void studio_kpi_card(const char* id, float width, float height, const char* title,
                     const char* right_badge, const char* big_value, const char* unit,
                     const char* subtitle, float bar_progress_01, const ImVec4& bar_color,
                     const StudioPalette& pal, const StudioFonts& fonts, bool badge_is_pill,
                     bool* out_badge_clicked, bool badge_active) {
    ImGui::PushID(id);
    if (out_badge_clicked) *out_badge_clicked = false;
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + width, p0.y + height);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    dl->AddRectFilled(p0, p1, to_u32(pal.bg_card), 14.0f);
    dl->AddRect(p0, p1, to_u32(pal.border), 14.0f);

    const float pad = 16.0f;
    // Top row: muted title + optional right badge (clickable when out_badge_clicked != nullptr)
    if (fonts.small) ImGui::PushFont(fonts.small);
    dl->AddText(ImVec2(p0.x + pad, p0.y + 14.0f), to_u32(pal.text_secondary), title);
    if (right_badge && *right_badge) {
        const ImVec2 bsz = ImGui::CalcTextSize(right_badge);
        if (badge_is_pill) {
            const ImVec2 bp0(p1.x - pad - bsz.x - 14.0f, p0.y + 10.0f);
            const ImVec2 bp1(p1.x - pad, p0.y + 10.0f + bsz.y + 7.0f);
            bool hov = false;
            if (out_badge_clicked) {
                ImGui::SetCursorScreenPos(bp0);
                if (ImGui::InvisibleButton("##kpi_pill", ImVec2(bp1.x - bp0.x, bp1.y - bp0.y))) {
                    *out_badge_clicked = true;
                }
                hov = ImGui::IsItemHovered();
                if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            }
            const ImVec4 bg = badge_active
                                  ? pal.accent_blue_bg
                                  : (hov ? pal.btn_secondary_hover : pal.bg_pill_track);
            const ImVec4 br = badge_active ? pal.accent_blue : pal.border;
            const ImVec4 tc = badge_active ? pal.accent_blue_text : pal.text_primary;
            dl->AddRectFilled(bp0, bp1, to_u32(bg), 6.5f);
            dl->AddRect(bp0, bp1, to_u32(br), 6.5f);
            dl->AddText(ImVec2(bp0.x + 7.0f, bp0.y + 3.5f), to_u32(tc), right_badge);
        } else {
            dl->AddText(ImVec2(p1.x - pad - bsz.x, p0.y + 14.0f), to_u32(pal.text_muted), right_badge);
        }
    }
    if (fonts.small) ImGui::PopFont();

    // Middle row: big KPI numeral + muted unit
    float val_x = p0.x + pad;
    const float val_y = p0.y + 38.0f;
    if (fonts.kpi) ImGui::PushFont(fonts.kpi);
    const ImVec2 vsz = ImGui::CalcTextSize(big_value);
    dl->AddText(ImVec2(val_x, val_y), to_u32(pal.text_primary), big_value);
    if (fonts.kpi) ImGui::PopFont();

    if (unit && *unit) {
        if (fonts.regular) ImGui::PushFont(fonts.regular);
        const ImVec2 usz = ImGui::CalcTextSize(unit);
        dl->AddText(ImVec2(val_x + vsz.x + 5.0f, val_y + vsz.y - usz.y - 3.0f),
                    to_u32(pal.text_secondary), unit);
        if (fonts.regular) ImGui::PopFont();
    }

    // Subtitle
    if (subtitle && *subtitle) {
        if (fonts.small) ImGui::PushFont(fonts.small);
        dl->AddText(ImVec2(p0.x + pad, p1.y - 31.0f), to_u32(pal.text_muted), subtitle);
        if (fonts.small) ImGui::PopFont();
    }

    // Bottom hairline progress bar (exact match to screenshots 3 & 4)
    const float bar_y = p1.y - 12.0f;
    const float bar_w = std::max(10.0f, width - pad * 2.0f);
    dl->AddRectFilled(ImVec2(p0.x + pad, bar_y), ImVec2(p0.x + pad + bar_w, bar_y + 3.0f),
                      to_u32(pal.border_subtle), 1.5f);
    const float fill_w = bar_w * std::clamp(bar_progress_01, 0.04f, 1.0f);
    dl->AddRectFilled(ImVec2(p0.x + pad, bar_y), ImVec2(p0.x + pad + fill_w, bar_y + 3.0f),
                      to_u32(bar_color), 1.5f);

    ImGui::SetCursorScreenPos(p0);
    ImGui::Dummy(ImVec2(width, height));
    ImGui::PopID();
}

void studio_telemetry_chart_card(const char* id, float width, float height,
                                 const TelemetryHistory& history, const LvmTelemetry& tel,
                                 UiLang lang, const StudioPalette& pal, const StudioFonts& fonts) {
    ImGui::PushID(id);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + width, p0.y + height);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    dl->AddRectFilled(p0, p1, to_u32(pal.bg_card), 14.0f);
    dl->AddRect(p0, p1, to_u32(pal.border), 14.0f);

    const float pad = 16.0f;
    // Header row: title left + legend right
    if (fonts.small) ImGui::PushFont(fonts.small);
    dl->AddText(ImVec2(p0.x + pad, p0.y + 13.0f), to_u32(pal.text_secondary),
                tr(lang, Str::ChartTitle));

    struct LegItem {
        const char* label;
        ImVec4 col;
    };
    const LegItem leg[3] = {
        {tr(lang, Str::LegendTraffic), pal.accent_blue},
        {tr(lang, Str::LegendLatency), pal.accent_purple},
        {tr(lang, Str::LegendLoss), pal.accent_red},
    };
    float lx = p1.x - pad;
    for (int i = 2; i >= 0; --i) {
        const ImVec2 ts = ImGui::CalcTextSize(leg[i].label);
        lx -= ts.x;
        dl->AddText(ImVec2(lx, p0.y + 13.0f), to_u32(pal.text_muted), leg[i].label);
        lx -= 11.0f;
        dl->AddCircleFilled(ImVec2(lx + 3.0f, p0.y + 13.0f + ts.y * 0.5f), 3.2f, to_u32(leg[i].col), 10);
        lx -= 14.0f;
    }
    if (fonts.small) ImGui::PopFont();

    // Inset dark chart area
    const ImVec2 cp0(p0.x + pad, p0.y + 36.0f);
    const ImVec2 cp1(p1.x - pad, p1.y - 46.0f);
    const float cw = std::max(20.0f, cp1.x - cp0.x);
    const float ch = std::max(20.0f, cp1.y - cp0.y);

    dl->AddRectFilled(cp0, cp1, to_u32(pal.bg_inset), 10.0f);
    dl->AddRect(cp0, cp1, to_u32(pal.border_subtle), 10.0f);

    // Subtle horizontal gridlines
    for (int g = 1; g <= 3; ++g) {
        const float gy = cp0.y + ch * (float(g) / 4.0f);
        dl->AddLine(ImVec2(cp0.x + 1.0f, gy), ImVec2(cp1.x - 1.0f, gy), to_u32(pal.chart_grid), 1.0f);
    }

    // Dynamic auto-scaling Y bounds
    const auto& samples = history.samples();
    float max_mbps = 25.0f;
    float max_ms = 25.0f;
    for (const auto& s : samples) {
        max_mbps = std::max(max_mbps, s.bitrate_mbps * 1.25f);
        max_ms = std::max(max_ms, s.latency_ms * 1.35f);
    }

    char scale_lbl[96];
    std::snprintf(scale_lbl, sizeof(scale_lbl), "0 .. %.0f %s · %.0f %s",
                  max_mbps, tr(lang, Str::UnitMbps), max_ms, tr(lang, Str::UnitMs));
    if (fonts.small) ImGui::PushFont(fonts.small);
    dl->AddText(ImVec2(cp0.x + 10.0f, cp0.y + 7.0f), with_alpha(pal.text_muted, 0.7f), scale_lbl);
    if (fonts.small) ImGui::PopFont();

    if (samples.size() >= 2) {
        const size_t n = samples.size();
        const float step_x = cw / float(TelemetryHistory::kCapacity - 1);
        const float x_offset = cp1.x - float(n - 1) * step_x;

        std::vector<ImVec2> pts_mbps;
        std::vector<ImVec2> pts_lat;
        pts_mbps.reserve(n);
        pts_lat.reserve(n);

        for (size_t i = 0; i < n; ++i) {
            const float x = x_offset + float(i) * step_x;
            const float ym = cp1.y - 6.0f - std::clamp(samples[i].bitrate_mbps / max_mbps, 0.0f, 1.0f) * (ch - 20.0f);
            const float yl = cp1.y - 6.0f - std::clamp(samples[i].latency_ms / max_ms, 0.0f, 1.0f) * (ch - 20.0f);
            pts_mbps.emplace_back(x, ym);
            pts_lat.emplace_back(x, yl);
        }

        // Translucent area fill under bitrate curve
        const ImU32 col_top = to_u32(pal.chart_fill_top);
        const ImU32 col_bot = to_u32(pal.chart_fill_bot);
        for (size_t i = 0; i + 1 < n; ++i) {
            dl->AddQuadFilled(pts_mbps[i], pts_mbps[i + 1],
                              ImVec2(pts_mbps[i + 1].x, cp1.y - 1.0f),
                              ImVec2(pts_mbps[i].x, cp1.y - 1.0f), col_top);
            (void)col_bot;
        }
        dl->AddPolyline(pts_mbps.data(), int(n), to_u32(pal.accent_blue), ImDrawFlags_None, 1.75f);
        dl->AddPolyline(pts_lat.data(), int(n), to_u32(pal.accent_purple), ImDrawFlags_None, 1.5f);

        // Red vertical markers for glitches / drops
        for (size_t i = 0; i < n; ++i) {
            if (samples[i].glitch || samples[i].loss_pct > 0.5f) {
                const float x = pts_mbps[i].x;
                dl->AddLine(ImVec2(x, cp0.y + 4.0f), ImVec2(x, cp1.y - 2.0f),
                            with_alpha(pal.accent_red, 0.75f), 1.5f);
            }
        }
    }

    // Bottom status chip strip (identical to bottom of screenshot 3 & 4)
    if (fonts.small) ImGui::PushFont(fonts.small);
    char c_buf[64], c_drop[64], c_glitch[64], c_dec[96];
    const double eff_buf = (tel.effective_playout_ms > 0.01) ? tel.effective_playout_ms
                                                             : double(tel.playout_delay_ms);
    std::snprintf(c_buf, sizeof(c_buf), "%s: %.0f %s (%s)", tr(lang, Str::ChipBufferDelay),
                  eff_buf, tr(lang, Str::UnitMs),
                  tel.playout_fixed_mode ? tr(lang, Str::BadgeFixed) : tr(lang, Str::BadgeAuto));
    std::snprintf(c_drop, sizeof(c_drop), "%s: %llu", tr(lang, Str::ChipConcealed),
                  static_cast<unsigned long long>(tel.frames_concealed));
    std::snprintf(c_glitch, sizeof(c_glitch), "%s: %s", tr(lang, Str::ChipLastGlitch),
                  history.had_glitch() ? tr(lang, Str::ChipGlitchRecorded) : tr(lang, Str::ChipNoGlitch));
    std::snprintf(c_dec, sizeof(c_dec), "%s: %s", tr(lang, Str::ChipDecoder),
                  tel.codec_backend[0] ? tel.codec_backend : (tel.codec_name[0] ? tel.codec_name : "Auto"));

    const char* chips[5] = {
        c_buf, c_drop, c_glitch,
        lang == UiLang::Uk ? "Захист: XOR FEC + PLI/IDR" : "Protection: XOR FEC + PLI/IDR",
        c_dec,
    };

    float cx = p0.x + pad;
    const float cy = p1.y - 34.0f;
    for (int i = 0; i < 5; ++i) {
        const ImVec2 ts = ImGui::CalcTextSize(chips[i]);
        const float chip_w = ts.x + 16.0f;
        if (cx + chip_w > p1.x - pad) break;
        dl->AddRectFilled(ImVec2(cx, cy), ImVec2(cx + chip_w, cy + 22.0f), to_u32(pal.bg_inset), 6.0f);
        dl->AddRect(ImVec2(cx, cy), ImVec2(cx + chip_w, cy + 22.0f), to_u32(pal.border_subtle), 6.0f);
        dl->AddText(ImVec2(cx + 8.0f, cy + (22.0f - ts.y) * 0.5f), to_u32(pal.text_secondary), chips[i]);
        cx += chip_w + 8.0f;
    }
    if (fonts.small) ImGui::PopFont();

    ImGui::SetCursorScreenPos(p0);
    ImGui::Dummy(ImVec2(width, height));
    ImGui::PopID();
}

bool studio_audio_fader_vertical(const char* id, const char* title, float peak_l_dbfs,
                                 float peak_r_dbfs, float* volume, bool* muted,
                                 const StudioPalette& pal, const StudioFonts& fonts) {
    if (!volume || !muted) return false;
    bool changed = false;
    ImGui::PushID(id);

    const float strip_w = 82.0f;
    const float track_h = 148.0f;
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // Title centered at top
    if (fonts.small) ImGui::PushFont(fonts.small);
    const ImVec2 tsz = ImGui::CalcTextSize(title);
    dl->AddText(ImVec2(p0.x + (strip_w - tsz.x) * 0.5f, p0.y), to_u32(pal.text_primary), title);

    const float top_y = p0.y + 22.0f;
    const float bot_y = top_y + track_h;

    // dB scale ticks on left
    const char* ticks[5] = {"+6", "0", "-12", "-24", "-48"};
    const float tick_pos[5] = {0.0f, 0.25f, 0.50f, 0.72f, 0.94f};
    for (int i = 0; i < 5; ++i) {
        const float ty = top_y + tick_pos[i] * track_h;
        const ImVec2 ksz = ImGui::CalcTextSize(ticks[i]);
        dl->AddText(ImVec2(p0.x + 24.0f - ksz.x, ty - ksz.y * 0.5f), to_u32(pal.text_muted), ticks[i]);
    }
    if (fonts.small) ImGui::PopFont();

    // Dual vertical stereo green VU meters
    const float vu_x = p0.x + 32.0f;
    const float bar_w = 5.0f;
    const float vu_l = dbfs_to_norm(*muted ? -120.0f : peak_l_dbfs);
    const float vu_r = dbfs_to_norm(*muted ? -120.0f : peak_r_dbfs);
    auto draw_vu = [&](float x, float norm) {
        dl->AddRectFilled(ImVec2(x, top_y), ImVec2(x + bar_w, bot_y), to_u32(pal.bg_inset), 2.5f);
        if (norm > 0.01f) {
            const float fy = bot_y - norm * track_h;
            const ImVec4 col = (norm > 0.92f) ? pal.accent_red : pal.accent_green;
            dl->AddRectFilled(ImVec2(x, fy), ImVec2(x + bar_w, bot_y), to_u32(col), 2.5f);
        }
    };
    draw_vu(vu_x, vu_l);
    draw_vu(vu_x + bar_w + 2.5f, vu_r);

    // Vertical fader track + interactive capsule thumb (0.0 .. 1.5)
    const float fx = p0.x + 56.0f;
    dl->AddRectFilled(ImVec2(fx - 2.0f, top_y), ImVec2(fx + 2.0f, bot_y), to_u32(pal.bg_inset), 2.0f);
    // Unity 0 dB hairline mark
    const float y_unity = top_y + (1.0f - 1.0f / 1.5f) * track_h;
    dl->AddLine(ImVec2(fx - 7.0f, y_unity), ImVec2(fx + 7.0f, y_unity), to_u32(pal.border), 1.0f);

    ImGui::SetCursorScreenPos(ImVec2(fx - 14.0f, top_y));
    ImGui::InvisibleButton("##fader", ImVec2(28.0f, track_h));
    if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    }
    if (ImGui::IsItemActive()) {
        const float my = ImGui::GetIO().MousePos.y;
        const float norm = 1.0f - std::clamp((my - top_y) / track_h, 0.0f, 1.0f);
        const float nv = std::clamp(norm * 1.5f, 0.0f, 1.5f);
        if (std::fabs(nv - *volume) > 0.002f) {
            *volume = nv;
            changed = true;
        }
    }
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {
        *volume = 1.0f;
        changed = true;
    }

    const float vnorm = std::clamp(*volume / 1.5f, 0.0f, 1.0f);
    const float ky = bot_y - vnorm * track_h;
    dl->AddRectFilled(ImVec2(fx - 10.0f, ky - 4.5f), ImVec2(fx + 10.0f, ky + 4.5f),
                      to_u32(pal.toggle_knob), 4.5f);
    if (!pal.is_dark) {
        dl->AddRect(ImVec2(fx - 10.0f, ky - 4.5f), ImVec2(fx + 10.0f, ky + 4.5f),
                    to_u32(pal.border), 4.5f);
    }

    // Numeric dB readout + square M mute button
    if (fonts.small) ImGui::PushFont(fonts.small);
    char db_txt[16];
    if (*muted || *volume <= 0.001f) std::snprintf(db_txt, sizeof(db_txt), "-inf");
    else std::snprintf(db_txt, sizeof(db_txt), "%+.1f", gain_to_db(*volume));
    const ImVec2 dsz = ImGui::CalcTextSize(db_txt);
    dl->AddText(ImVec2(p0.x + (strip_w - dsz.x) * 0.5f, bot_y + 8.0f), to_u32(pal.text_secondary), db_txt);

    const float mb = 22.0f;
    const ImVec2 mp0(p0.x + (strip_w - mb) * 0.5f, bot_y + 28.0f);
    ImGui::SetCursorScreenPos(mp0);
    if (ImGui::InvisibleButton("##mute", ImVec2(mb, mb))) {
        *muted = !(*muted);
        changed = true;
    }
    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    dl->AddRectFilled(mp0, ImVec2(mp0.x + mb, mp0.y + mb),
                      to_u32(*muted ? pal.accent_red_bg : pal.bg_pill_track), 5.0f);
    dl->AddRect(mp0, ImVec2(mp0.x + mb, mp0.y + mb),
                to_u32(*muted ? pal.accent_red : pal.border), 5.0f);
    const ImVec2 msz = ImGui::CalcTextSize("M");
    dl->AddText(ImVec2(mp0.x + (mb - msz.x) * 0.5f, mp0.y + (mb - msz.y) * 0.5f),
                to_u32(*muted ? pal.accent_red : pal.text_secondary), "M");
    if (fonts.small) ImGui::PopFont();

    ImGui::SetCursorScreenPos(p0);
    ImGui::Dummy(ImVec2(strip_w, track_h + 76.0f));
    ImGui::PopID();
    return changed;
}

void studio_vu_bar_horizontal(float peak_l_dbfs, float peak_r_dbfs, float width, float height,
                              const StudioPalette& pal) {
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float gap = 2.5f;
    const float row_h = std::max(3.0f, (height - gap) * 0.5f);

    auto draw_bar = [&](float y, float dbfs) {
        dl->AddRectFilled(ImVec2(p0.x, y), ImVec2(p0.x + width, y + row_h), to_u32(pal.bg_inset), row_h * 0.5f);
        const float norm = dbfs_to_norm(dbfs);
        if (norm > 0.01f) {
            const ImVec4 col = (norm > 0.92f) ? pal.accent_red : pal.accent_green;
            dl->AddRectFilled(ImVec2(p0.x, y), ImVec2(p0.x + width * norm, y + row_h),
                              to_u32(col), row_h * 0.5f);
        }
    };
    draw_bar(p0.y, peak_l_dbfs);
    draw_bar(p0.y + row_h + gap, peak_r_dbfs);
    ImGui::Dummy(ImVec2(width, height));
}

}  // namespace lvm::ui
