#pragma once
// Shared UI state, telemetry ring buffer, 9-slot 3x3 Multiview state, Virtual Camera state,
// and user interface preferences for LanVid Monitor UI.

#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <vector>

#include "lanvid_monitor/monitor_types.h"

namespace lvm::ui {

inline constexpr size_t kMaxGridSlots = 9u;

enum class ActiveTab {
    Monitor = 0,
    Sources = 1,
    Telemetry = 2
};

enum class UiLang {
    Uk = 0,
    En = 1
};

enum class UiThemeMode {
    Dark = 0,
    Light = 1
};

struct TelemetrySample {
    float bitrate_mbps = 0.0f;
    float latency_ms = 0.0f;
    float loss_pct = 0.0f;
    float fps = 0.0f;
    bool glitch = false;
};

class TelemetryHistory {
public:
    static constexpr size_t kCapacity = 240;  // 60 seconds @ 4 Hz

    void push(const TelemetrySample& s) {
        if (samples_.size() >= kCapacity) samples_.pop_front();
        samples_.push_back(s);
        if (s.glitch) {
            ++glitch_count_;
            had_glitch_ = true;
        }
    }

    void reset() {
        samples_.clear();
        glitch_count_ = 0;
        had_glitch_ = false;
    }

    const std::deque<TelemetrySample>& samples() const noexcept { return samples_; }
    uint64_t glitch_count() const noexcept { return glitch_count_; }
    bool had_glitch() const noexcept { return had_glitch_; }

private:
    std::deque<TelemetrySample> samples_;
    uint64_t glitch_count_ = 0;
    bool had_glitch_ = false;
};

struct DiscoveredUllcCamera {
    std::string uuid;
    std::string name;
    std::string ip;
    uint16_t lvsp_port = 5029;
    uint16_t stream_id = 0;
    bool supports_ullc = true;
    uint8_t tally_state = 0;  // 0=READY, 1=PVW, 2=ON AIR
    std::string os;           // "ios", "android", ... ("" = older camera without the TXT `os` key)
};

// A ULLC camera also streams its microphone over LVSP :5006, which registers a video-less (0x0) legacy
// source with the same IP. That shadow entry must not be listed or counted as a second camera.
inline bool is_shadowed_by_ullc_camera(const LvmSourceInfo& s, const std::vector<DiscoveredUllcCamera>& cams) {
    if (s.width > 0) return false;
    for (const auto& c : cams) {
        if (!c.ip.empty() && c.ip == s.sender_ip) return true;
    }
    return false;
}

inline uint32_t count_visible_legacy_sources(const std::vector<LvmSourceInfo>& sources,
                                             const std::vector<DiscoveredUllcCamera>& cams) {
    uint32_t n = 0;
    for (const auto& s : sources) {
        if (s.online && !is_shadowed_by_ullc_camera(s, cams)) ++n;
    }
    return n;
}

// Stable identity key for persistent slot pinning (1..9) across both ULLC and classic LVSP cameras.
inline std::string make_lvsp_camera_key(const LvmSourceInfo& s) {
    if (s.sender_ip[0] != '\0') return std::string("lvsp:") + s.sender_ip;
    return std::string("lvsp:") + s.source_id;
}

enum class MonitorViewMode {
    Solo    = 0,
    Grid2x2 = 1,
    Grid3x3 = 2,
};

inline constexpr bool is_grid_view_mode(MonitorViewMode m) noexcept {
    return m == MonitorViewMode::Grid2x2 || m == MonitorViewMode::Grid3x3;
}

struct GridTileState {
    bool assigned = false;
    bool is_ullc = true;          // true = ULLC-HE Zero-Copy, false = standard LVSP v1 stream
    std::string key;              // persistent camera key (UUID or "lvsp:<ip>")
    std::string uuid;
    std::string lvsp_source_id;   // "slot:0..15" when !is_ullc
    std::string name;
    std::string ip;
    std::string os;
    std::string codec;
    uint16_t stream_id = 0;
    uint16_t bound_udp_port = 0;
    bool is_primary = false;
    bool has_frame = false;
    int width = 0;
    int height = 0;
    float fps = 0.0f;
    float bitrate_mbps = 0.0f;
    float qdel_p99_ms = 0.0f;
    uint8_t tally_state = 0;      // 0=STANDBY, 1=PVW, 2=ON AIR (PGM)
    uint8_t thermal_level = 0;    // 0..4 (3=SEVERE, 4=CRITICAL)
    uint8_t battery_pct = 255;    // 0..100, 255=unknown
    bool battery_charging = false;
    float audio_peak_dbfs = -120.0f;
    float audio_rms_dbfs = -120.0f;
    uint8_t wifi_rate_scale_pct = 100;
    uint8_t wifi_link_grade = 0;  // 0=Clean, 1=FEC Active, 2=Adaptive Trim
    bool firewall_blocked = false;

