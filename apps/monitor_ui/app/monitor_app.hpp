#pragma once
// MonitorApp: top-level native UI controller binding lvm::Monitor (+ 9-stream ULLC v12.2 D3D11
// Zero-Copy shared texture ring + 9 per-stream DirectShow Virtual Cameras on Windows) to SDL3 + Dear ImGui views.

#include <SDL3/SDL.h>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "app/app_state.hpp"
#include "app/vcam_exporter.hpp"
#include "app/video_texture.hpp"
#include "common/lv_chronosync_shm.h"
#include "common/lv_tally_arb_shm.h"
#include "lanvid_monitor/monitor_engine.hpp"
#include "theme/studio_theme.hpp"
#include <lanvid/lanvid_types.h>

#if defined(LVM_HAS_COLOR_MATCH)
#include <ullc/color_match_solver.hpp>
#endif

#if defined(_WIN32)
struct ID3D11Device;
struct ID3D11DeviceContext;
#if defined(LVM_HAS_ULLC_D3D11)
namespace ullc {
class UllcD3d11ReceiverEngine;
}
#endif
#endif

namespace lvm::ui {

struct AppLaunchOptions {
    UiThemeMode initial_theme = UiThemeMode::Dark;
    UiLang initial_lang = UiLang::Uk;
    ActiveTab initial_tab = ActiveTab::Monitor;
    bool disable_config_io = false;
    bool allow_ephemeral_port = false;
    uint16_t override_video_port = 0;
    bool disable_audio = false;
    bool initial_fullscreen = false;
    uint16_t ullc_stream_id = 0;  // >0 pins CLI stream_id; 0 = Gate M5.2 auto mDNS/LVSP discovery
    uint16_t ullc_port = 0;       // 0 = auto 51220..51235 firewall pool
    bool ullc_audit_hash = false;
};

class MonitorApp {
public:
    MonitorApp();
    ~MonitorApp();

    bool init(SDL_Window* window, SDL_Renderer* renderer, const AppLaunchOptions& opts);
#if defined(_WIN32)
    void set_d3d11_context(ID3D11Device* dev, ID3D11DeviceContext* ctx, uint64_t adapter_luid,
                           bool allow_tearing = false) {
        if (d3d_dev_ != dev) {
            video_tex_.destroy();
            for (auto& gt : grid_tex_) gt.destroy();
        }
        d3d_dev_ = dev;
        d3d_ctx_ = ctx;
        d3d_adapter_luid_ = adapter_luid;
        d3d_allow_tearing_ = allow_tearing;
        state_.ullc_allow_tearing = allow_tearing;
        vcam_mgr_.set_d3d11_context(dev, ctx);
    }
#endif
    void shutdown();

    void handle_sdl_event(const SDL_Event& ev, uint64_t now_ms);
    void tick_and_render(uint64_t now_ms);

    void set_tab(ActiveTab tab) { state_.tab = tab; }
    void set_theme(UiThemeMode mode);
    void set_lang(UiLang lang);
    void set_fullscreen(bool fs);
    void set_view_mode(MonitorViewMode mode, uint64_t now_ms);
    void toggle_grid_solo(uint64_t now_ms);
    void open_grid_tile_solo(int tile_idx, uint64_t now_ms);
    void select_ullc_camera(const std::string& cam_uuid, uint64_t now_ms);
    void select_lvsp_source_in_pool(const std::string& source_id, uint64_t now_ms);
    void stop_ullc_camera_by_uuid(const std::string& cam_uuid, uint64_t now_ms);
    void assign_camera_to_slot(const std::string& cam_key, int target_slot, uint64_t now_ms);
    void toggle_slot_vcam(int slot_idx, uint64_t now_ms);
    void set_camera_vcam(const std::string& cam_key, bool enabled, uint64_t now_ms);
    int find_slot_for_camera_key(const std::string& cam_key) const noexcept;

    void set_ullc_stream_profile(int target_fps, int target_kbps, uint64_t now_ms);
    void send_ullc_camera_ctrl(const RemoteCameraCtrlAction& act, uint64_t now_ms);

    // Studio Auto Camera Match controls
    void set_color_match_mode(int mode, uint64_t now_ms);
    void set_color_master_stream(uint16_t stream_id, uint64_t now_ms);
    void set_color_allow_physical(bool allow, uint64_t now_ms);
    void trigger_color_oneshot(uint64_t now_ms);
    void reset_all_color_match(uint64_t now_ms);
    void update_slot_color_trim(int slot_idx, const UiStreamColorTrim& trim, uint64_t now_ms);
    void reset_slot_color_match(int slot_idx, uint64_t now_ms);

