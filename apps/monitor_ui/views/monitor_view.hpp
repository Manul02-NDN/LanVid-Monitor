#pragma once

#include <array>
#include <functional>
#include <string>

#include "app/app_state.hpp"
#include "app/video_texture.hpp"
#include "theme/studio_theme.hpp"

namespace lvm::ui {

struct MonitorViewCallbacks {
    std::function<void(const std::string&)> on_select_source;
    std::function<void(const std::string&)> on_select_ullc_camera;
    std::function<void(int)> on_open_tile_solo;
    std::function<void(MonitorViewMode)> on_set_view_mode;
    std::function<void(int)> on_toggle_tile_vcam;
    std::function<void()> on_toggle_solo_vcam;
    std::function<void(int, int)> on_set_ullc_profile;
    std::function<void(const RemoteCameraCtrlAction&)> on_camera_ctrl;
    std::function<void(int)> on_set_color_match_mode;
    std::function<void(uint16_t)> on_set_color_master;
    std::function<void(bool)> on_set_color_allow_phys;
    std::function<void()> on_trigger_color_oneshot;
    std::function<void()> on_reset_all_color_match;
    std::function<void(int, const UiStreamColorTrim&)> on_update_slot_color_trim;
    std::function<void(int)> on_reset_slot_color_match;
    std::function<void()> on_refresh_ullc_cameras;
    std::function<void()> on_request_idr;
    std::function<void()> on_save_snapshot;
    std::function<void()> on_toggle_fullscreen;
    std::function<void()> on_open_sources_tab;
    std::function<void()> on_copy_address;
    std::function<void(float)> on_volume_changed;
    std::function<void(bool)> on_mute_changed;
    std::function<void(const std::string&)> on_audio_device_changed;
};

void render_monitor_view(AppState& state, const VideoTexture& video_tex,
                         const std::array<const VideoTexture*, kMaxGridSlots>& grid_textures,
                         uint64_t now_ms, const StudioPalette& pal, const StudioFonts& fonts,
                         const MonitorViewCallbacks& cbs);

}  // namespace lvm::ui
