#pragma once

#include <functional>
#include <string>

#include "app/app_state.hpp"
#include "theme/studio_theme.hpp"

namespace lvm::ui {

struct TelemetryViewCallbacks {
    std::function<void()> on_request_idr;
    std::function<void()> on_reset_counters;
    std::function<void(float)> on_volume_changed;
    std::function<void(bool)> on_mute_changed;
    std::function<void(const std::string&)> on_audio_device_changed;
    std::function<void(uint32_t, bool)> on_playout_changed;
    std::function<void(LvmConcealmentMode)> on_concealment_changed;
    std::function<void(const LvmConfig&)> on_restart_with_config;
    std::function<void()> on_save_config;
    std::function<void(int)> on_chronosync_mode_changed;
    std::function<void(int)> on_pipeline_profile_changed;
    std::function<void(bool)> on_gimbal_tripod_changed;
    std::function<void(int)> on_image_profile_changed;
    std::function<void(bool)> on_diag_toggle;
    std::function<void()> on_diag_export;
    std::function<void()> on_collect_studio_bundle;
    std::function<void()> on_pick_snapshot_dir;
    std::function<void()> on_open_snapshot_dir;
};

void render_telemetry_view(AppState& state, const StudioPalette& pal, const StudioFonts& fonts,
                           const TelemetryViewCallbacks& cbs);

}  // namespace lvm::ui
