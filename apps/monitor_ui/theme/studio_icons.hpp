#pragma once
// Crisp resolution-independent vector icons rendered directly onto ImDrawList.

#include <imgui.h>

namespace lvm::ui {

void draw_logo_mark(ImDrawList* dl, ImVec2 center, float radius, ImU32 circle_col, ImU32 wave_col);
void draw_icon_monitor(ImDrawList* dl, ImVec2 center, float size, ImU32 col);
void draw_icon_devices(ImDrawList* dl, ImVec2 center, float size, ImU32 col);
void draw_icon_telemetry(ImDrawList* dl, ImVec2 center, float size, ImU32 col);
void draw_icon_refresh(ImDrawList* dl, ImVec2 center, float size, ImU32 col);
void draw_icon_link(ImDrawList* dl, ImVec2 center, float size, ImU32 col);
void draw_icon_camera(ImDrawList* dl, ImVec2 center, float size, ImU32 col);
void draw_icon_fullscreen(ImDrawList* dl, ImVec2 center, float size, ImU32 col, bool active);
void draw_icon_theme(ImDrawList* dl, ImVec2 center, float size, ImU32 col, bool dark_mode);
void draw_icon_more(ImDrawList* dl, ImVec2 center, float size, ImU32 col);
void draw_icon_shield(ImDrawList* dl, ImVec2 center, float size, ImU32 col);
void draw_icon_clock(ImDrawList* dl, ImVec2 center, float size, ImU32 col);
void draw_icon_qr(ImDrawList* dl, ImVec2 center, float size, ImU32 col);
void draw_icon_speaker(ImDrawList* dl, ImVec2 center, float size, ImU32 col, bool muted);
void draw_icon_chevron(ImDrawList* dl, ImVec2 center, float size, ImU32 col, bool down);

}  // namespace lvm::ui
