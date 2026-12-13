#pragma once

#include <functional>
#include <string>

#include "app/app_state.hpp"
#include "theme/studio_theme.hpp"

namespace lvm::ui {

struct SourcesViewCallbacks {
    std::function<void(const std::string&)> on_select_source;
    std::function<void(const std::string&)> on_select_ullc_camera;
    std::function<void(const std::string&)> on_stop_ullc_camera;
    std::function<void(const std::string&, int)> on_assign_camera_slot;
    std::function<void(const std::string&, bool)> on_set_camera_vcam;
    std::function<void()> on_clear_selection;
    std::function<void(const std::string&)> on_pin_ip;
    std::function<void()> on_request_idr;
    std::function<void()> on_refresh_scan;
    std::function<void()> on_copy_address;
    std::function<void(LvmMode, uint16_t, const std::string&)> on_apply_manual_connect;
    std::function<void()> on_switch_to_monitor_tab;
};

void render_sources_view(AppState& state, const StudioPalette& pal, const StudioFonts& fonts,
                         const SourcesViewCallbacks& cbs);

}  // namespace lvm::ui