    uint16_t bound_video_port() const noexcept { return state_.telemetry.bound_video_port; }
    lvm::Monitor& monitor() noexcept { return monitor_; }
    AppState& state() noexcept { return state_; }
    const VideoTexture& video_texture() const noexcept { return video_tex_; }
    const VideoTexture& active_display_video_texture() const noexcept;
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    ullc::UllcD3d11ReceiverEngine* ullc_engine() const noexcept { return ullc_engine_.get(); }
    ullc::UllcD3d11ReceiverEngine* active_display_ullc_engine() const noexcept;
#endif

private:
    void refresh_backend_state(uint64_t now_ms);
    void restart_with_config(const LvmConfig& next, uint64_t now_ms);
    void save_snapshot(uint64_t now_ms);
    void save_ui_prefs() const;
    void load_ui_prefs();
    std::string ui_prefs_path() const;
    void render_toast(uint64_t now_ms, const StudioPalette& pal);
    void sync_lvsp_grid_slots();
    void tick_color_match_coordinator(uint64_t now_ms);
    void apply_lvsp_color_match_cpu(uint16_t stream_id, bool is_pgm, size_t slot_idx, LvmFrameView& fv);

    void start_async_lifecycle_worker();
    void stop_async_lifecycle_worker();
    void enqueue_async_task(std::function<void()> task);
    void drain_async_completions(uint64_t now_ms);
    void publish_chronosync_mode_to_shm();
    void set_chronosync_mode(int mode, uint64_t now_ms);
    void set_pipeline_profile(int profile, uint64_t now_ms);
    void set_gimbal_tripod_no_eis(bool enabled, uint64_t now_ms);
    void set_image_profile(int profile, uint64_t now_ms);
    void export_diagnostics_file(uint64_t now_ms);
    void collect_studio_diagnostics_bundle(uint64_t now_ms);
    void pick_snapshot_folder(uint64_t now_ms);
    void open_snapshot_folder(uint64_t now_ms);
    void open_camera_preset_dialog(uint64_t now_ms);
    void save_camera_preset_as_dialog(uint64_t now_ms);
    bool load_camera_preset_from_path(const std::string& utf8_path, uint64_t now_ms);
    void update_window_title() const;
    void* native_window_hwnd() const noexcept;

#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    void start_ullc_for_camera(const DiscoveredUllcCamera& cam);
    void stop_current_ullc(bool allow_lvsp_stop);
    void sync_grid_receivers();
    void sync_monitor_tally_states();
    void stop_grid_tile(int idx, bool allow_lvsp_stop);
    void stop_all_grid_tiles(bool allow_lvsp_stop);
    void run_lvsp_discovery_worker();
#endif

    struct GridSlotRuntime {
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
        std::unique_ptr<ullc::UllcD3d11ReceiverEngine> engine;
        bool tile_preview_mode = false;
        bool async_starting = false;
        uint64_t async_start_gen = 0;
#endif
        bool is_ullc = false;
        bool active_lvsp = false;
        std::string key;
        std::string uuid;
        std::string lvsp_source_id;
        std::string name;
        std::string ip;
        std::string os;
        std::string codec;
        uint16_t lvsp_port = 5029;
        uint16_t stream_id = 0;
        uint64_t fps_prev_seq = 0;
        uint64_t fps_prev_ms = 0;
        double measured_fps = 0.0;
        uint32_t missed_disc_scans = 0;
    };

    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
#if defined(_WIN32)
    ID3D11Device* d3d_dev_ = nullptr;
    ID3D11DeviceContext* d3d_ctx_ = nullptr;
    uint64_t d3d_adapter_luid_ = 0;
    bool d3d_allow_tearing_ = false;
#if defined(LVM_HAS_ULLC_D3D11)
    struct PendingStopReq {
        std::string ip;
        uint16_t lvsp_port = 5029;
        uint16_t stream_id = 0;
    };
    struct PendingCamCtrlReq {
        std::string ip;
        uint16_t lvsp_port = 5029;
        uint16_t stream_id = 0;
        RemoteCameraCtrlAction act{};
        uint32_t seq = 0;
    };
    struct PendingColorCtrlReq {
        std::string ip;
        uint16_t lvsp_port = 5029;
        uint16_t stream_id = 0;
        bool query_only = false;
        LV_UllcCameraColorCtrlCmd cmd{};
    };
    struct GridSlotCoord {
        uint16_t stream_id = 0;
        uint16_t bound_port = 0;
        bool is_primary = false;
        uint64_t rx_packets = 0;
        std::string cam_ip;
        uint16_t cam_lvsp_port = 5029;
        bool has_epoch_update = false;
        uint8_t epoch_id = 0;
        uint8_t thermal_level = 0;
        uint8_t battery_pct = 255;
        bool battery_charging = false;
        uint64_t tx_frames = 0;
        uint32_t hal_p50_us = 0;
        uint16_t ctrl_port = 0;
        bool lvsp_connected = false;
    };
    std::array<GridSlotCoord, kMaxGridSlots> grid_coord_{};
    std::unique_ptr<ullc::UllcD3d11ReceiverEngine> ullc_engine_;
    bool cli_pinned_ullc_ = false;
    bool ullc_audit_hash_ = false;
    uint16_t ullc_stream_id_ = 0;
    uint16_t ullc_port_ = 0;
    std::string active_cam_ip_;
    uint16_t active_cam_lvsp_port_ = 5029;
    std::string active_cam_name_;
    uint64_t ullc_fps_prev_seq_ = 0;
    uint64_t ullc_fps_prev_bytes_ = 0;
    uint64_t ullc_fps_prev_ms_ = 0;
    double ullc_measured_fps_ = 0.0;
    double ullc_measured_mbps_ = 0.0;