    // Per-stream Virtual Camera state (LanVid Cam 1..9)
    bool vcam_enabled = false;
    uint32_t vcam_readers = 0;    // >0 when OBS / Zoom / Teams / Chrome is actively capturing
    std::string vcam_device_name;

    // Studio Auto Camera Match live per-tile telemetry
    bool is_color_master = false;
    bool color_matched = false;
    float delta_e_ok = 0.0f;
    float raw_delta_e_ok = 0.0f;
    int applied_ev_x100 = 0;
    int applied_wb_kelvin = 0;
    uint8_t phys_caps_mask = 0;
    uint8_t phys_limit_flags = 0;
};

struct UiStreamColorTrim {
    float roi_rect[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    float strength = 1.0f;
    float ev_trim = 0.0f;
    float temp_trim = 0.0f;
    float tint_trim = 0.0f;
    float contrast_trim = 0.0f;
    float saturation_trim = 0.0f;
    bool virtual_only = false;
    bool preview_split = false;
    bool bypass = false;
};

struct RemoteCameraCtrlAction {
    int lens = -1;          // -1=unchanged, 0=Wide(1x), 1=UltraWide(0.5x), 2=Tele(5x), 3=Front
    int zoom_x100 = 0;      // 0=unchanged, 50..600 (100 = 1.0x)
    int af_mode = 0;        // 0=unchanged, 1=Auto AF, 2=AF Lock, 3=Manual
    int ae_lock = -1;       // -1=unchanged, 0=Auto AE, 1=AE Lock
    int focus_permil = 500; // 0..1000
    int ev_x10 = -32768;    // -30..+30 (-3.0..+3.0 EV); -32768=unchanged
    bool reset_auto = false;
};

struct AppState {
    ActiveTab tab = ActiveTab::Monitor;
    UiLang lang = UiLang::Uk;
    UiThemeMode theme = UiThemeMode::Dark;

    float ui_scale = 1.0f;  // 0.75 .. 1.50 (matches - 100% + topbar pill)
    bool fullscreen = false;
    bool hud_pinned = false;
    bool auto_save_config = true;

    // Director 3x3 (up to 9 cameras) / 2x2 Multiview <-> Solo mode
    MonitorViewMode view_mode = MonitorViewMode::Solo;
    MonitorViewMode preferred_grid_mode = MonitorViewMode::Grid3x3;
    int solo_tile_index = 0;
    std::array<GridTileState, kMaxGridSlots> grid_tiles{};
    std::array<std::string, kMaxGridSlots> pinned_slot_keys{};
    bool vcam_driver_available = false;

    // ULLC auto-discovery, Shared Zero-Copy / Primary status, Tally, Health & Auto-Diagnostics
    std::vector<DiscoveredUllcCamera> ullc_cameras;
    std::string selected_ullc_uuid;
    uint16_t active_ullc_stream_id = 0;
    uint16_t ullc_bound_port = 0;
    bool ullc_active = false;
    bool ullc_is_primary = false;
    bool ullc_allow_tearing = false;
    uint8_t ullc_tally_state = 0;  // 0=READY, 1=PVW, 2=ON AIR
    uint8_t ullc_thermal_level = 0;
    uint8_t ullc_battery_pct = 255;
    bool ullc_battery_charging = false;
    float ullc_audio_peak_dbfs = -120.0f;
    float ullc_audio_rms_dbfs = -120.0f;
    float ullc_qdel_p99_ms = 0.0f;
    float ullc_bitrate_mbps = 0.0f;
    int ullc_target_fps = 0;       // 0=Auto (Camera), 24, 25, 30, 50, 60
    int ullc_target_kbps = 0;      // 0=Auto Tally (40/15M), or 6000..65000 kbps
    uint8_t ullc_wifi_scale_pct = 100;
    uint8_t ullc_wifi_link_grade = 0;  // 0=Clean, 1=FEC Active, 2=Adaptive Trim
    int cam_ctrl_lens = 0;         // UI mirror: 0=1x, 1=0.5x, 2=5x, 3=Front
    float cam_ctrl_zoom = 1.0f;    // UI mirror: 0.5x .. 6.0x
    int cam_ctrl_ev_x10 = 0;       // UI mirror: -20 .. +20
    bool cam_ctrl_af_locked = false;
    bool cam_ctrl_ae_locked = false;
    bool ullc_firewall_blocked = false;
    bool diag_igpu_with_dgpu = false;
    bool diag_qwave_stopped = false;
    uint64_t ullc_cam_tx_frames = 0;

