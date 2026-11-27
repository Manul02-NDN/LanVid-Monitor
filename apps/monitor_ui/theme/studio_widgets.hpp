#pragma once
// Custom Studio UI components matching the 4 LanVid reference screenshots:
// Toggle switches, segmented pills, KPI cards, live multi-series telemetry chart,
// stereo audio fader + VU meters, badges, preset chips, and sleek sliders.

#include <imgui.h>

#include "app/app_state.hpp"
#include "theme/studio_theme.hpp"

namespace lvm::ui {

bool begin_studio_card(const char* id, ImVec2 size, const StudioPalette& pal,
                       float padding = 16.0f, float rounding = 14.0f, bool auto_resize_y = false);
void end_studio_card();

bool studio_toggle(const char* id, bool* value, const StudioPalette& pal);

bool studio_segmented(const char* id, const char* const* labels, int count, int* current,
                      const StudioPalette& pal, float height = 30.0f);

void studio_badge(const char* text, const ImVec4& bg_col, const ImVec4& text_col,
                  const StudioFonts& fonts, const ImVec4* border_col = nullptr);

bool studio_preset_chip(const char* id, const char* label, bool selected,
                        const StudioPalette& pal, const StudioFonts& fonts);

bool studio_primary_button(const char* id, const char* label, const StudioPalette& pal,
                           float height = 32.0f, float min_width = 0.0f);

bool studio_secondary_button(const char* id, const char* label, const StudioPalette& pal,
                             float height = 30.0f, float min_width = 0.0f, bool active = false);

bool studio_slider_int(const char* id, int* value, int min_v, int max_v,
                       const StudioPalette& pal, float width);

bool studio_slider_float(const char* id, float* value, float min_v, float max_v,
                         const StudioPalette& pal, float width);

void studio_kpi_card(const char* id, float width, float height, const char* title,
                     const char* right_badge, const char* big_value, const char* unit,
                     const char* subtitle, float bar_progress_01, const ImVec4& bar_color,
                     const StudioPalette& pal, const StudioFonts& fonts,
                     bool badge_is_pill = false, bool* out_badge_clicked = nullptr,
                     bool badge_active = false);

void studio_telemetry_chart_card(const char* id, float width, float height,
                                 const TelemetryHistory& history, const LvmTelemetry& tel,
                                 UiLang lang, const StudioPalette& pal, const StudioFonts& fonts);

// Vertical Master audio strip matching screenshot 3 (dual green VU + white capsule fader + M button)
bool studio_audio_fader_vertical(const char* id, const char* title, float peak_l_dbfs,
                                 float peak_r_dbfs, float* volume, bool* muted,
                                 const StudioPalette& pal, const StudioFonts& fonts);

// Compact horizontal dual green VU meter for the bottom Monitor dock
void studio_vu_bar_horizontal(float peak_l_dbfs, float peak_r_dbfs, float width, float height,
                              const StudioPalette& pal);

}  // namespace lvm::ui