    std::mutex ullc_coord_mu_;
    std::atomic<bool> stop_lvsp_worker_{false};
    std::atomic<bool> force_discover_{true};
    std::thread lvsp_worker_thread_;
    std::vector<DiscoveredUllcCamera> worker_discovered_;
    std::vector<PendingStopReq> pending_stops_;
    std::vector<PendingCamCtrlReq> pending_cam_ctrls_;
    std::vector<PendingColorCtrlReq> pending_color_ctrls_;
    uint32_t cam_ctrl_seq_ = 0;
    uint16_t coord_stream_id_ = 0;
    uint16_t coord_bound_port_ = 0;
    bool coord_is_primary_ = false;
    uint64_t coord_rx_packets_ = 0;
    std::string coord_cam_ip_;
    uint16_t coord_cam_lvsp_port_ = 5029;
    uint8_t worker_epoch_id_ = 0;
    uint8_t worker_thermal_level_ = 0;
    uint8_t worker_battery_pct_ = 255;
    bool worker_battery_charging_ = false;
    uint64_t worker_tx_frames_ = 0;
    uint32_t worker_hal_p50_us_ = 0;
    uint16_t worker_ctrl_port_ = 0;
    bool worker_has_epoch_update_ = false;
    uint64_t coord_profile_rev_ = 1;
    int coord_target_fps_ = 0;
    int coord_target_kbps_ = 0;
    uint16_t coord_audio_port_ = 5006;
    std::string coord_pinned_ip_;
#endif
#endif

    std::array<GridSlotRuntime, kMaxGridSlots> grid_slots_{};
    std::array<VideoTexture, kMaxGridSlots> grid_tex_{};
    std::array<uint64_t, kMaxGridSlots> grid_last_refresh_ms_{};
    bool low_spec_multiviewer_ = false;
    std::array<bool, kMaxGridSlots> persisted_vcam_enabled_{};
    std::vector<std::string> manually_stopped_keys_;
    uint32_t prev_vcam_live_mask_ = 0;

    VCamExportManager vcam_mgr_;
    lvm::Monitor monitor_;
    VideoTexture video_tex_;
    AppState state_;
    StudioFonts fonts_;
    bool theme_dirty_ = true;
    bool disable_config_io_ = false;

    // ARCH-02B: Cross-process Tally Arbitration, ChronoSync Playout Horizon & Async Lifecycle Worker
    LvTallyArbHandle tally_arb_{};
    bool tally_arb_open_ = false;
    uint64_t tally_arb_epoch_ = 1;
    LvChronoSyncHandle chronosync_{};
    bool chronosync_open_ = false;

    std::mutex async_mu_;
    std::condition_variable async_cv_;
    std::deque<std::function<void()>> async_tasks_;
    bool async_stop_ = false;
    std::thread async_worker_thread_;

    struct CompletedMonitorRestart {
        bool ok = false;
        LvmConfig applied_cfg{};
        uint64_t req_ms = 0;
    };
    std::mutex completed_mu_;
    std::vector<CompletedMonitorRestart> completed_restarts_;
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    struct CompletedUllcStart {
        int slot_idx = -1;  // -1 = standalone ullc_engine_, 0..8 = grid_slots_[slot_idx]
        uint64_t gen = 0;
        bool ok = false;
        bool tile_preview_mode = false;
        DiscoveredUllcCamera cam{};
        std::unique_ptr<ullc::UllcD3d11ReceiverEngine> engine;
    };
    std::vector<CompletedUllcStart> completed_ullc_starts_;
    uint64_t ullc_async_gen_ = 0;
#endif

#if defined(LVM_HAS_COLOR_MATCH)
    ullc::UllcSharedColorMatchRegistry color_match_reg_;
    ullc::StudioAutoMatchSolver color_solver_;
    uint64_t last_color_solver_ms_ = 0;
    std::array<uint64_t, kMaxGridSlots> lvsp_color_frame_ctr_{};
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    std::array<uint64_t, kMaxGridSlots> last_phys_query_ms_{};
#endif
    std::vector<uint8_t> lvsp_grade_scratch_;
#endif
};

}  // namespace lvm::ui