    // ARCH-02B/02CD/03: ChronoSync Playout Horizon, Pipeline Profile, EIS toggle, Image Profile & Flight Recorder
    int chronosync_mode = 0;       // 0 = LV_CHRONOSYNC_MODE_GENLOCK, 1 = LV_CHRONOSYNC_MODE_ULTRA_LOW_SOLO
    float chronosync_horizon_ms = 0.0f;
    int pipeline_profile = 0;      // 0 = Stage ULL (<= 20 ms), 1 = Broadcast HQ (<= 100 ms, FP16)
    bool gimbal_tripod_no_eis = false;  // Gimbal / Tripod (no EIS crop)
    uint32_t effective_video_delay_us = 0u;
    int image_profile = 0;         // 0 = Clean Picture / Low-Light (Auto 3DNR), 1 = Studio / Max Sharpness, 2 = Hardware HEVC
    bool flight_diag_enabled = true;
    uint64_t flight_diag_events = 0;
    std::string flight_diag_last_export;
    std::string studio_bundle_last_export;

    // Studio Auto Camera Match UI state (synchronized across SHM with OBS Studio)
    int color_match_mode = 0;            // 0=Off, 1=OneShotLock, 2=ContinuousLive, 3=NeutralAuto
    uint16_t color_master_stream_id = 0;
    bool color_allow_physical = true;
    bool color_lock_oneshot = true;
    uint8_t color_oneshot_stage = 0;     // 0=Idle, 1=SettlingPhysical, 2=Locked
    bool color_ref_hold = false;
    bool color_is_leader = false;
    int color_inspect_slot = 0;
    bool roi_drag_mode = false;
    bool roi_dragging = false;
    int roi_drag_slot = -1;
    float roi_drag_x0 = 0.0f;
    float roi_drag_y0 = 0.0f;
    std::array<UiStreamColorTrim, kMaxGridSlots> slot_color_trims{};

    // Live cached snapshots refreshed at 4..10 Hz
    LvmRuntimeInfo runtime_info{};
    LvmTelemetry telemetry{};
    LvmConfig config{};
    std::vector<LvmSourceInfo> sources;
    std::vector<LvmNetInterface> nics;
    std::vector<LvmAudioDevice> audio_devices;
    std::vector<LvmLanPeer> scanned_peers;
    std::string qr_uri;
    std::string snapshot_dir;
    std::string active_preset_name;

    TelemetryHistory history;
    uint64_t last_sample_ms = 0;
    uint64_t last_sources_ms = 0;
    uint64_t last_mouse_move_ms = 0;
    uint64_t last_signal_lost_ms = 0;
    uint64_t prev_concealed_frames = 0;
    uint64_t base_packets_total = 0;
    uint64_t base_fec_recovered = 0;
    uint64_t base_frames_concealed = 0;
    uint64_t base_frames_delivered = 0;

    // Interactive forms / popovers
    bool show_manual_modal = false;
    bool show_qr_modal = false;
    bool show_source_popover = false;
    bool settings_net_open = true;
    bool settings_sync_open = true;
    float pending_telemetry_scroll_y = -1.0f;

    char pin_ip_buf[64] = "";
    int edit_video_port = 5006;
    int edit_tally_port = 5022;

    // Toast notification
    std::string toast_text;
    uint64_t toast_until_ms = 0;
    bool toast_is_error = false;

    void show_toast(const std::string& msg, uint64_t now_ms, bool is_error = false,
                    uint64_t duration_ms = 2600) {
        toast_text = msg;
        toast_until_ms = now_ms + duration_ms;
        toast_is_error = is_error;
    }
};

// Prefers human-readable source name, falling back to slot label (e.g. "CAM 1") when
// the source name is empty or just repeats the raw IP address.
inline const char* format_source_display_name(const LvmSourceInfo& s) noexcept {
    const bool name_is_ip =
        (s.source_name[0] != '\0' && s.sender_ip[0] != '\0' && std::string_view(s.source_name) == s.sender_ip);
    if (s.source_name[0] != '\0' && !name_is_ip) return s.source_name;
    if (s.label[0] != '\0') return s.label;
    if (s.source_name[0] != '\0') return s.source_name;
    if (s.sender_ip[0] != '\0') return s.sender_ip;
    return s.source_id;
}

}  // namespace lvm::ui
