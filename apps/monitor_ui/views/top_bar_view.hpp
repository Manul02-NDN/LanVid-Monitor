#pragma once

#include <functional>

#include "app/app_state.hpp"
#include "theme/studio_theme.hpp"

namespace lvm::ui {

struct TopBarCallbacks {
    std::function<void(ActiveTab)> on_tab_changed;
    std::function<void(float)> on_scale_changed;
    std::function<void()> on_toggle_fullscreen;
    std::function<void()> on_toggle_theme;
    std::function<void(UiLang)> on_lang_changed;
    std::function<void()> on_hud_pin_changed;
    std::function<void()> on_save_config;
    std::function<void()> on_save_snapshot;
    std::function<void()> on_open_snapshot_dir;
    std::function<void()> on_pick_snapshot_dir;
    std::function<void()> on_open_camera_preset;
    std::function<void()> on_save_camera_preset_as;
    std::function<void()> on_export_diagnostics;
};

void render_top_bar(AppState& state, const StudioPalette& pal, const StudioFonts& fonts,
                    const TopBarCallbacks& cbs);

}  // namespace lvm::ui
