#include "app/monitor_app.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <imgui.h>

#include <lanvid/lanvid_sdk.h>
#include <lanvid/fs_utf8.hpp>
#include <lanvid/native_dialogs.hpp>
#if defined(_WIN32)
#include <shellapi.h>
#endif

#include "common/lv_diag_flight_recorder.h"
#include "common/studio_bundle_collector.hpp"
#include "config/config_store.hpp"
#include "theme/i18n.hpp"
#include "views/monitor_view.hpp"
#include "views/sources_view.hpp"
#include "views/telemetry_view.hpp"
#include "views/top_bar_view.hpp"

#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <ullc/d3d11_receiver.hpp>
#include <ullc/shm_coordinator.hpp>
#endif

namespace lvm::ui {

MonitorApp::MonitorApp() = default;
MonitorApp::~MonitorApp() { shutdown(); }

const VideoTexture& MonitorApp::active_display_video_texture() const noexcept {
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    if (ullc_engine_) return video_tex_;
#endif
    if (state_.solo_tile_index >= 0 && size_t(state_.solo_tile_index) < kMaxGridSlots) {
        const auto& sl = grid_slots_[size_t(state_.solo_tile_index)];
        const bool slot_live =
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
            (sl.engine != nullptr) ||
#endif
            sl.active_lvsp;
        if (slot_live && grid_tex_[size_t(state_.solo_tile_index)].has_frame()) {
            return grid_tex_[size_t(state_.solo_tile_index)];
        }
    }
    for (size_t i = 0; i < kMaxGridSlots; ++i) {
        if (grid_tex_[i].has_frame()) return grid_tex_[i];
    }
    return video_tex_;
}

#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
ullc::UllcD3d11ReceiverEngine* MonitorApp::active_display_ullc_engine() const noexcept {
    if (ullc_engine_) return ullc_engine_.get();
    if (state_.solo_tile_index >= 0 && size_t(state_.solo_tile_index) < kMaxGridSlots &&
        grid_slots_[size_t(state_.solo_tile_index)].engine) {
        return grid_slots_[size_t(state_.solo_tile_index)].engine.get();
    }
    for (const auto& gs : grid_slots_) {
        if (gs.engine) return gs.engine.get();
    }
    return nullptr;
}
#endif

namespace {

std::string default_snapshot_dir_utf8() {
    namespace fs = std::filesystem;
    const fs::path dir = lanvid::fs::user_documents_dir("LanVid Monitor/Snapshots");
    std::error_code ec;
    fs::create_directories(dir, ec);
    return lanvid::fs::path_to_utf8(dir);
}

std::string build_snapshot_path(const std::string& custom_dir_utf8) {
    namespace fs = std::filesystem;
    fs::path dir = custom_dir_utf8.empty()
        ? lanvid::fs::utf8_to_path(lanvid::fs::user_documents_dir("LanVid Monitor/Snapshots"))
        : lanvid::fs::utf8_to_path(custom_dir_utf8);
    std::error_code ec;
    fs::create_directories(dir, ec);

    const std::time_t t = std::time(nullptr);
    std::tm tm_val{};
#if defined(_WIN32)
    localtime_s(&tm_val, &t);
#else
    localtime_r(&t, &tm_val);
#endif
    char fname[64];
    std::snprintf(fname, sizeof(fname), "LanVid_%04d-%02d-%02d_%02d-%02d-%02d.ppm",
                  tm_val.tm_year + 1900, tm_val.tm_mon + 1, tm_val.tm_mday,
                  tm_val.tm_hour, tm_val.tm_min, tm_val.tm_sec);
    return lanvid::fs::path_to_utf8(dir / lanvid::fs::utf8_to_path(fname));
}

void reset_imgui_mouse_after_modal() {
    if (ImGui::GetCurrentContext() != nullptr) {
        ImGuiIO& io = ImGui::GetIO();
        io.AddMouseButtonEvent(0, false);
        io.AddMouseButtonEvent(1, false);
        io.AddMouseButtonEvent(2, false);
    }
}

#if defined(_WIN32)
uint64_t qpc_now_ns() noexcept {
    LARGE_INTEGER qpc{}, freq{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&qpc);
    return (freq.QuadPart > 0)
               ? uint64_t((double(qpc.QuadPart) * 1e9) / double(freq.QuadPart))
               : 0ull;
}
#endif

uint64_t monotonic_now_ns() noexcept {
#if defined(_WIN32)
    return qpc_now_ns();
#else
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
}

const char* view_mode_to_pref_str(MonitorViewMode m) noexcept {
    switch (m) {
        case MonitorViewMode::Grid2x2: return "grid2x2";
        case MonitorViewMode::Grid3x3: return "grid3x3";
        case MonitorViewMode::Solo:
        default:                       return "solo";
    }
}

MonitorViewMode parse_view_mode_pref(const std::string& v) noexcept {
    if (v == "grid3x3" || v == "3x3" || v == "quad") return MonitorViewMode::Grid3x3;
    if (v == "grid2x2" || v == "2x2") return MonitorViewMode::Grid2x2;
    return MonitorViewMode::Solo;
}

}  // namespace

std::string MonitorApp::ui_prefs_path() const {
    namespace fs = std::filesystem;
    const fs::path dir = lanvid::fs::user_appdata_dir("LanVid/LanVidMonitor");
    return lanvid::fs::path_to_utf8(dir / "ui_prefs.txt");
}

void MonitorApp::save_ui_prefs() const {
    if (disable_config_io_) return;
    namespace fs = std::filesystem;
    const std::string p_utf8 = ui_prefs_path();
    const fs::path p = lanvid::fs::utf8_to_path(p_utf8);
    std::error_code ec;
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    std::ofstream out = lanvid::fs::open_ofstream_utf8(p_utf8, std::ios::trunc);
    if (!out.is_open()) return;
    out << "lang=" << (state_.lang == UiLang::En ? "en" : "uk") << "\n";
    out << "theme=" << (state_.theme == UiThemeMode::Light ? "light" : "dark") << "\n";
    out << "scale=" << state_.ui_scale << "\n";
    out << "hud_pinned=" << (state_.hud_pinned ? 1 : 0) << "\n";
    out << "view_mode=" << view_mode_to_pref_str(state_.view_mode) << "\n";
    out << "preferred_grid_mode=" << view_mode_to_pref_str(state_.preferred_grid_mode) << "\n";
    out << "solo_tile_index=" << state_.solo_tile_index << "\n";
    out << "ullc_target_fps=" << state_.ullc_target_fps << "\n";
    out << "ullc_target_kbps=" << state_.ullc_target_kbps << "\n";
    out << "color_match_mode=" << state_.color_match_mode << "\n";
    out << "color_master_sid=" << state_.color_master_stream_id << "\n";
    out << "color_allow_phys=" << (state_.color_allow_physical ? 1 : 0) << "\n";
    out << "chronosync_mode=" << state_.chronosync_mode << "\n";
    out << "pipeline_profile=" << state_.pipeline_profile << "\n";
    out << "gimbal_tripod_no_eis=" << (state_.gimbal_tripod_no_eis ? 1 : 0) << "\n";
    if (!state_.snapshot_dir.empty()) {
        out << "snapshot_dir=" << state_.snapshot_dir << "\n";
    }
    if (!state_.selected_ullc_uuid.empty()) {
        out << "selected_ullc_uuid=" << state_.selected_ullc_uuid << "\n";
    }
    for (size_t i = 0; i < kMaxGridSlots; ++i) {
        out << "vcam_enabled_" << i << "=" << (persisted_vcam_enabled_[i] ? 1 : 0) << "\n";
        if (!state_.pinned_slot_keys[i].empty()) {
            out << "slot_pin_" << i << "=" << state_.pinned_slot_keys[i] << "\n";
        }
    }
}

void MonitorApp::load_ui_prefs() {
    if (state_.snapshot_dir.empty()) {
        state_.snapshot_dir = default_snapshot_dir_utf8();
    }
    if (disable_config_io_) return;
    std::ifstream in = lanvid::fs::open_ifstream_utf8(ui_prefs_path());
#if defined(_WIN32)
    if (!in.is_open()) {
        PWSTR roaming = nullptr;
        if (SUCCEEDED(::SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming)) && roaming) {
            std::filesystem::path legacy = std::filesystem::path(roaming) / L"LanVid Monitor" / L"ui_prefs.txt";
            ::CoTaskMemFree(roaming);
            in.open(legacy);
        }
    }
#endif
    if (!in.is_open()) return;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq);
        const std::string v = line.substr(eq + 1);
        if (k == "lang") state_.lang = (v == "en") ? UiLang::En : UiLang::Uk;
        else if (k == "theme") state_.theme = (v == "light") ? UiThemeMode::Light : UiThemeMode::Dark;
        else if (k == "scale") state_.ui_scale = std::clamp(std::strtof(v.c_str(), nullptr), 0.75f, 1.50f);
        else if (k == "hud_pinned") state_.hud_pinned = (v == "1");
        else if (k == "snapshot_dir" && !v.empty()) state_.snapshot_dir = v;
        else if (k == "view_mode") {
            state_.view_mode = parse_view_mode_pref(v);
            if (is_grid_view_mode(state_.view_mode)) state_.preferred_grid_mode = state_.view_mode;
        } else if (k == "preferred_grid_mode") {
            const MonitorViewMode gm = parse_view_mode_pref(v);
            if (is_grid_view_mode(gm)) state_.preferred_grid_mode = gm;
        } else if (k == "solo_tile_index") {
            state_.solo_tile_index = std::clamp(std::atoi(v.c_str()), 0, int(kMaxGridSlots) - 1);
        } else if (k == "selected_ullc_uuid") {
            state_.selected_ullc_uuid = v;
        } else if (k == "ullc_target_fps") {
            const int f = std::atoi(v.c_str());
            state_.ullc_target_fps = (f == 24 || f == 25 || f == 30 || f == 50 || f == 60) ? f : 0;
        } else if (k == "ullc_target_kbps") {
            const int kb = std::atoi(v.c_str());
            state_.ullc_target_kbps = (kb >= 3000 && kb <= 80000) ? kb : 0;
        } else if (k == "color_match_mode") {
            state_.color_match_mode = std::clamp(std::atoi(v.c_str()), 0, 3);
        } else if (k == "color_master_sid") {
            state_.color_master_stream_id = static_cast<uint16_t>(std::clamp(std::atoi(v.c_str()), 0, 65535));
        } else if (k == "color_allow_phys") {
            state_.color_allow_physical = (v != "0");
        } else if (k == "chronosync_mode") {
            state_.chronosync_mode = (std::atoi(v.c_str()) == 1) ? 1 : 0;
        } else if (k == "pipeline_profile") {
            state_.pipeline_profile = (std::atoi(v.c_str()) == 1) ? 1 : 0;
        } else if (k == "gimbal_tripod_no_eis") {
            state_.gimbal_tripod_no_eis = (v == "1");
        } else if (k.rfind("vcam_enabled_", 0) == 0) {
            const int idx = std::atoi(k.c_str() + std::strlen("vcam_enabled_"));
            if (idx >= 0 && size_t(idx) < kMaxGridSlots) {
                persisted_vcam_enabled_[size_t(idx)] = (v == "1");
            }
        } else if (k.rfind("slot_pin_", 0) == 0) {
            const int idx = std::atoi(k.c_str() + std::strlen("slot_pin_"));
            if (idx >= 0 && size_t(idx) < kMaxGridSlots) {
                state_.pinned_slot_keys[size_t(idx)] = v;
            }
        }
    }
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    {
        std::lock_guard<std::mutex> lk(ullc_coord_mu_);
        coord_target_fps_ = state_.ullc_target_fps;
        coord_target_kbps_ = state_.ullc_target_kbps;
    }
#endif
}

int MonitorApp::find_slot_for_camera_key(const std::string& cam_key) const noexcept {
    if (cam_key.empty()) return -1;
    for (size_t i = 0; i < kMaxGridSlots; ++i) {
        if (grid_slots_[i].key == cam_key) return int(i);
    }
    for (size_t i = 0; i < kMaxGridSlots; ++i) {
        if (state_.pinned_slot_keys[i] == cam_key) return int(i);
    }
    return -1;
}

void MonitorApp::start_async_lifecycle_worker() {
    if (async_worker_thread_.joinable()) return;
    {
        std::lock_guard<std::mutex> lk(async_mu_);
        async_stop_ = false;
    }
    async_worker_thread_ = std::thread([this]() {
        for (;;) {
            std::function<void()> task;
            {
                std::unique_lock<std::mutex> lk(async_mu_);
                async_cv_.wait(lk, [&]() { return async_stop_ || !async_tasks_.empty(); });
                if (async_stop_ && async_tasks_.empty()) break;
                task = std::move(async_tasks_.front());
                async_tasks_.pop_front();
            }
            if (task) task();
        }
    });
}

void MonitorApp::stop_async_lifecycle_worker() {
    {
        std::lock_guard<std::mutex> lk(async_mu_);
        async_stop_ = true;
    }
    async_cv_.notify_all();
    if (async_worker_thread_.joinable()) {
        async_worker_thread_.join();
    }
    std::lock_guard<std::mutex> clk(completed_mu_);
    completed_restarts_.clear();
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    for (auto& c : completed_ullc_starts_) {
        if (c.engine) {
            (void)c.engine->stop_and_check_last_consumer();
            c.engine.reset();
        }
    }
    completed_ullc_starts_.clear();
#endif
}

void MonitorApp::enqueue_async_task(std::function<void()> task) {
    if (!async_worker_thread_.joinable()) {
        start_async_lifecycle_worker();
    }
    {
        std::lock_guard<std::mutex> lk(async_mu_);
        if (async_stop_) return;
        async_tasks_.push_back(std::move(task));
    }
    async_cv_.notify_one();
}

void MonitorApp::publish_chronosync_mode_to_shm() {
    if (!chronosync_open_ || !chronosync_.view) return;
    uint64_t seq = lv_csync_atomic_load_u64_acq(&chronosync_.view->seq);
    if ((seq & 1ULL) != 0ULL) ++seq;
    lv_csync_atomic_store_u64_rel(&chronosync_.view->seq, seq + 1ULL);
    lv_csync_fence_release();
    chronosync_.view->sync_mode = (state_.chronosync_mode == 1)
                                      ? uint32_t(LV_CHRONOSYNC_MODE_ULTRA_LOW_SOLO)
                                      : uint32_t(LV_CHRONOSYNC_MODE_GENLOCK);
    lv_csync_fence_release();
    lv_csync_atomic_store_u64_rel(&chronosync_.view->seq, seq + 2ULL);
    lv_diag_record(0u, LV_DIAG_DOM_CHRONOSYNC, LV_DIAG_EVT_SYNC_HORIZON,
                   int64_t(state_.chronosync_mode), 0);
}

void MonitorApp::set_chronosync_mode(int mode, uint64_t now_ms) {
    state_.chronosync_mode = (mode == 1) ? 1 : 0;
    publish_chronosync_mode_to_shm();
    save_ui_prefs();
    state_.show_toast(state_.chronosync_mode == 0
                          ? (state_.lang == UiLang::Uk ? "ChronoSync: Genlock Studio Sync"
                                                       : "ChronoSync: Genlock Studio Sync")
                          : (state_.lang == UiLang::Uk ? "ChronoSync: Ultra-Low Solo (0 мс)"
                                                       : "ChronoSync: Ultra-Low Solo (0 ms)"),
                      now_ms);
}

void MonitorApp::set_pipeline_profile(int profile, uint64_t now_ms) {
    const int clamped = (profile != 0) ? 1 : 0;
    const bool changed = (state_.pipeline_profile != clamped);
    state_.pipeline_profile = clamped;
    monitor_.set_pipeline_profile(static_cast<uint8_t>(clamped ? LV_PROFILE_BROADCAST_HQ : LV_PROFILE_STAGE_ULL));
    save_ui_prefs();

#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    if (changed) {
        if (ullc_engine_ && !state_.selected_ullc_uuid.empty()) {
            for (const auto& cam : state_.ullc_cameras) {
                if (cam.uuid == state_.selected_ullc_uuid) {
                    stop_current_ullc(false);
                    start_ullc_for_camera(cam);
                    break;
                }
            }
        }
        if (is_grid_view_mode(state_.view_mode)) {
            stop_all_grid_tiles(false);
            sync_grid_receivers();
        }
    }
#else
    (void)changed;
#endif

    state_.show_toast(
        state_.pipeline_profile == 1
            ? (state_.lang == UiLang::Uk ? "Профіль: Ефір HQ / Макс. якість (<= 100 мс)"
                                         : "Profile: Broadcast HQ / Max Quality (<= 100 ms)")
            : (state_.lang == UiLang::Uk ? "Профіль: Сцена / Ультранизька затримка (<= 20 мс)"
                                         : "Profile: Stage / Ultra-Low Latency (<= 20 ms)"),
        now_ms);
    lv_diag_record(0u, LV_DIAG_DOM_VIDEO_RX, LV_DIAG_EVT_LIFECYCLE,
                   static_cast<int64_t>(state_.pipeline_profile), 1);
}

void MonitorApp::set_gimbal_tripod_no_eis(bool enabled, uint64_t now_ms) {
    state_.gimbal_tripod_no_eis = enabled;
    save_ui_prefs();
    state_.show_toast(
        enabled
            ? (state_.lang == UiLang::Uk ? "На стабілізаторі / штативі (без EIS-кропу): Увімк."
                                         : "Gimbal / Tripod (no EIS crop): ON")
            : (state_.lang == UiLang::Uk ? "На стабілізаторі / штативі (без EIS-кропу): Вимк."
                                         : "Gimbal / Tripod (no EIS crop): OFF"),
        now_ms);
    lv_diag_record(0u, LV_DIAG_DOM_VIDEO_RX, LV_DIAG_EVT_LIFECYCLE,
                   enabled ? 1 : 0, 2);
}

void MonitorApp::set_image_profile(int profile, uint64_t now_ms) {
    state_.image_profile = std::clamp(profile, 0, 2);
    const char* name_uk = (state_.image_profile == 0)
                              ? "Профіль: Чиста картинка / Слабке світло (Auto 3DNR)"
                              : (state_.image_profile == 1 ? "Профіль: Студія / Макс. різкість"
                                                           : "Профіль: Апаратний HEVC");
    const char* name_en = (state_.image_profile == 0)
                              ? "Profile: Clean Picture / Low-Light (Auto 3DNR)"
                              : (state_.image_profile == 1 ? "Profile: Studio / Max Sharpness"
                                                           : "Profile: Hardware HEVC");
    state_.show_toast(state_.lang == UiLang::Uk ? name_uk : name_en, now_ms);
    lv_diag_record(0u, LV_DIAG_DOM_VIDEO_RX, LV_DIAG_EVT_LIFECYCLE,
                   static_cast<int64_t>(state_.image_profile), 0);
}

void* MonitorApp::native_window_hwnd() const noexcept {
#if defined(_WIN32)
    if (window_) {
        return SDL_GetPointerProperty(SDL_GetWindowProperties(window_),
                                      SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
    }
#endif
    return nullptr;
}

void MonitorApp::pick_snapshot_folder(uint64_t now_ms) {
    const std::string init_dir = state_.snapshot_dir.empty() ? default_snapshot_dir_utf8() : state_.snapshot_dir;
    const std::string chosen = lanvid::fs::native_pick_folder_dialog(
        native_window_hwnd(),
        state_.lang == UiLang::Uk ? "Виберіть папку для знімків" : "Select Snapshots Folder",
        init_dir);
    reset_imgui_mouse_after_modal();
    if (!chosen.empty()) {
        state_.snapshot_dir = chosen;
        save_ui_prefs();
        state_.show_toast(
            (state_.lang == UiLang::Uk ? "Папку знімків оновлено: " : "Snapshots folder updated: ") + chosen,
            now_ms);
    }
}

void MonitorApp::open_snapshot_folder(uint64_t now_ms) {
    const std::string dir_utf8 = state_.snapshot_dir.empty() ? default_snapshot_dir_utf8() : state_.snapshot_dir;
    std::error_code ec;
    std::filesystem::create_directories(lanvid::fs::utf8_to_path(dir_utf8), ec);
#if defined(_WIN32)
    const std::wstring wdir = lanvid::fs::utf8_to_wide(dir_utf8);
    ::ShellExecuteW(static_cast<HWND>(native_window_hwnd()), L"open", wdir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    state_.show_toast(
        (state_.lang == UiLang::Uk ? "Відкрито папку знімків: " : "Opened snapshots folder: ") + dir_utf8,
        now_ms);
#else
    (void)now_ms;
#endif
}

void MonitorApp::collect_studio_diagnostics_bundle(uint64_t now_ms) {
    namespace fs = std::filesystem;
    const fs::path dir = lanvid::fs::user_documents_dir("LanVid Monitor");
    std::error_code ec;
    fs::create_directories(dir, ec);
    const std::string out_path = lanvid::fs::path_to_utf8(dir / "studio_bundle.lvdiag");

    std::vector<lvm::diag::StudioPeerTarget> peers;
    std::vector<std::string> seen_hosts;
    auto has_host = [&](const std::string& h) {
        return std::find(seen_hosts.begin(), seen_hosts.end(), h) != seen_hosts.end();
    };
    for (const auto& cam : state_.ullc_cameras) {
        if (cam.ip.empty()) continue;
        peers.push_back({"camera", cam.name.empty() ? "Camera" : cam.name,
                         cam.ip, cam.lvsp_port ? cam.lvsp_port : uint16_t(5029), false});
        if (!has_host(cam.ip)) seen_hosts.push_back(cam.ip);
    }
    for (const auto& src : state_.sources) {
        if (!src.online || src.sender_ip[0] == '\0') continue;
        const std::string ip(src.sender_ip);
        if (!has_host(ip)) {
            const std::string lbl = src.label[0] ? std::string(src.label) : std::string(src.source_id);
            peers.push_back(lvm::diag::StudioPeerTarget{"lvsp_peer", lbl, ip, uint16_t(5029), false});
            seen_hosts.push_back(ip);
        }
    }
    for (const auto& ip : seen_hosts) {
        peers.push_back({"chronoos", "ChronoOS Node", ip, uint16_t(8080), true});
    }
    peers.push_back({"chronoos_local", "ChronoOS Local", "127.0.0.1", uint16_t(8080), true});

    const auto res = lvm::diag::collect_studio_bundle(out_path, "LanVidMonitor", peers);
    if (res.ok) {
        state_.studio_bundle_last_export = res.output_path;
        state_.flight_diag_last_export = res.output_path;
        char msg[160];
        std::snprintf(msg, sizeof(msg),
                      state_.lang == UiLang::Uk
                          ? "studio_bundle.lvdiag збережено (%zu вузл.)"
                          : "studio_bundle.lvdiag saved (%zu node(s))",
                      res.nodes_collected);
        state_.show_toast(msg, now_ms);
    } else {
        state_.show_toast(state_.lang == UiLang::Uk
                              ? "Не вдалося зібрати studio_bundle.lvdiag"
                              : "Failed to collect studio_bundle.lvdiag",
                          now_ms, true);
    }
}

void MonitorApp::update_window_title() const {
    if (!window_) return;
    std::string title = "LanVid Monitor";
    if (!state_.active_preset_name.empty()) {
        title += " — " + state_.active_preset_name;
    }
    SDL_SetWindowTitle(window_, title.c_str());
}

bool MonitorApp::load_camera_preset_from_path(const std::string& utf8_path, uint64_t now_ms) {
    if (utf8_path.empty()) return false;
    lvm::MonitorCameraPreset preset{};
    preset.config = state_.config;
    if (!lvm::ConfigStore::load_camera_preset(utf8_path, preset)) {
        state_.show_toast(
            state_.lang == UiLang::Uk ? "Не вдалося прочитати профіль камер" : "Failed to load camera preset",
            now_ms, true);
        return false;
    }
    state_.view_mode = parse_view_mode_pref(preset.view_mode);
    if (is_grid_view_mode(state_.view_mode)) state_.preferred_grid_mode = state_.view_mode;
    state_.solo_tile_index = std::clamp(preset.solo_tile_index, 0, int(kMaxGridSlots) - 1);
    if (!preset.snapshot_dir.empty()) state_.snapshot_dir = preset.snapshot_dir;
    for (size_t i = 0; i < kMaxGridSlots && i < preset.slot_pins.size(); ++i) {
        state_.pinned_slot_keys[i] = preset.slot_pins[i];
        persisted_vcam_enabled_[i] = preset.vcam_enabled[i];
    }
    const std::filesystem::path p = lanvid::fs::utf8_to_path(utf8_path);
    state_.active_preset_name = lanvid::fs::path_to_utf8(p.filename());
    update_window_title();
    restart_with_config(preset.config, now_ms);
    save_ui_prefs();
    state_.show_toast(
        (state_.lang == UiLang::Uk ? "Профіль камер завантажено: " : "Camera preset loaded: ") + state_.active_preset_name,
        now_ms);
    return true;
}

void MonitorApp::open_camera_preset_dialog(uint64_t now_ms) {
    const std::filesystem::path dir = lanvid::fs::user_documents_dir("LanVid Monitor/Presets");
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::string chosen = lanvid::fs::native_open_file_dialog(
        native_window_hwnd(),
        state_.lang == UiLang::Uk ? "Відкрити конфігурацію камер (.lvmon)" : "Open Camera Preset (.lvmon)",
        lanvid::fs::path_to_utf8(dir),
        { { "LanVid Monitor Preset (*.lvmon;*.json)", "*.lvmon;*.json" } },
        "lvmon");
    reset_imgui_mouse_after_modal();
    if (!chosen.empty()) {
        load_camera_preset_from_path(chosen, now_ms);
    }
}

void MonitorApp::save_camera_preset_as_dialog(uint64_t now_ms) {
    const std::filesystem::path dir = lanvid::fs::user_documents_dir("LanVid Monitor/Presets");
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::string def_name = state_.active_preset_name.empty() ? "Studio_Cameras.lvmon" : state_.active_preset_name;
    const std::string out_path = lanvid::fs::native_save_file_dialog(
        native_window_hwnd(),
        state_.lang == UiLang::Uk ? "Зберегти конфігурацію камер як..." : "Save Camera Preset As...",
        lanvid::fs::path_to_utf8(dir),
        def_name,
        { { "LanVid Monitor Preset (*.lvmon)", "*.lvmon" }, { "JSON (*.json)", "*.json" } },
        "lvmon");
    reset_imgui_mouse_after_modal();
    if (out_path.empty()) return;

    lvm::MonitorCameraPreset preset{};
    preset.config = state_.config;
    preset.view_mode = view_mode_to_pref_str(state_.view_mode);
    preset.solo_tile_index = state_.solo_tile_index;
    preset.snapshot_dir = state_.snapshot_dir;
    for (size_t i = 0; i < kMaxGridSlots && i < preset.slot_pins.size(); ++i) {
        preset.slot_pins[i] = state_.pinned_slot_keys[i];
        preset.vcam_enabled[i] = persisted_vcam_enabled_[i];
    }
    if (lvm::ConfigStore::save_camera_preset(out_path, preset)) {
        const std::filesystem::path p = lanvid::fs::utf8_to_path(out_path);
        state_.active_preset_name = lanvid::fs::path_to_utf8(p.filename());
        update_window_title();
        state_.show_toast(
            (state_.lang == UiLang::Uk ? "Профіль камер збережено: " : "Camera preset saved: ") + state_.active_preset_name,
            now_ms);
    } else {
        state_.show_toast(
            state_.lang == UiLang::Uk ? "Не вдалося зберегти профіль камер" : "Failed to save camera preset",
            now_ms, true);
    }
}

void MonitorApp::export_diagnostics_file(uint64_t now_ms) {
    namespace fs = std::filesystem;
    const fs::path dir = lanvid::fs::user_documents_dir("LanVid Monitor/Diagnostics");
    std::error_code ec;
    fs::create_directories(dir, ec);

    const std::time_t t = std::time(nullptr);
    std::tm tm_val{};
#if defined(_WIN32)
    localtime_s(&tm_val, &t);
#else
    localtime_r(&t, &tm_val);
#endif
    char fname[64];
    std::snprintf(fname, sizeof(fname), "LanVidMonitor_%04d%02d%02d_%02d%02d%02d.lvdiag",
                  tm_val.tm_year + 1900, tm_val.tm_mon + 1, tm_val.tm_mday,
                  tm_val.tm_hour, tm_val.tm_min, tm_val.tm_sec);
    std::string out_path = lanvid::fs::native_save_file_dialog(
        native_window_hwnd(),
        state_.lang == UiLang::Uk ? "Зберегти звіт діагностики" : "Save Diagnostics Report",
        lanvid::fs::path_to_utf8(dir),
        fname,
        { { "LanVid Diagnostics (*.lvdiag)", "*.lvdiag" } },
        "lvdiag");
    reset_imgui_mouse_after_modal();
    if (out_path.empty()) return;
    if (lv_diag_export_report(out_path.c_str(), nullptr) != 0) {
        state_.flight_diag_last_export = out_path;
        state_.show_toast(state_.lang == UiLang::Uk
                              ? ("Діагностику збережено: " + out_path)
                              : ("Diagnostics exported: " + out_path),
                          now_ms);
    } else {
        state_.show_toast(state_.lang == UiLang::Uk
                              ? "Не вдалося експортувати .lvdiag"
                              : "Failed to export .lvdiag",
                          now_ms, true);
    }
}

void MonitorApp::drain_async_completions(uint64_t now_ms) {
    std::vector<CompletedMonitorRestart> restarts;
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    std::vector<CompletedUllcStart> ullc_starts;
#endif
    {
        std::lock_guard<std::mutex> lk(completed_mu_);
        restarts.swap(completed_restarts_);
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
        ullc_starts.swap(completed_ullc_starts_);
#endif
    }

    for (const auto& r : restarts) {
        if (r.ok) {
            state_.config = r.applied_cfg;
            if (is_grid_view_mode(state_.view_mode)) {
                (void)monitor_.set_multiview_enabled(true);
            }
            if (state_.auto_save_config && !disable_config_io_) monitor_.save_config();
            state_.telemetry = monitor_.telemetry();
            state_.qr_uri = monitor_.connection_qr_uri();
            state_.edit_video_port = int(state_.telemetry.bound_video_port
                                             ? state_.telemetry.bound_video_port
                                             : r.applied_cfg.video_port);
            state_.edit_tally_port = int(state_.telemetry.bound_tally_port
                                             ? state_.telemetry.bound_tally_port
                                             : r.applied_cfg.tally_port);
            if (r.req_ms > 0) {
                state_.show_toast(tr(state_.lang, Str::ToastSettingsApplied), now_ms);
            }
        } else if (r.req_ms > 0) {
            state_.show_toast(tr(state_.lang, Str::ToastRestartFailed), now_ms, true);
        }
    }

#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    bool any_ullc_attached = false;
    for (auto& cu : ullc_starts) {
        if (cu.slot_idx < 0) {
            if (!cu.ok || !cu.engine || cu.gen != ullc_async_gen_) {
                if (cu.engine) {
                    std::shared_ptr<ullc::UllcD3d11ReceiverEngine> stale(cu.engine.release());
                    enqueue_async_task([eng = std::move(stale)]() mutable {
                        if (eng) (void)eng->stop_and_check_last_consumer();
                    });
                }
                continue;
            }
            ullc_engine_ = std::move(cu.engine);
            const auto ust = ullc_engine_->stats();
            ullc_stream_id_ = cu.cam.stream_id;
            ullc_port_ = ust.bound_udp_port;
            active_cam_ip_ = cu.cam.ip;
            active_cam_lvsp_port_ = cu.cam.lvsp_port ? cu.cam.lvsp_port : 5029;
            active_cam_name_ = cu.cam.name;
            state_.selected_ullc_uuid = cu.cam.uuid;
            state_.active_ullc_stream_id = cu.cam.stream_id;
            state_.ullc_bound_port = ust.bound_udp_port;
            state_.ullc_active = true;
            state_.ullc_is_primary = ust.is_primary;
            {
                std::lock_guard<std::mutex> lk(ullc_coord_mu_);
                coord_stream_id_ = cu.cam.stream_id;
                coord_bound_port_ = ust.bound_udp_port;
                coord_is_primary_ = ust.is_primary;
                coord_rx_packets_ = ust.rx_packets;
                coord_cam_ip_ = active_cam_ip_;
                coord_cam_lvsp_port_ = active_cam_lvsp_port_;
            }
            any_ullc_attached = true;
        } else if (size_t(cu.slot_idx) < kMaxGridSlots) {
            const size_t i = size_t(cu.slot_idx);
            auto& slot = grid_slots_[i];
            if (!cu.ok || !cu.engine || slot.async_start_gen != cu.gen) {
                if (slot.async_start_gen == cu.gen) {
                    slot.async_starting = false;
                }
                if (cu.engine) {
                    std::shared_ptr<ullc::UllcD3d11ReceiverEngine> stale(cu.engine.release());
                    enqueue_async_task([eng = std::move(stale)]() mutable {
                        if (eng) (void)eng->stop_and_check_last_consumer();
                    });
                }
                continue;
            }
            slot.async_starting    = false;
            slot.tile_preview_mode = cu.tile_preview_mode;
            slot.engine            = std::move(cu.engine);
            slot.is_ullc           = true;
            slot.active_lvsp       = false;
            slot.key               = cu.cam.uuid;
            slot.uuid              = cu.cam.uuid;
            slot.lvsp_source_id.clear();
            slot.name              = cu.cam.name;
            slot.ip                = cu.cam.ip;
            slot.os                = cu.cam.os;
            slot.codec             = "ULLC-HE";
            slot.lvsp_port         = cu.cam.lvsp_port ? cu.cam.lvsp_port : 5029;
            slot.stream_id         = cu.cam.stream_id;
            slot.fps_prev_seq      = 0;
            slot.fps_prev_ms       = 0;
            slot.measured_fps      = 0.0;
            const auto ust = slot.engine->stats();
            {
                std::lock_guard<std::mutex> lk(ullc_coord_mu_);
                auto& gc         = grid_coord_[i];
                gc.stream_id     = cu.cam.stream_id;
                gc.bound_port    = ust.bound_udp_port;
                gc.is_primary    = ust.is_primary;
                gc.rx_packets    = ust.rx_packets;
                gc.cam_ip        = slot.ip;
                gc.cam_lvsp_port = slot.lvsp_port;
            }
            any_ullc_attached = true;
        }
    }
    if (any_ullc_attached) {
        sync_monitor_tally_states();
    }
#endif
}

#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
void MonitorApp::stop_current_ullc(bool allow_lvsp_stop) {
    ++ullc_async_gen_;
    if (ullc_engine_) {
        std::shared_ptr<ullc::UllcD3d11ReceiverEngine> eng(ullc_engine_.release());
        const uint16_t sid = ullc_stream_id_;
        const std::string ip = active_cam_ip_;
        const uint16_t lport = active_cam_lvsp_port_;
        enqueue_async_task([this, eng = std::move(eng), allow_lvsp_stop, sid, ip, lport]() mutable {
            const bool was_last = eng ? eng->stop_and_check_last_consumer() : false;
            eng.reset();
            if (allow_lvsp_stop && was_last && sid != 0 && !ip.empty()) {
                std::lock_guard<std::mutex> lk(ullc_coord_mu_);
                pending_stops_.push_back(PendingStopReq{ip, lport, sid});
            }
        });
        {
            std::lock_guard<std::mutex> lk(ullc_coord_mu_);
            coord_stream_id_ = 0;
            coord_bound_port_ = 0;
            coord_is_primary_ = false;
            coord_rx_packets_ = 0;
            coord_cam_ip_.clear();
        }
    }
    ullc_stream_id_ = 0;
    ullc_port_ = 0;
    state_.active_ullc_stream_id = 0;
    state_.ullc_bound_port = 0;
    state_.ullc_active = false;
    state_.ullc_firewall_blocked = false;
    ullc_fps_prev_seq_ = 0;
    ullc_fps_prev_bytes_ = 0;
    ullc_fps_prev_ms_ = 0;
    ullc_measured_fps_ = 0.0;
    ullc_measured_mbps_ = 0.0;
}

void MonitorApp::start_ullc_for_camera(const DiscoveredUllcCamera& cam) {
    if (cam.stream_id == 0) return;
    if (ullc_engine_ && ullc_stream_id_ == cam.stream_id) {
        active_cam_ip_ = cam.ip;
        active_cam_lvsp_port_ = cam.lvsp_port ? cam.lvsp_port : 5029;
        active_cam_name_ = cam.name;
        sync_monitor_tally_states();
        return;
    }
    stop_current_ullc(true);
    video_tex_.clear();

    const uint64_t gen = ++ullc_async_gen_;
    ullc::UllcD3d11ReceiverConfig ucfg{};
    ucfg.stream_id = cam.stream_id;
    ucfg.listen_port = 0;
    ucfg.width = 1920;
    ucfg.visible_height = 1080;
    ucfg.obs_required_luid = d3d_adapter_luid_;
    ucfg.is_obs_host = false;
    ucfg.tile_preview_mode = false;  // Standalone Solo view = full 1080p
    ucfg.pipeline_profile = static_cast<uint8_t>(
        state_.pipeline_profile ? LV_PROFILE_BROADCAST_HQ : LV_PROFILE_STAGE_ULL);
    ucfg.output_fp16_surface = !low_spec_multiviewer_ && (state_.pipeline_profile == LV_PROFILE_BROADCAST_HQ);
    if (low_spec_multiviewer_) ucfg.rans_worker_threads = 2u;
    ucfg.compute_slot_hash = ullc_audit_hash_;

    state_.selected_ullc_uuid = cam.uuid;
    enqueue_async_task([this, cam, ucfg, gen]() {
        auto eng = std::make_unique<ullc::UllcD3d11ReceiverEngine>();
        const bool ok = eng->start(ucfg);
        CompletedUllcStart res{};
        res.slot_idx = -1;
        res.gen = gen;
        res.ok = ok;
        res.tile_preview_mode = ucfg.tile_preview_mode;
        res.cam = cam;
        if (ok) res.engine = std::move(eng);
        std::lock_guard<std::mutex> lk(completed_mu_);
        completed_ullc_starts_.push_back(std::move(res));
    });
}

void MonitorApp::stop_grid_tile(int idx, bool allow_lvsp_stop) {
    if (idx < 0 || size_t(idx) >= kMaxGridSlots) return;
    const size_t si = size_t(idx);
    auto& slot = grid_slots_[si];
    ++slot.async_start_gen;
    slot.async_starting = false;
    if (slot.engine) {
        std::shared_ptr<ullc::UllcD3d11ReceiverEngine> eng(slot.engine.release());
        const uint16_t sid = slot.stream_id;
        const std::string ip = slot.ip;
        const uint16_t lport = uint16_t(slot.lvsp_port ? slot.lvsp_port : 5029u);
        enqueue_async_task([this, eng = std::move(eng), allow_lvsp_stop, sid, ip, lport]() mutable {
            const bool was_last = eng ? eng->stop_and_check_last_consumer() : false;
            eng.reset();
            if (allow_lvsp_stop && was_last && sid != 0 && !ip.empty()) {
                std::lock_guard<std::mutex> lk(ullc_coord_mu_);
                pending_stops_.push_back(PendingStopReq{ip, lport, sid});
            }
        });
    }
    grid_tex_[si].clear();
    const uint64_t next_gen = slot.async_start_gen;
    slot = GridSlotRuntime{};
    slot.async_start_gen = next_gen;
    {
        std::lock_guard<std::mutex> lk(ullc_coord_mu_);
        grid_coord_[si] = GridSlotCoord{};
    }
    GridTileState empty{};
    const auto vst = vcam_mgr_.slot_status(si);
    empty.vcam_enabled     = vst.enabled;
    empty.vcam_readers     = vst.active_readers;
    empty.vcam_device_name = vst.friendly_name;
    state_.grid_tiles[si]  = empty;
}

void MonitorApp::sync_monitor_tally_states() {
    uint8_t mon_tallies[LV_TALLY_MAX_STREAMS]{};
    uint8_t vcam_tallies[LV_TALLY_MAX_STREAMS]{};
    const int si = std::clamp(state_.solo_tile_index, 0, int(kMaxGridSlots) - 1);
    const uint64_t now_ns = monotonic_now_ns();
    const uint64_t now_qpc_ns = lvm::vcam::shm_detail::steady_now_ns();

    LvTallyArbShm arb_snap{};
    bool has_arb = (tally_arb_open_ && tally_arb_.view &&
                    lv_tally_arb_read_snapshot(tally_arb_.view, &arb_snap));

    for (size_t i = 0; i < kMaxGridSlots; ++i) {
        const uint32_t sid = grid_slots_[i].stream_id ? uint32_t(grid_slots_[i].stream_id)
                                                      : uint32_t(i + 1u);
        const uint32_t arb_slot = (tally_arb_open_ && tally_arb_.view)
                                      ? lv_tally_arb_slot_for_stream(tally_arb_.view, sid)
                                      : uint32_t(i);
        if (arb_slot < LV_TALLY_MAX_STREAMS) {
            if (grid_slots_[i].engine || grid_slots_[i].active_lvsp) {
                // Monitor controller publishes Preview (1) for viewed/active tiles — OBS Supremacy owns PGM (2)!
                mon_tallies[arb_slot] = uint8_t(LV_TALLY_PREVIEW);
            }
            // CTRL_VCAM: 0=STBY, 2=External non-OBS reader PGM, 0x82=OBS-only reader (defers to CTRL_OBS if fresh)
            const uint8_t vcam_b = vcam_mgr_.slot_vcam_tally_byte(i, now_qpc_ns);
            if (vcam_b != 0u) {
                vcam_tallies[arb_slot] = vcam_b;
            }
        }
    }
    if (tally_arb_open_ && tally_arb_.view) {
        const uint32_t self_pid = static_cast<uint32_t>(::GetCurrentProcessId());
        lv_tally_arb_write_controller(tally_arb_.view, uint32_t(LV_TALLY_CTRL_MONITOR),
                                      ++tally_arb_epoch_, now_ns, self_pid, mon_tallies);
        lv_tally_arb_write_controller(tally_arb_.view, uint32_t(LV_TALLY_CTRL_VCAM),
                                      ++tally_arb_epoch_, now_ns, self_pid, vcam_tallies);
        has_arb = (lv_tally_arb_read_snapshot(tally_arb_.view, &arb_snap) != 0);
    }

    if (ullc_engine_) {
        const uint32_t sid0 = ullc_stream_id_ ? uint32_t(ullc_stream_id_) : 1u;
        const uint32_t slot0 = (tally_arb_open_ && tally_arb_.view)
                                   ? lv_tally_arb_slot_for_stream(tally_arb_.view, sid0)
                                   : 0u;
        const uint8_t eff = has_arb ? lv_tally_arb_resolve_stream(&arb_snap, slot0, now_ns)
                                    : uint8_t(LV_TALLY_PREVIEW);
        ullc_engine_->set_obs_tally_state(eff);
    }
    for (size_t i = 0; i < kMaxGridSlots; ++i) {
        const uint32_t sid = grid_slots_[i].stream_id ? uint32_t(grid_slots_[i].stream_id)
                                                      : uint32_t(i + 1u);
        const uint32_t arb_slot = (tally_arb_open_ && tally_arb_.view)
                                      ? lv_tally_arb_slot_for_stream(tally_arb_.view, sid)
                                      : uint32_t(i);
        const uint8_t resolved = has_arb ? lv_tally_arb_resolve_stream(&arb_snap, arb_slot, now_ns)
                                         : uint8_t(LV_TALLY_PREVIEW);

        // Relay resolved 3-state Tally via LVSP :5006 symmetric media-socket return when LVSP slot is active
        if (grid_slots_[i].active_lvsp && !grid_slots_[i].lvsp_source_id.empty()) {
            (void)monitor_.set_source_tally(grid_slots_[i].lvsp_source_id, resolved,
                                            static_cast<uint32_t>(tally_arb_epoch_));
        }

        // Relay resolved 3-state Tally via TCP 0x5E (LVSP_TALLY_UPDATE) on state transition
        const uint8_t prev_tile_tally = state_.grid_tiles[i].tally_state;
        state_.grid_tiles[i].tally_state = resolved;
        if (prev_tile_tally != resolved && !grid_slots_[i].ip.empty() && grid_slots_[i].stream_id != 0u) {
            LV_UllcTallyUpdateCmd tcmd{};
            tcmd.stream_id = grid_slots_[i].stream_id;
            tcmd.slot_idx = static_cast<uint8_t>(i);
            tcmd.tally_state = resolved;
            tcmd.lease_epoch = static_cast<uint32_t>(tally_arb_epoch_);
            const std::string cam_ip = grid_slots_[i].ip;
            const uint16_t cam_port = grid_slots_[i].lvsp_port ? grid_slots_[i].lvsp_port : uint16_t(5029);
            enqueue_async_task([cam_ip, cam_port, tcmd]() {
                (void)lv_ullc_pc_client_send_tally_update_direct(cam_ip.c_str(), cam_port, &tcmd, 250);
            });
        }

        if (!grid_slots_[i].engine) continue;
        const bool is_solo_focus = (state_.view_mode == MonitorViewMode::Solo && !ullc_engine_ && int(i) == si);
        const bool is_vcam_live  = (vcam_mgr_.slot_status(i).active_readers > 0u);
        grid_slots_[i].engine->set_obs_tally_state(resolved);

        // If tile_preview_mode needs to flip (3x3 tile <-> Solo / VCam full-res), restart receiver asynchronously
        const bool want_preview = (!is_solo_focus && !is_vcam_live && is_grid_view_mode(state_.view_mode));
        if (grid_slots_[i].tile_preview_mode != want_preview && !grid_slots_[i].async_starting &&
            grid_slots_[i].stream_id != 0) {
            DiscoveredUllcCamera cam{};
            cam.uuid = grid_slots_[i].uuid;
            cam.name = grid_slots_[i].name;
            cam.ip = grid_slots_[i].ip;
            cam.os = grid_slots_[i].os;
            cam.lvsp_port = grid_slots_[i].lvsp_port;
            cam.stream_id = grid_slots_[i].stream_id;
            std::shared_ptr<ullc::UllcD3d11ReceiverEngine> old_eng(grid_slots_[i].engine.release());
            const uint64_t gen = ++grid_slots_[i].async_start_gen;
            grid_slots_[i].async_starting = true;
            grid_slots_[i].tile_preview_mode = want_preview;
            ullc::UllcD3d11ReceiverConfig ucfg{};
            ucfg.stream_id           = cam.stream_id;
            ucfg.listen_port         = 0;
            ucfg.width               = 1920;
            ucfg.visible_height      = 1080;
            ucfg.obs_required_luid   = d3d_adapter_luid_;
            ucfg.is_obs_host         = false;
            ucfg.tile_preview_mode   = want_preview;
            ucfg.pipeline_profile    = static_cast<uint8_t>(
                state_.pipeline_profile ? LV_PROFILE_BROADCAST_HQ : LV_PROFILE_STAGE_ULL);
            ucfg.output_fp16_surface = !low_spec_multiviewer_ && (state_.pipeline_profile == LV_PROFILE_BROADCAST_HQ);
    if (low_spec_multiviewer_) ucfg.rans_worker_threads = 2u;
            ucfg.compute_slot_hash   = ullc_audit_hash_;
            enqueue_async_task([this, idx = int(i), cam, ucfg, gen, old_eng = std::move(old_eng)]() mutable {
                if (old_eng) {
                    (void)old_eng->stop_and_check_last_consumer();
                    old_eng.reset();
                }
                auto eng = std::make_unique<ullc::UllcD3d11ReceiverEngine>();
                const bool ok = eng->start(ucfg);
                CompletedUllcStart res{};
                res.slot_idx = idx;
                res.gen = gen;
                res.ok = ok;
                res.tile_preview_mode = ucfg.tile_preview_mode;
                res.cam = cam;
                if (ok) res.engine = std::move(eng);
                std::lock_guard<std::mutex> lk(completed_mu_);
                completed_ullc_starts_.push_back(std::move(res));
            });
        }
    }
    lv_diag_record(0u, LV_DIAG_DOM_TALLY, LV_DIAG_EVT_TALLY_CHANGE, int64_t(tally_arb_epoch_), 0);
}

void MonitorApp::stop_all_grid_tiles(bool allow_lvsp_stop) {
    for (int i = 0; i < int(kMaxGridSlots); ++i) {
        stop_grid_tile(i, allow_lvsp_stop);
    }
}

void MonitorApp::sync_grid_receivers() {
    if (cli_pinned_ullc_) return;

    // Collect discovered ULLC-capable cameras (skipping any camera manually stopped by user in Sources)
    std::vector<const DiscoveredUllcCamera*> discovered;
    discovered.reserve(16);
    for (const auto& c : state_.ullc_cameras) {
        if (!c.supports_ullc || c.stream_id == 0) continue;
        const bool stopped = std::find(manually_stopped_keys_.begin(),
                                       manually_stopped_keys_.end(),
                                       c.uuid) != manually_stopped_keys_.end();
        if (!stopped) discovered.push_back(&c);
    }

    // 1. Preserve live running tile assignments across transient mDNS jitter (~9.6 s grace)
    // 1. Preserve live OR async-starting tile assignments across transient mDNS jitter (~9.6 s grace)
    //    and strictly deduplicate so a single camera stream_id can NEVER occupy two grid slots!
    std::array<const DiscoveredUllcCamera*, kMaxGridSlots> assigned{};
    assigned.fill(nullptr);
    for (size_t i = 0; i < kMaxGridSlots; ++i) {
        auto& slot = grid_slots_[i];
        if ((!slot.engine && !slot.async_starting) || slot.stream_id == 0) continue;

        // Deduplicate if an earlier slot already holds this stream_id
        bool dup = false;
        for (size_t j = 0; j < i; ++j) {
            if ((grid_slots_[j].engine || grid_slots_[j].async_starting) &&
                grid_slots_[j].stream_id == slot.stream_id) {
                dup = true;
                break;
            }
        }
        if (dup) {
            stop_grid_tile(int(i), true);
            continue;
        }

        const bool stopped = std::find(manually_stopped_keys_.begin(),
                                       manually_stopped_keys_.end(),
                                       slot.uuid) != manually_stopped_keys_.end();
        if (stopped) {
            stop_grid_tile(int(i), true);
            continue;
        }

        const DiscoveredUllcCamera* match = nullptr;
        for (const auto* c : discovered) {
            if (c->stream_id == slot.stream_id) {
                match = c;
                break;
            }
        }
        if (match) {
            slot.missed_disc_scans = 0;
            assigned[i] = match;
        } else if (slot.async_starting || ++slot.missed_disc_scans < 6u) {
            continue;
        } else {
            stop_grid_tile(int(i), true);
        }
    }

    // 2. Place newly discovered cameras:
    //    Pass A: honor persisted slot pinning (`state_.pinned_slot_keys[0..8]`) so cameras never swap slots across reboots!
    auto is_already_placed = [&](uint16_t sid) {
        for (size_t i = 0; i < kMaxGridSlots; ++i) {
            if ((assigned[i] && assigned[i]->stream_id == sid) ||
                ((grid_slots_[i].engine || grid_slots_[i].async_starting) && grid_slots_[i].stream_id == sid)) {
                return true;
            }
        }
        return false;
    };

    bool pins_changed = false;
    for (const auto* c : discovered) {
        if (is_already_placed(c->stream_id)) continue;
        for (size_t i = 0; i < kMaxGridSlots; ++i) {
            if (state_.pinned_slot_keys[i] == c->uuid &&
                !assigned[i] && !grid_slots_[i].engine && !grid_slots_[i].async_starting && !grid_slots_[i].active_lvsp) {
                assigned[i] = c;
                break;
            }
        }
    }

    //    Pass B: assign remaining new cameras to first free unpinned slot (fallback: free slot whose pin is offline)
    for (const auto* c : discovered) {
        if (is_already_placed(c->stream_id)) continue;
        int chosen = -1;
        for (size_t i = 0; i < kMaxGridSlots; ++i) {
            if (!assigned[i] && !grid_slots_[i].engine && !grid_slots_[i].async_starting && !grid_slots_[i].active_lvsp &&
                state_.pinned_slot_keys[i].empty()) {
                chosen = int(i);
                break;
            }
        }
        if (chosen < 0) {
            for (size_t i = 0; i < kMaxGridSlots; ++i) {
                if (!assigned[i] && !grid_slots_[i].engine && !grid_slots_[i].async_starting && !grid_slots_[i].active_lvsp) {
                    chosen = int(i);
                    break;
                }
            }
        }
        if (chosen >= 0) {
            assigned[size_t(chosen)] = c;
            if (state_.pinned_slot_keys[size_t(chosen)].empty()) {
                state_.pinned_slot_keys[size_t(chosen)] = c->uuid;
                pins_changed = true;
            }
        }
    }

    // 3. Start or refresh each ULLC tile [0..8] asynchronously off the UI thread!
    const uint32_t worker_threads = (discovered.size() >= 5u) ? 2u : 4u;
    const int cur_solo_si = std::clamp(state_.solo_tile_index, 0, int(kMaxGridSlots) - 1);
    for (size_t i = 0; i < kMaxGridSlots; ++i) {
        auto& slot = grid_slots_[i];
        if (!assigned[i]) continue;

        const DiscoveredUllcCamera& cam = *assigned[i];
        if ((slot.engine || slot.async_starting) && slot.stream_id == cam.stream_id) {
            slot.ip        = cam.ip;
            slot.lvsp_port = cam.lvsp_port ? cam.lvsp_port : 5029;
            slot.name      = cam.name;
            slot.os        = cam.os;
            continue;
        }
        if (slot.engine || slot.async_starting) {
            stop_grid_tile(int(i), true);
        }

        const bool is_solo_focus = (state_.view_mode == MonitorViewMode::Solo && !ullc_engine_ && int(i) == cur_solo_si);
        const bool is_vcam_live  = (vcam_mgr_.slot_status(i).active_readers > 0u);
        const bool want_preview  = (!is_solo_focus && !is_vcam_live && is_grid_view_mode(state_.view_mode));

        if (ullc_engine_ && ullc_stream_id_ == cam.stream_id) {
            slot.engine = std::move(ullc_engine_);
            slot.tile_preview_mode = false;
            ullc_stream_id_ = 0;
            ullc_port_ = 0;
            {
                std::lock_guard<std::mutex> lk(ullc_coord_mu_);
                coord_stream_id_ = 0;
                coord_bound_port_ = 0;
                coord_is_primary_ = false;
                coord_rx_packets_ = 0;
                coord_cam_ip_.clear();
            }
            slot.is_ullc       = true;
            slot.active_lvsp   = false;
            slot.key           = cam.uuid;
            slot.uuid          = cam.uuid;
            slot.lvsp_source_id.clear();
            slot.name          = cam.name;
            slot.ip            = cam.ip;
            slot.os            = cam.os;
            slot.codec         = "ULLC-HE";
            slot.lvsp_port     = cam.lvsp_port ? cam.lvsp_port : 5029;
            slot.stream_id     = cam.stream_id;
            slot.fps_prev_seq  = 0;
            slot.fps_prev_ms   = 0;
            slot.measured_fps  = 0.0;

            const auto ust = slot.engine->stats();
            {
                std::lock_guard<std::mutex> lk(ullc_coord_mu_);
                auto& gc         = grid_coord_[i];
                gc.stream_id     = cam.stream_id;
                gc.bound_port    = ust.bound_udp_port;
                gc.is_primary    = ust.is_primary;
                gc.rx_packets    = ust.rx_packets;
                gc.cam_ip        = slot.ip;
                gc.cam_lvsp_port = slot.lvsp_port;
            }
        } else {
            slot.is_ullc           = true;
            slot.active_lvsp       = false;
            slot.key               = cam.uuid;
            slot.uuid              = cam.uuid;
            slot.lvsp_source_id.clear();
            slot.name              = cam.name;
            slot.ip                = cam.ip;
            slot.os                = cam.os;
            slot.codec             = "ULLC-HE";
            slot.lvsp_port         = cam.lvsp_port ? cam.lvsp_port : 5029;
            slot.stream_id         = cam.stream_id;
            slot.tile_preview_mode = want_preview;
            slot.async_starting    = true;
            const uint64_t gen     = ++slot.async_start_gen;

            ullc::UllcD3d11ReceiverConfig ucfg{};
            ucfg.stream_id           = cam.stream_id;
            ucfg.listen_port         = 0;  // 51220..51235 pool (up to 16 simultaneous cameras)
            ucfg.width               = 1920;
            ucfg.visible_height      = 1080;
            ucfg.obs_required_luid   = d3d_adapter_luid_;
            ucfg.is_obs_host         = false;
            ucfg.rans_worker_threads = worker_threads;
            ucfg.tile_preview_mode   = want_preview;  // ARCH-02B V2-04: 960x540 tile preview (< 220 MB VRAM for 9 streams!)
            ucfg.pipeline_profile    = static_cast<uint8_t>(
                state_.pipeline_profile ? LV_PROFILE_BROADCAST_HQ : LV_PROFILE_STAGE_ULL);
            ucfg.output_fp16_surface = !low_spec_multiviewer_ && (state_.pipeline_profile == LV_PROFILE_BROADCAST_HQ);
    if (low_spec_multiviewer_) ucfg.rans_worker_threads = 2u;
            ucfg.compute_slot_hash   = ullc_audit_hash_;

            enqueue_async_task([this, idx = int(i), cam, ucfg, gen]() {
                auto eng = std::make_unique<ullc::UllcD3d11ReceiverEngine>();
                const bool ok = eng->start(ucfg);
                CompletedUllcStart res{};
                res.slot_idx = idx;
                res.gen = gen;
                res.ok = ok;
                res.tile_preview_mode = ucfg.tile_preview_mode;
                res.cam = cam;
                if (ok) res.engine = std::move(eng);
                std::lock_guard<std::mutex> lk(completed_mu_);
                completed_ullc_starts_.push_back(std::move(res));
            });
        }
    }

    // If Solo tile is currently empty or user had a saved selected_ullc_uuid, point solo_tile_index to it
    const int cur_si = std::clamp(state_.solo_tile_index, 0, int(kMaxGridSlots) - 1);
    if (!grid_slots_[size_t(cur_si)].engine && !grid_slots_[size_t(cur_si)].active_lvsp) {
        int pick_idx = -1;
        if (!state_.selected_ullc_uuid.empty()) {
            for (size_t i = 0; i < kMaxGridSlots; ++i) {
                if (grid_slots_[i].engine && grid_slots_[i].uuid == state_.selected_ullc_uuid) {
                    pick_idx = int(i);
                    break;
                }
            }
        }
        if (pick_idx < 0) {
            for (size_t i = 0; i < kMaxGridSlots; ++i) {
                if (grid_slots_[i].engine) {
                    pick_idx = int(i);
                    break;
                }
            }
        }
        if (pick_idx >= 0) {
            state_.solo_tile_index    = pick_idx;
            state_.selected_ullc_uuid = grid_slots_[size_t(pick_idx)].uuid;
        }
    }

    if (pins_changed) save_ui_prefs();
    sync_monitor_tally_states();
}

void MonitorApp::run_lvsp_discovery_worker() {
    LvUllcPcClientHandle* lvsp_client = nullptr;
    uint16_t client_sid = 0;
    std::string client_ip;
    bool prev_primary = false;
    uint64_t solo_applied_prof_rev = 0;

    std::array<LvUllcPcClientHandle*, kMaxGridSlots> grid_lvsp{};
    std::array<uint16_t, kMaxGridSlots> grid_client_sid{};
    std::array<std::string, kMaxGridSlots> grid_client_ip{};
    std::array<bool, kMaxGridSlots> grid_prev_primary{};
    std::array<uint64_t, kMaxGridSlots> grid_applied_prof_rev{};
    std::array<std::chrono::steady_clock::time_point, kMaxGridSlots> grid_last_conn{};
    for (auto& tp : grid_last_conn) tp = std::chrono::steady_clock::now() - std::chrono::seconds(5);
    auto last_disc = std::chrono::steady_clock::now() - std::chrono::seconds(5);
    auto last_conn = std::chrono::steady_clock::now() - std::chrono::seconds(5);

    ullc::UllcSharedTdmaRegistry tdma_reg;
    const bool has_tdma = tdma_reg.open();

    LvTallyArbHandle worker_tally_arb{};
    const bool has_worker_tally_arb = (lv_tally_arb_open(&worker_tally_arb, 1) != 0);
    auto resolve_initial_tally = [&](uint32_t slot_idx) -> uint8_t {
        if (has_worker_tally_arb && worker_tally_arb.view) {
            LvTallyArbShm snap{};
            if (lv_tally_arb_read_snapshot(worker_tally_arb.view, &snap)) {
                const uint8_t eff = lv_tally_arb_resolve_stream(&snap, slot_idx, qpc_now_ns());
                return (eff >= uint8_t(LV_TALLY_PROGRAM)) ? uint8_t(LV_TALLY_PROGRAM)
                                                          : uint8_t(LV_TALLY_PREVIEW);
            }
        }
        return uint8_t(LV_TALLY_PREVIEW);  // Default to Preview (1) when not on OBS Program!
    };

    while (!stop_lvsp_worker_.load(std::memory_order_acquire)) {
        const auto now = std::chrono::steady_clock::now();

        // 1. Flush any pending LVSP_ULLC_STOP & remote camera control requests
        std::vector<PendingStopReq> stops;
        std::vector<PendingCamCtrlReq> cam_ctrls;
        std::vector<PendingColorCtrlReq> color_ctrls;
        uint16_t cur_sid = 0;
        uint16_t cur_port = 0;
        bool cur_primary = false;
        uint64_t cur_rx_pkts = 0;
        std::string cur_ip;
        uint16_t cur_lvsp_port = 5029;
        uint64_t cur_prof_rev = 1;
        int cur_target_fps = 0;
        int cur_target_kbps = 0;
        uint16_t cur_audio_port = 5006;
        std::string cur_pinned_ip;
        {
            std::lock_guard<std::mutex> lk(ullc_coord_mu_);
            stops.swap(pending_stops_);
            cam_ctrls.swap(pending_cam_ctrls_);
            color_ctrls.swap(pending_color_ctrls_);
            cur_sid = coord_stream_id_;
            cur_port = coord_bound_port_;
            cur_primary = coord_is_primary_;
            cur_rx_pkts = coord_rx_packets_;
            cur_ip = coord_cam_ip_;
            cur_lvsp_port = coord_cam_lvsp_port_ ? coord_cam_lvsp_port_ : 5029;
            cur_prof_rev = coord_profile_rev_;
            cur_target_fps = coord_target_fps_;
            cur_target_kbps = coord_target_kbps_;
            cur_audio_port = coord_audio_port_ ? coord_audio_port_ : 5006u;
            cur_pinned_ip = coord_pinned_ip_;
        }

        std::array<GridSlotCoord, kMaxGridSlots> gsnap{};
        {
            std::lock_guard<std::mutex> lk(ullc_coord_mu_);
            gsnap = grid_coord_;
        }
        size_t active_ullc_count = 0;
        for (const auto& gc : gsnap) {
            if (gc.stream_id != 0) ++active_ullc_count;
        }
        // Smart Wi-Fi Multiview Preview budget: when 5..9 cameras share one Wi-Fi AP in Auto Tally mode,
        // scale background Preview tiles to 8..10 Mbps while keeping Solo / VCAM LIVE (PGM) at crisp 35..40 Mbps!
        const uint32_t default_on_air_kbps = (active_ullc_count >= 6u) ? 32000u : 40000u;
        const uint32_t default_pvw_kbps    = (active_ullc_count >= 7u) ? 8000u
                                           : (active_ullc_count >= 5u) ? 10000u : 15000u;
        const uint32_t eff_on_air_kbps = (cur_target_kbps >= 3000) ? uint32_t(cur_target_kbps) : default_on_air_kbps;
        const uint32_t eff_pvw_kbps    = (cur_target_kbps >= 3000) ? uint32_t(cur_target_kbps) : default_pvw_kbps;
        const uint8_t eff_auto_tally   = (cur_target_kbps == 0) ? 1u : 0u;
        const uint32_t eff_fps_u32     = (cur_target_fps >= 15 && cur_target_fps <= 60) ? uint32_t(cur_target_fps) : 0u;

        for (const auto& s : stops) {
            if (!s.ip.empty() && s.stream_id != 0) {
                LV_UllcStopCmd cmd{};
                cmd.stream_id = s.stream_id;
                cmd.reason = 0;
                lv_ullc_pc_client_send_stop_direct(s.ip.c_str(), s.lvsp_port ? s.lvsp_port : 5029, &cmd, 350);
            }
        }
        for (const auto& cc : cam_ctrls) {
            if (!cc.ip.empty()) {
                LV_UllcCameraCtrlCmd wcmd{};
                lv_ullc_camera_ctrl_init(&wcmd);
                wcmd.stream_id = cc.stream_id;
                wcmd.ctrl_seq  = cc.seq;
                if (cc.act.reset_auto) {
                    wcmd.flags = LV_ULLC_CAM_FLAG_RESET_AUTO;
                } else {
                    if (cc.act.lens >= 0 && cc.act.lens <= 3) wcmd.lens = static_cast<uint8_t>(cc.act.lens);
                    if (cc.act.zoom_x100 >= 50 && cc.act.zoom_x100 <= 800) {
                        wcmd.zoom_x100 = static_cast<uint16_t>(cc.act.zoom_x100);
                    }
                    if (cc.act.af_mode >= 1 && cc.act.af_mode <= 3) {
                        wcmd.af_mode = static_cast<uint8_t>(cc.act.af_mode);
                        wcmd.focus_permil = static_cast<uint16_t>(std::clamp(cc.act.focus_permil, 0, 1000));
                    }
                    if (cc.act.ae_lock == 0 || cc.act.ae_lock == 1) {
                        wcmd.ae_lock = static_cast<uint8_t>(cc.act.ae_lock);
                    }
                    if (cc.act.ev_x10 >= -30 && cc.act.ev_x10 <= 30) {
                        wcmd.ev_x10 = static_cast<int16_t>(cc.act.ev_x10);
                    }
                }
                const uint16_t cport = cc.lvsp_port ? cc.lvsp_port : 5029u;
                bool sent_over_open_lvsp = false;
                if (lvsp_client && client_ip == cc.ip && (cc.stream_id == 0 || client_sid == cc.stream_id)) {
                    sent_over_open_lvsp = (lv_ullc_pc_client_send_camera_ctrl(lvsp_client, &wcmd) == 0);
                }
                if (!sent_over_open_lvsp) {
                    for (size_t qi = 0; qi < kMaxGridSlots; ++qi) {
                        if (grid_lvsp[qi] && grid_client_ip[qi] == cc.ip &&
                            (cc.stream_id == 0 || grid_client_sid[qi] == cc.stream_id)) {
                            if (lv_ullc_pc_client_send_camera_ctrl(grid_lvsp[qi], &wcmd) == 0) {
                                sent_over_open_lvsp = true;
                                break;
                            }
                        }
                    }
                }
                if (!sent_over_open_lvsp) {
                    (void)lv_ullc_pc_client_send_camera_ctrl_direct(cc.ip.c_str(), cport, &wcmd, 250);
                }
            }
        }
        for (const auto& colc : color_ctrls) {
            if (colc.ip.empty() || colc.stream_id == 0u) continue;
            const uint16_t cport = colc.lvsp_port ? colc.lvsp_port : 5029u;
            if (colc.query_only) {
                LV_UllcPhysColorTelemetry qst{};
                if (lv_ullc_pc_client_query_phys_color_direct(colc.ip.c_str(), cport, &qst, 220) == 0) {
#if defined(LVM_HAS_COLOR_MATCH)
                    if (color_match_reg_.is_open()) {
                        ullc::UllcStreamPhysFeedback pfb{};
                        pfb.phys_caps_mask    = qst.phys_caps_mask;
                        pfb.limit_flags       = qst.limit_flags;
                        pfb.antibanding_50hz  = qst.antibanding_50hz;
                        pfb.studio_match_role = qst.studio_match_role;
                        pfb.applied_ev_x100   = qst.applied_ev_x100;
                        pfb.applied_wb_kelvin = qst.applied_wb_kelvin;
                        pfb.applied_wb_tint   = qst.applied_wb_tint;
                        pfb.min_ev_x100       = qst.min_ev_x100;
                        pfb.max_ev_x100       = qst.max_ev_x100;
                        pfb.applied_ctrl_seq  = qst.applied_ctrl_seq;
                        pfb.updated_ns        = monotonic_now_ns();
                        color_match_reg_.publish_phys_feedback(colc.stream_id, pfb);
                    }
#endif
                }
                continue;
            }

            bool sent_over_open_lvsp = false;
            if (lvsp_client && client_ip == colc.ip && client_sid == colc.stream_id) {
                sent_over_open_lvsp = (lv_ullc_pc_client_send_color_ctrl(lvsp_client, &colc.cmd) == 0);
            }
            if (!sent_over_open_lvsp) {
                for (size_t qi = 0; qi < kMaxGridSlots; ++qi) {
                    if (grid_lvsp[qi] && grid_client_ip[qi] == colc.ip && grid_client_sid[qi] == colc.stream_id) {
                        if (lv_ullc_pc_client_send_color_ctrl(grid_lvsp[qi], &colc.cmd) == 0) {
                            sent_over_open_lvsp = true;
                            break;
                        }
                    }
                }
            }
            if (!sent_over_open_lvsp) {
                LV_UllcPhysColorTelemetry ack_st{};
                if (lv_ullc_pc_client_send_color_ctrl_direct(colc.ip.c_str(), cport, &colc.cmd, &ack_st, 240) == 0) {
#if defined(LVM_HAS_COLOR_MATCH)
                    if (color_match_reg_.is_open()) {
                        ullc::UllcStreamPhysFeedback pfb{};
                        pfb.phys_caps_mask    = ack_st.phys_caps_mask;
                        pfb.limit_flags       = ack_st.limit_flags;
                        pfb.antibanding_50hz  = ack_st.antibanding_50hz;
                        pfb.studio_match_role = ack_st.studio_match_role;
                        pfb.applied_ev_x100   = ack_st.applied_ev_x100;
                        pfb.applied_wb_kelvin = ack_st.applied_wb_kelvin;
                        pfb.applied_wb_tint   = ack_st.applied_wb_tint;
                        pfb.min_ev_x100       = ack_st.min_ev_x100;
                        pfb.max_ev_x100       = ack_st.max_ev_x100;
                        pfb.applied_ctrl_seq  = ack_st.applied_ctrl_seq;
                        pfb.updated_ns        = monotonic_now_ns();
                        color_match_reg_.publish_phys_feedback(colc.stream_id, pfb);
                    }
#endif
                }
            }
        }

        // 2. Periodic mDNS (`_lanvid._tcp`) + UDP camera discovery (up to 16 cameras)
        if (force_discover_.exchange(false, std::memory_order_acq_rel) ||
            (now - last_disc) >= std::chrono::milliseconds(1600)) {
            last_disc = now;
            LV_DiscoveredCamera raw[16]{};
            const int n = lv_camera_discover(200, raw, 16);
            std::vector<DiscoveredUllcCamera> cams;
            const uint64_t t_ns = qpc_now_ns();
            for (int i = 0; i < n; ++i) {
                if (!raw[i].ip[0]) continue;
                DiscoveredUllcCamera c;
                c.uuid = raw[i].uuid[0] ? raw[i].uuid : raw[i].ip;
                c.name = raw[i].name[0] ? raw[i].name : "LanVid Camera";
                c.ip = raw[i].ip;
                c.lvsp_port = raw[i].lvsp_port ? raw[i].lvsp_port : 5029;
                c.stream_id = raw[i].stream_id ? raw[i].stream_id : lv_ullc_stream_id_from_uuid(c.uuid.c_str());
                c.supports_ullc = (raw[i].supports_ullc != 0);
                c.tally_state = raw[i].tally_state;
                c.os = raw[i].os;
                if (has_tdma && c.stream_id != 0) {
                    const auto asg = tdma_reg.compute_assignment(c.stream_id, t_ns);
                    if (asg.effective_tally == ullc::TallyState::ProgramOnAir) {
                        c.tally_state = 2;
                    } else if (asg.active_count > 0 && c.tally_state == 0) {
                        c.tally_state = 1;
                    }
                }
                cams.push_back(std::move(c));
            }
            if (!cur_pinned_ip.empty()) {
                const bool already_found = std::any_of(cams.begin(), cams.end(), [&](const DiscoveredUllcCamera& ec) {
                    return ec.ip == cur_pinned_ip;
                });
                if (!already_found) {
                    LV_DiscoveredCamera pinned_raw{};
                    if (lv_camera_query_ip(cur_pinned_ip.c_str(), 5029, &pinned_raw, 220) == 0 && pinned_raw.ip[0]) {
                        DiscoveredUllcCamera c;
                        c.uuid = pinned_raw.uuid[0] ? pinned_raw.uuid : pinned_raw.ip;
                        c.name = pinned_raw.name[0] ? pinned_raw.name : "LanVid Camera";
                        c.ip = pinned_raw.ip;
                        c.lvsp_port = pinned_raw.lvsp_port ? pinned_raw.lvsp_port : 5029;
                        c.stream_id = pinned_raw.stream_id ? pinned_raw.stream_id : lv_ullc_stream_id_from_uuid(c.uuid.c_str());
                        c.supports_ullc = (pinned_raw.supports_ullc != 0);
                        c.tally_state = pinned_raw.tally_state;
                        c.os = pinned_raw.os;
                        cams.push_back(std::move(c));
                    }
                }
            }
            std::lock_guard<std::mutex> lk(ullc_coord_mu_);
            worker_discovered_ = std::move(cams);
        }

        // 3. Dedicated CLI-pinned Primary vs Secondary LVSP Control Coordination
        if (cur_sid == 0 || !cur_primary || cur_ip.empty() || cur_port == 0) {
            if (lvsp_client) {
                lv_ullc_pc_client_destroy(lvsp_client);
                lvsp_client = nullptr;
            }
            client_sid = 0;
            client_ip.clear();
            prev_primary = cur_primary;
        } else {
            if (lvsp_client && (client_sid != cur_sid || client_ip != cur_ip)) {
                lv_ullc_pc_client_destroy(lvsp_client);
                lvsp_client = nullptr;
            }
            const bool failover_no_start = (!prev_primary && cur_rx_pkts > 0);
            prev_primary = true;

            if (!lvsp_client && (now - last_conn) >= std::chrono::milliseconds(800)) {
                last_conn = now;
                lvsp_client = lv_ullc_pc_client_create();
                char routed_ip[48]{};
                if (lv_ullc_pc_client_connect_and_get_routed_ip(
                        lvsp_client, cur_ip.c_str(), cur_lvsp_port,
                        routed_ip, sizeof(routed_ip), 600) == 0) {
                    client_sid = cur_sid;
                    client_ip = cur_ip;
                    if (!failover_no_start) {
                        LV_UllcStartCmd scmd{};
                        scmd.stream_id = cur_sid;
                        std::snprintf(scmd.rx_ipv4, sizeof(scmd.rx_ipv4), "%s", routed_ip);
                        scmd.rx_udp_port = cur_port;
                        scmd.rx_audio_port = cur_audio_port;
                        scmd.rx_intercom_port = 5022;
                        scmd.width = 1920;
                        scmd.height = 1080;
                        scmd.fps = eff_fps_u32;
                        scmd.on_air_kbps = eff_on_air_kbps;
                        scmd.preview_kbps = eff_pvw_kbps;
                        scmd.auto_tally_bitrate = eff_auto_tally;
                        scmd.initial_tally = resolve_initial_tally(0u);

                        LV_UllcStartAck ack{};
                        if (lv_ullc_pc_client_send_start(lvsp_client, &scmd, &ack, 800) == 0 && ack.status == 0) {
                            solo_applied_prof_rev = cur_prof_rev;
                            std::lock_guard<std::mutex> lk(ullc_coord_mu_);
                            worker_epoch_id_ = ack.epoch_id ? ack.epoch_id : 1u;
                            worker_hal_p50_us_ = ack.t_hal_p50_us;
                            worker_ctrl_port_ = ack.canonical_ctrl_port;
                            worker_has_epoch_update_ = true;
                        } else {
                            lv_ullc_pc_client_destroy(lvsp_client);
                            lvsp_client = nullptr;
                        }
                    } else {
                        solo_applied_prof_rev = cur_prof_rev;
                    }
                } else {
                    lv_ullc_pc_client_destroy(lvsp_client);
                    lvsp_client = nullptr;
                }
            }

            if (lvsp_client && solo_applied_prof_rev != cur_prof_rev) {
                LV_UllcReconfigCmd rcmd{};
                rcmd.stream_id = cur_sid;
                rcmd.width = 0;
                rcmd.height = 0;
                rcmd.fps = eff_fps_u32;
                rcmd.on_air_kbps = eff_on_air_kbps;
                rcmd.preview_kbps = eff_pvw_kbps;
                rcmd.auto_tally_bitrate = eff_auto_tally;
                if (lv_ullc_pc_client_send_reconfig(lvsp_client, &rcmd) == 0) {
                    solo_applied_prof_rev = cur_prof_rev;
                }
            }

            if (lvsp_client) {
                for (int k = 0; k < 4; ++k) {
                    LV_UllcEpochInfo ep{};
                    const int pr = lv_ullc_pc_client_poll_epoch_info(lvsp_client, &ep);
                    if (pr == 1) {
                        uint8_t bpct = 255u, bchg = 0u;
                        const bool has_bat = (lv_ullc_unpack_battery(ep.reserved, &bpct, &bchg) != 0);
                        std::lock_guard<std::mutex> lk(ullc_coord_mu_);
                        worker_epoch_id_ = ep.epoch_id;
                        worker_tx_frames_ = ep.tx_frames_sent;
                        worker_hal_p50_us_ = ep.t_hal_p50_us;
                        worker_thermal_level_ = ep.thermal_level;
                        if (has_bat) {
                            worker_battery_pct_ = bpct;
                            worker_battery_charging_ = (bchg != 0u);
                        }
                        worker_has_epoch_update_ = true;
                    } else if (pr < 0) {
                        lv_ullc_pc_client_destroy(lvsp_client);
                        lvsp_client = nullptr;
                        break;
                    } else {
                        break;
                    }
                }
                if (lvsp_client) {
                    LV_UllcPhysColorTelemetry cst{};
                    while (lv_ullc_pc_client_poll_phys_color_state(lvsp_client, &cst) == 1) {
#if defined(LVM_HAS_COLOR_MATCH)
                        if (color_match_reg_.is_open() && client_sid != 0u) {
                            ullc::UllcStreamPhysFeedback pfb{};
                            pfb.phys_caps_mask    = cst.phys_caps_mask;
                            pfb.limit_flags       = cst.limit_flags;
                            pfb.antibanding_50hz  = cst.antibanding_50hz;
                            pfb.studio_match_role = cst.studio_match_role;
                            pfb.applied_ev_x100   = cst.applied_ev_x100;
                            pfb.applied_wb_kelvin = cst.applied_wb_kelvin;
                            pfb.applied_wb_tint   = cst.applied_wb_tint;
                            pfb.min_ev_x100       = cst.min_ev_x100;
                            pfb.max_ev_x100       = cst.max_ev_x100;
                            pfb.applied_ctrl_seq  = cst.applied_ctrl_seq;
                            pfb.updated_ns        = monotonic_now_ns();
                            color_match_reg_.publish_phys_feedback(client_sid, pfb);
                        }
#endif
                    }
                }
            }
        }

        // 4. Unified 9-Slot LVSP Primary Control (preserves open TCP handles seamlessly if user swaps slot numbers!)
        {
            std::array<LvUllcPcClientHandle*, kMaxGridSlots> next_lvsp{};
            std::array<uint16_t, kMaxGridSlots> next_sid{};
            std::array<std::string, kMaxGridSlots> next_ip{};
            std::array<bool, kMaxGridSlots> next_prev_pri{};
            std::array<uint64_t, kMaxGridSlots> next_prof_rev{};
            std::array<std::chrono::steady_clock::time_point, kMaxGridSlots> next_conn = grid_last_conn;
            std::array<bool, kMaxGridSlots> claimed{};
            claimed.fill(false);

            for (size_t qi = 0; qi < kMaxGridSlots; ++qi) {
                const auto& gc = gsnap[qi];
                next_prev_pri[qi] = grid_prev_primary[qi];
                if (gc.stream_id == 0 || !gc.is_primary || gc.cam_ip.empty() || gc.bound_port == 0) {
                    continue;
                }
                for (size_t old_i = 0; old_i < kMaxGridSlots; ++old_i) {
                    if (!claimed[old_i] && grid_lvsp[old_i] != nullptr &&
                        grid_client_sid[old_i] == gc.stream_id && grid_client_ip[old_i] == gc.cam_ip) {
                        claimed[old_i]    = true;
                        next_lvsp[qi]     = grid_lvsp[old_i];
                        next_sid[qi]      = grid_client_sid[old_i];
                        next_ip[qi]       = grid_client_ip[old_i];
                        next_prev_pri[qi] = grid_prev_primary[old_i];
                        next_prof_rev[qi] = grid_applied_prof_rev[old_i];
                        next_conn[qi]     = grid_last_conn[old_i];
                        break;
                    }
                }
            }
            for (size_t old_i = 0; old_i < kMaxGridSlots; ++old_i) {
                if (!claimed[old_i] && grid_lvsp[old_i] != nullptr) {
                    lv_ullc_pc_client_destroy(grid_lvsp[old_i]);
                    grid_lvsp[old_i] = nullptr;
                }
            }
            grid_lvsp             = next_lvsp;
            grid_client_sid       = next_sid;
            grid_client_ip        = next_ip;
            grid_prev_primary     = next_prev_pri;
            grid_applied_prof_rev = next_prof_rev;
            grid_last_conn        = next_conn;
        }

        for (size_t qi = 0; qi < kMaxGridSlots; ++qi) {
            const auto& gc = gsnap[qi];
            auto*& qcli = grid_lvsp[qi];
            if (gc.stream_id == 0 || !gc.is_primary || gc.cam_ip.empty() || gc.bound_port == 0) {
                grid_prev_primary[qi] = gc.is_primary;
                std::lock_guard<std::mutex> lk(ullc_coord_mu_);
                grid_coord_[qi].lvsp_connected = false;
                continue;
            }

            const bool q_failover = (!grid_prev_primary[qi] && gc.rx_packets > 0);
            grid_prev_primary[qi] = true;

            if (!qcli && (now - grid_last_conn[qi]) >= std::chrono::milliseconds(700)) {
                grid_last_conn[qi] = now;
                qcli = lv_ullc_pc_client_create();
                char routed_ip[48]{};
                if (lv_ullc_pc_client_connect_and_get_routed_ip(
                        qcli, gc.cam_ip.c_str(), gc.cam_lvsp_port ? gc.cam_lvsp_port : 5029,
                        routed_ip, sizeof(routed_ip), 600) == 0) {
                    grid_client_sid[qi] = gc.stream_id;
                    grid_client_ip[qi]  = gc.cam_ip;
                    if (!q_failover) {
                        LV_UllcStartCmd scmd{};
                        scmd.stream_id = gc.stream_id;
                        std::snprintf(scmd.rx_ipv4, sizeof(scmd.rx_ipv4), "%s", routed_ip);
                        scmd.rx_udp_port = gc.bound_port;
                        scmd.rx_audio_port = cur_audio_port;
                        scmd.rx_intercom_port = 5022;
                        scmd.width = 1920;
                        scmd.height = 1080;
                        scmd.fps = eff_fps_u32;
                        scmd.on_air_kbps = eff_on_air_kbps;
                        scmd.preview_kbps = eff_pvw_kbps;
                        scmd.auto_tally_bitrate = eff_auto_tally;
                        scmd.initial_tally = resolve_initial_tally(uint32_t(qi));

                        LV_UllcStartAck ack{};
                        if (lv_ullc_pc_client_send_start(qcli, &scmd, &ack, 800) == 0 && ack.status == 0) {
                            grid_applied_prof_rev[qi] = cur_prof_rev;
                            std::lock_guard<std::mutex> lk(ullc_coord_mu_);
                            grid_coord_[qi].epoch_id = ack.epoch_id ? ack.epoch_id : 1u;
                            grid_coord_[qi].hal_p50_us = ack.t_hal_p50_us;
                            grid_coord_[qi].ctrl_port = ack.canonical_ctrl_port;
                            grid_coord_[qi].thermal_level = ack.thermal_level;
                            grid_coord_[qi].has_epoch_update = true;
                            grid_coord_[qi].lvsp_connected = true;
                        } else {
                            lv_ullc_pc_client_destroy(qcli);
                            qcli = nullptr;
                        }
                    } else {
                        grid_applied_prof_rev[qi] = cur_prof_rev;
                        std::lock_guard<std::mutex> lk(ullc_coord_mu_);
                        grid_coord_[qi].lvsp_connected = true;
                    }
                } else {
                    lv_ullc_pc_client_destroy(qcli);
                    qcli = nullptr;
                }
            }

            if (qcli && grid_applied_prof_rev[qi] != cur_prof_rev) {
                LV_UllcReconfigCmd rcmd{};
                rcmd.stream_id = gc.stream_id;
                rcmd.width = 0;
                rcmd.height = 0;
                rcmd.fps = eff_fps_u32;
                rcmd.on_air_kbps = eff_on_air_kbps;
                rcmd.preview_kbps = eff_pvw_kbps;
                rcmd.auto_tally_bitrate = eff_auto_tally;
                if (lv_ullc_pc_client_send_reconfig(qcli, &rcmd) == 0) {
                    grid_applied_prof_rev[qi] = cur_prof_rev;
                }
            }

            if (qcli) {
                for (int k = 0; k < 4; ++k) {
                    LV_UllcEpochInfo ep{};
                    const int pr = lv_ullc_pc_client_poll_epoch_info(qcli, &ep);
                    if (pr == 1) {
                        uint8_t bpct = 255u, bchg = 0u;
                        const bool has_bat = (lv_ullc_unpack_battery(ep.reserved, &bpct, &bchg) != 0);
                        std::lock_guard<std::mutex> lk(ullc_coord_mu_);
                        grid_coord_[qi].epoch_id = ep.epoch_id;
                        grid_coord_[qi].tx_frames = ep.tx_frames_sent;
                        grid_coord_[qi].hal_p50_us = ep.t_hal_p50_us;
                        grid_coord_[qi].thermal_level = ep.thermal_level;
                        if (has_bat) {
                            grid_coord_[qi].battery_pct = bpct;
                            grid_coord_[qi].battery_charging = (bchg != 0u);
                        }
                        grid_coord_[qi].has_epoch_update = true;
                    } else if (pr < 0) {
                        lv_ullc_pc_client_destroy(qcli);
                        qcli = nullptr;
                        std::lock_guard<std::mutex> lk(ullc_coord_mu_);
                        grid_coord_[qi].lvsp_connected = false;
                        break;
                    } else {
                        break;
                    }
                }
                if (qcli) {
                    LV_UllcPhysColorTelemetry cst{};
                    while (lv_ullc_pc_client_poll_phys_color_state(qcli, &cst) == 1) {
#if defined(LVM_HAS_COLOR_MATCH)
                        if (color_match_reg_.is_open() && gc.stream_id != 0u) {
                            ullc::UllcStreamPhysFeedback pfb{};
                            pfb.phys_caps_mask    = cst.phys_caps_mask;
                            pfb.limit_flags       = cst.limit_flags;
                            pfb.antibanding_50hz  = cst.antibanding_50hz;
                            pfb.studio_match_role = cst.studio_match_role;
                            pfb.applied_ev_x100   = cst.applied_ev_x100;
                            pfb.applied_wb_kelvin = cst.applied_wb_kelvin;
                            pfb.applied_wb_tint   = cst.applied_wb_tint;
                            pfb.min_ev_x100       = cst.min_ev_x100;
                            pfb.max_ev_x100       = cst.max_ev_x100;
                            pfb.applied_ctrl_seq  = cst.applied_ctrl_seq;
                            pfb.updated_ns        = monotonic_now_ns();
                            color_match_reg_.publish_phys_feedback(gc.stream_id, pfb);
                        }
#endif
                    }
                }
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(40));
    }

    if (lvsp_client) {
        lv_ullc_pc_client_destroy(lvsp_client);
        lvsp_client = nullptr;
    }
    for (auto*& qcli : grid_lvsp) {
        if (qcli) {
            lv_ullc_pc_client_destroy(qcli);
            qcli = nullptr;
        }
    }
    if (has_worker_tally_arb) {
        lv_tally_arb_close(&worker_tally_arb);
    }
}
#endif

void MonitorApp::sync_lvsp_grid_slots() {
    // Collect visible non-shadow online LVSP sources
    std::vector<const LvmSourceInfo*> lvsp_online;
    for (const auto& s : state_.sources) {
        if (!s.online || is_shadowed_by_ullc_camera(s, state_.ullc_cameras)) continue;
        lvsp_online.push_back(&s);
    }

    bool any_vcam_on = false;
    for (size_t i = 0; i < kMaxGridSlots; ++i) {
        if (vcam_mgr_.is_slot_enabled(i)) {
            any_vcam_on = true;
            break;
        }
    }
    const bool need_parallel_lvsp = is_grid_view_mode(state_.view_mode) || any_vcam_on || (lvsp_online.size() > 1u);
    (void)monitor_.set_multiview_enabled(need_parallel_lvsp);

    // 1. Evict offline LVSP entries from grid_slots_[0..8]
    for (size_t i = 0; i < kMaxGridSlots; ++i) {
        auto& sl = grid_slots_[i];
        if (!sl.active_lvsp) continue;
        const LvmSourceInfo* match = nullptr;
        for (const auto* s : lvsp_online) {
            if (make_lvsp_camera_key(*s) == sl.key || sl.lvsp_source_id == s->source_id) {
                match = s;
                break;
            }
        }
        if (!match) {
            grid_tex_[i].clear();
            sl = GridSlotRuntime{};
        } else {
            sl.lvsp_source_id = match->source_id;
            sl.name           = format_source_display_name(*match);
            sl.ip             = match->sender_ip;
            sl.codec          = match->codec[0] ? match->codec : "LVSP";
            if (sl.stream_id == 0u && !sl.key.empty()) {
                sl.stream_id = lv_ullc_stream_id_from_uuid(sl.key.c_str());
            }
        }
    }

    // 2. Place newly online LVSP sources into pinned or first free grid_slots_[0..8]
    bool pins_changed = false;
    for (const auto* s : lvsp_online) {
        const std::string skey = make_lvsp_camera_key(*s);
        bool already = false;
        for (size_t i = 0; i < kMaxGridSlots; ++i) {
            if (grid_slots_[i].active_lvsp && grid_slots_[i].key == skey) {
                already = true;
                break;
            }
        }
        if (already) continue;

        int chosen = -1;
        for (size_t i = 0; i < kMaxGridSlots; ++i) {
            const bool occupied =
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
                (grid_slots_[i].engine != nullptr) ||
#endif
                grid_slots_[i].active_lvsp;
            if (!occupied && state_.pinned_slot_keys[i] == skey) {
                chosen = int(i);
                break;
            }
        }
        if (chosen < 0) {
            for (size_t i = 0; i < kMaxGridSlots; ++i) {
                const bool occupied =
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
                    (grid_slots_[i].engine != nullptr) ||
#endif
                    grid_slots_[i].active_lvsp;
                if (!occupied && state_.pinned_slot_keys[i].empty()) {
                    chosen = int(i);
                    break;
                }
            }
        }
        if (chosen < 0) {
            for (size_t i = 0; i < kMaxGridSlots; ++i) {
                const bool occupied =
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
                    (grid_slots_[i].engine != nullptr) ||
#endif
                    grid_slots_[i].active_lvsp;
                if (!occupied) {
                    chosen = int(i);
                    break;
                }
            }
        }
        if (chosen >= 0) {
            auto& sl          = grid_slots_[size_t(chosen)];
            sl.is_ullc        = false;
            sl.active_lvsp    = true;
            sl.key            = skey;
            sl.lvsp_source_id = s->source_id;
            sl.name           = format_source_display_name(*s);
            sl.ip             = s->sender_ip;
            sl.codec          = s->codec[0] ? s->codec : "LVSP";
            sl.stream_id      = lv_ullc_stream_id_from_uuid(skey.c_str());
            grid_tex_[size_t(chosen)].clear();
            if (state_.pinned_slot_keys[size_t(chosen)].empty()) {
                state_.pinned_slot_keys[size_t(chosen)] = skey;
                pins_changed = true;
            }
        }
    }
    if (pins_changed) save_ui_prefs();
}

void MonitorApp::set_view_mode(MonitorViewMode mode, uint64_t now_ms) {
    if (state_.view_mode == mode) return;
    state_.view_mode = mode;
    if (is_grid_view_mode(mode)) {
        state_.preferred_grid_mode = mode;
    }
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    sync_grid_receivers();
    sync_monitor_tally_states();
#endif
    sync_lvsp_grid_slots();
    if (mode == MonitorViewMode::Grid3x3) {
        state_.show_toast(tr(state_.lang, Str::ToastGrid3x3), now_ms);
    } else if (mode == MonitorViewMode::Grid2x2) {
        state_.show_toast(tr(state_.lang, Str::ToastGrid2x2), now_ms);
    }
    save_ui_prefs();
}

void MonitorApp::toggle_grid_solo(uint64_t now_ms) {
    if (is_grid_view_mode(state_.view_mode)) {
        set_view_mode(MonitorViewMode::Solo, now_ms);
    } else {
        const MonitorViewMode gm = is_grid_view_mode(state_.preferred_grid_mode)
                                       ? state_.preferred_grid_mode
                                       : MonitorViewMode::Grid3x3;
        set_view_mode(gm, now_ms);
    }
}

void MonitorApp::open_grid_tile_solo(int tile_idx, uint64_t now_ms) {
    if (tile_idx < 0 || size_t(tile_idx) >= kMaxGridSlots) return;
    const size_t ti = size_t(tile_idx);
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    if (grid_slots_[ti].engine) {
        state_.solo_tile_index = tile_idx;
        state_.selected_ullc_uuid = grid_slots_[ti].uuid;
        state_.view_mode = MonitorViewMode::Solo;
        if (!grid_slots_[ti].ip.empty()) {
            monitor_.select_pinned_ip(grid_slots_[ti].ip);
        }
        sync_monitor_tally_states();
        state_.show_toast(grid_slots_[ti].name, now_ms);
        save_ui_prefs();
        return;
    }
#endif
    if (grid_slots_[ti].active_lvsp && !grid_slots_[ti].lvsp_source_id.empty()) {
        state_.solo_tile_index = tile_idx;
        state_.view_mode = MonitorViewMode::Solo;
        if (monitor_.select_source(grid_slots_[ti].lvsp_source_id) == LVM_OK) {
            video_tex_.clear();
        }
        state_.show_toast(grid_slots_[ti].name, now_ms);
        save_ui_prefs();
        return;
    }

    // Empty grid slot stays empty if any tile in the 9-slot pool is active
    for (const auto& gs : grid_slots_) {
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
        if (gs.engine) return;
#endif
        if (gs.active_lvsp) return;
    }
    if (ti < state_.ullc_cameras.size()) {
        state_.view_mode = MonitorViewMode::Solo;
        select_ullc_camera(state_.ullc_cameras[ti].uuid, now_ms);
    }
}

void MonitorApp::select_ullc_camera(const std::string& cam_uuid, uint64_t now_ms) {
    if (cam_uuid.empty()) return;
    // Un-stop if user previously turned this camera OFF in Sources
    manually_stopped_keys_.erase(
        std::remove(manually_stopped_keys_.begin(), manually_stopped_keys_.end(), cam_uuid),
        manually_stopped_keys_.end());
    state_.selected_ullc_uuid = cam_uuid;

#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    sync_grid_receivers();
    // Switch instantaneously inside the 9-slot pool (0 ms, 0 reconnect, NEVER stops other streams or Virtual Cameras!)
    for (size_t i = 0; i < kMaxGridSlots; ++i) {
        if (grid_slots_[i].engine && grid_slots_[i].uuid == cam_uuid) {
            state_.solo_tile_index = int(i);
            state_.view_mode = MonitorViewMode::Solo;
            if (!grid_slots_[i].ip.empty()) monitor_.select_pinned_ip(grid_slots_[i].ip);
            sync_monitor_tally_states();
            save_ui_prefs();
            state_.show_toast(grid_slots_[i].name + " (" + grid_slots_[i].ip + ")", now_ms);
            return;
        }
    }
#else
    (void)now_ms;
#endif
}

void MonitorApp::select_lvsp_source_in_pool(const std::string& source_id, uint64_t now_ms) {
    if (monitor_.select_source(source_id) == LVM_OK) {
        video_tex_.clear();
        sync_lvsp_grid_slots();
        for (size_t i = 0; i < kMaxGridSlots; ++i) {
            if (grid_slots_[i].active_lvsp && grid_slots_[i].lvsp_source_id == source_id) {
                state_.solo_tile_index = int(i);
                break;
            }
        }
        state_.view_mode = MonitorViewMode::Solo;
        save_ui_prefs();
        state_.show_toast(tr(state_.lang, Str::ToastSourceSelected), now_ms);
    }
}

void MonitorApp::stop_ullc_camera_by_uuid(const std::string& cam_uuid, uint64_t now_ms) {
    if (cam_uuid.empty()) return;
    if (std::find(manually_stopped_keys_.begin(), manually_stopped_keys_.end(), cam_uuid) ==
        manually_stopped_keys_.end()) {
        manually_stopped_keys_.push_back(cam_uuid);
    }
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    for (size_t i = 0; i < kMaxGridSlots; ++i) {
        if (grid_slots_[i].engine && grid_slots_[i].uuid == cam_uuid) {
            stop_grid_tile(int(i), true);
        }
    }
    if (state_.selected_ullc_uuid == cam_uuid) {
        stop_current_ullc(true);
    }
    sync_monitor_tally_states();
#endif
    if (state_.selected_ullc_uuid == cam_uuid) state_.selected_ullc_uuid.clear();
    (void)now_ms;
}

void MonitorApp::assign_camera_to_slot(const std::string& cam_key, int target_slot, uint64_t now_ms) {
    if (cam_key.empty() || target_slot < 0 || size_t(target_slot) >= kMaxGridSlots) return;
    const size_t dst = size_t(target_slot);

    int src_idx = -1;
    for (size_t i = 0; i < kMaxGridSlots; ++i) {
        if (grid_slots_[i].key == cam_key) {
            src_idx = int(i);
            break;
        }
    }
    if (src_idx == target_slot) {
        state_.pinned_slot_keys[dst] = cam_key;
        save_ui_prefs();
        return;
    }

    // Update persistent slot pins
    for (size_t i = 0; i < kMaxGridSlots; ++i) {
        if (state_.pinned_slot_keys[i] == cam_key && i != dst) {
            state_.pinned_slot_keys[i].clear();
        }
    }
    if (src_idx >= 0) {
        const size_t src = size_t(src_idx);
        const std::string displaced_key = grid_slots_[dst].key.empty()
                                              ? state_.pinned_slot_keys[dst]
                                              : grid_slots_[dst].key;
        state_.pinned_slot_keys[src] = displaced_key;
        state_.pinned_slot_keys[dst] = cam_key;

        // Instant zero-drop live engine & texture swap!
        std::swap(grid_slots_[src], grid_slots_[dst]);
        grid_tex_[src].swap(grid_tex_[dst]);
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
        {
            std::lock_guard<std::mutex> lk(ullc_coord_mu_);
            std::swap(grid_coord_[src], grid_coord_[dst]);
        }
#endif
        if (state_.solo_tile_index == src_idx) state_.solo_tile_index = target_slot;
        else if (state_.solo_tile_index == target_slot) state_.solo_tile_index = src_idx;

        vcam_mgr_.sync_slot_metadata(src, grid_tex_[src].has_frame(), grid_tex_[src].width(),
                                     grid_tex_[src].height(), 60.0f, grid_slots_[src].name,
                                     grid_slots_[src].stream_id);
        vcam_mgr_.sync_slot_metadata(dst, grid_tex_[dst].has_frame(), grid_tex_[dst].width(),
                                     grid_tex_[dst].height(), 60.0f, grid_slots_[dst].name,
                                     grid_slots_[dst].stream_id);
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
        sync_monitor_tally_states();
#endif
    } else {
        state_.pinned_slot_keys[dst] = cam_key;
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
        sync_grid_receivers();
#endif
        sync_lvsp_grid_slots();
    }

    save_ui_prefs();
    char msg[128];
    std::snprintf(msg, sizeof(msg), "%s %d", tr(state_.lang, Str::ToastSlotAssigned), target_slot + 1);
    state_.show_toast(msg, now_ms);
}

void MonitorApp::toggle_slot_vcam(int slot_idx, uint64_t now_ms) {
    if (slot_idx < 0 || size_t(slot_idx) >= kMaxGridSlots) return;
    const size_t si       = size_t(slot_idx);
    const bool next_state = !vcam_mgr_.is_slot_enabled(si);
    const std::string cam_name = !grid_slots_[si].name.empty()
                                     ? grid_slots_[si].name
                                     : state_.grid_tiles[si].name;
    vcam_mgr_.set_slot_enabled(si, next_state, cam_name);
    persisted_vcam_enabled_[si] = next_state;

    const auto vst                    = vcam_mgr_.slot_status(si);
    state_.grid_tiles[si].vcam_enabled     = vst.enabled;
    state_.grid_tiles[si].vcam_readers     = vst.active_readers;
    state_.grid_tiles[si].vcam_device_name = vst.friendly_name;

#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    sync_monitor_tally_states();
#endif
    sync_lvsp_grid_slots();
    save_ui_prefs();

    const std::string msg = std::string(tr(state_.lang, next_state ? Str::ToastVCamEnabled : Str::ToastVCamDisabled)) +
                            ": " + vst.friendly_name;
    state_.show_toast(msg, now_ms);
}

void MonitorApp::set_camera_vcam(const std::string& cam_key, bool enabled, uint64_t now_ms) {
    int slot = find_slot_for_camera_key(cam_key);
    if (slot < 0) {
        // Assign a free slot immediately so this camera gets a dedicated Virtual Camera 1..9
        for (size_t i = 0; i < kMaxGridSlots; ++i) {
            if (grid_slots_[i].key.empty() && state_.pinned_slot_keys[i].empty()) {
                slot = int(i);
                state_.pinned_slot_keys[i] = cam_key;
                break;
            }
        }
        if (slot < 0) slot = 0;
    }
    if (vcam_mgr_.is_slot_enabled(size_t(slot)) != enabled) {
        toggle_slot_vcam(slot, now_ms);
    }
}

void MonitorApp::set_ullc_stream_profile(int target_fps, int target_kbps, uint64_t now_ms) {
    const int clean_fps = (target_fps == 24 || target_fps == 25 || target_fps == 30 ||
                           target_fps == 50 || target_fps == 60)
                              ? target_fps
                              : 0;
    const int clean_kbps = (target_kbps >= 3000 && target_kbps <= 80000) ? target_kbps : 0;
    state_.ullc_target_fps = clean_fps;
    state_.ullc_target_kbps = clean_kbps;
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    {
        std::lock_guard<std::mutex> lk(ullc_coord_mu_);
        coord_target_fps_ = clean_fps;
        coord_target_kbps_ = clean_kbps;
        ++coord_profile_rev_;
    }
#endif
    save_ui_prefs();
    char msg[128];
    char fps_s[32];
    char br_s[32];
    if (clean_fps > 0) std::snprintf(fps_s, sizeof(fps_s), "%d fps", clean_fps);
    else std::snprintf(fps_s, sizeof(fps_s), "%s", state_.lang == UiLang::En ? "Auto FPS" : "Авто FPS");
    if (clean_kbps > 0) std::snprintf(br_s, sizeof(br_s), "%d %s", clean_kbps / 1000, state_.lang == UiLang::En ? "Mbps" : "Мбіт/с");
    else std::snprintf(br_s, sizeof(br_s), "%s", state_.lang == UiLang::En ? "Auto Tally" : "Авто Tally");
    std::snprintf(msg, sizeof(msg), "ULLC-HE: %s · %s", fps_s, br_s);
    state_.show_toast(msg, now_ms);
}

void MonitorApp::send_ullc_camera_ctrl(const RemoteCameraCtrlAction& act, uint64_t now_ms) {
    if (act.reset_auto) {
        state_.cam_ctrl_lens = 0;
        state_.cam_ctrl_zoom = 1.0f;
        state_.cam_ctrl_ev_x10 = 0;
        state_.cam_ctrl_af_locked = false;
        state_.cam_ctrl_ae_locked = false;
    } else {
        if (act.lens >= 0 && act.lens <= 3) {
            state_.cam_ctrl_lens = act.lens;
            if (act.lens == 1) state_.cam_ctrl_zoom = 0.5f;
            else if (act.lens == 2) state_.cam_ctrl_zoom = 5.0f;
            else state_.cam_ctrl_zoom = 1.0f;
        }
        if (act.zoom_x100 >= 50 && act.zoom_x100 <= 800) {
            state_.cam_ctrl_zoom = float(act.zoom_x100) / 100.0f;
        }
        if (act.ev_x10 >= -30 && act.ev_x10 <= 30) state_.cam_ctrl_ev_x10 = act.ev_x10;
        if (act.af_mode == 1) state_.cam_ctrl_af_locked = false;
        else if (act.af_mode == 2 || act.af_mode == 3) state_.cam_ctrl_af_locked = true;
        if (act.ae_lock == 0) state_.cam_ctrl_ae_locked = false;
        else if (act.ae_lock == 1) state_.cam_ctrl_ae_locked = true;
    }

#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    std::string target_ip = active_cam_ip_;
    uint16_t target_port = active_cam_lvsp_port_ ? active_cam_lvsp_port_ : 5029u;
    uint16_t target_sid = ullc_stream_id_;
    if (target_ip.empty() || !ullc_engine_) {
        const int si = std::clamp(state_.solo_tile_index, 0, int(kMaxGridSlots) - 1);
        if (grid_slots_[size_t(si)].engine && !grid_slots_[size_t(si)].ip.empty()) {
            target_ip = grid_slots_[size_t(si)].ip;
            target_port = grid_slots_[size_t(si)].lvsp_port ? grid_slots_[size_t(si)].lvsp_port : 5029u;
            target_sid = grid_slots_[size_t(si)].stream_id;
        }
    }
    if (target_ip.empty() && state_.active_ullc_stream_id != 0) {
        for (const auto& c : state_.ullc_cameras) {
            if (c.stream_id == state_.active_ullc_stream_id) {
                target_ip = c.ip;
                target_port = c.lvsp_port ? c.lvsp_port : 5029u;
                target_sid = c.stream_id;
                break;
            }
        }
    }
    if (target_ip.empty() && !state_.ullc_cameras.empty()) {
        target_ip = state_.ullc_cameras[0].ip;
        target_port = state_.ullc_cameras[0].lvsp_port ? state_.ullc_cameras[0].lvsp_port : 5029u;
        target_sid = state_.ullc_cameras[0].stream_id;
    }
    if (target_ip.empty()) {
        state_.show_toast(state_.lang == UiLang::En ? "No active ULLC camera found"
                                                    : "Активну камеру ULLC не знайдено",
                          now_ms, true);
        return;
    }
    {
        std::lock_guard<std::mutex> lk(ullc_coord_mu_);
        const uint32_t seq = ++cam_ctrl_seq_;
        if (!pending_cam_ctrls_.empty() &&
            pending_cam_ctrls_.back().ip == target_ip &&
            !act.reset_auto && act.lens < 0 && act.af_mode == 0 && act.ae_lock < 0 && act.ev_x10 == -32768 &&
            !pending_cam_ctrls_.back().act.reset_auto &&
            pending_cam_ctrls_.back().act.lens < 0 &&
            pending_cam_ctrls_.back().act.af_mode == 0) {
            pending_cam_ctrls_.back().act.zoom_x100 = act.zoom_x100;
            pending_cam_ctrls_.back().seq = seq;
        } else {
            pending_cam_ctrls_.push_back(PendingCamCtrlReq{target_ip, target_port, target_sid, act, seq});
        }
    }
#else
    (void)now_ms;
#endif
}

void MonitorApp::set_color_match_mode(int mode, uint64_t now_ms) {
    state_.color_match_mode = std::clamp(mode, 0, 3);
#if defined(LVM_HAS_COLOR_MATCH)
    if (color_match_reg_.is_open()) {
        if ((state_.color_match_mode == 1 || state_.color_match_mode == 2) && state_.color_master_stream_id == 0u) {
            for (const auto& gt : state_.grid_tiles) {
                if (gt.assigned && gt.stream_id != 0u) {
                    state_.color_master_stream_id = gt.stream_id;
                    color_match_reg_.set_master_stream_id(gt.stream_id);
                    break;
                }
            }
        }
        color_match_reg_.set_mode(static_cast<ullc::AutoMatchMode>(state_.color_match_mode));
        if (state_.color_match_mode == 1) {
            color_match_reg_.trigger_one_shot();
        }
    }
#endif
    save_ui_prefs();
    const char* m_uk[4] = {"Автоколір вимкнено", "Зведення 1 раз (Match & Lock)...", "Безперервне автозведення активне", "Авто-нормалізація активна"};
    const char* m_en[4] = {"Auto Color Match Off", "One-Shot Match & Lock...", "Continuous Auto Match Active", "Neutral Auto-Match Active"};
    state_.show_toast(state_.lang == UiLang::En ? m_en[state_.color_match_mode] : m_uk[state_.color_match_mode], now_ms);
}

void MonitorApp::set_color_master_stream(uint16_t stream_id, uint64_t now_ms) {
    state_.color_master_stream_id = stream_id;
#if defined(LVM_HAS_COLOR_MATCH)
    if (color_match_reg_.is_open()) {
        color_match_reg_.set_master_stream_id(stream_id);
    }
#endif
    save_ui_prefs();
    std::string cname;
    for (const auto& gt : state_.grid_tiles) {
        if (gt.assigned && gt.stream_id == stream_id) {
            cname = gt.name;
            break;
        }
    }
    if (!cname.empty()) {
        const std::string msg = (state_.lang == UiLang::En ? "Master Reference: ★ " : "Еталонна камера: ★ ") + cname;
        state_.show_toast(msg, now_ms);
    }
}

void MonitorApp::set_color_allow_physical(bool allow, uint64_t now_ms) {
    state_.color_allow_physical = allow;
#if defined(LVM_HAS_COLOR_MATCH)
    if (color_match_reg_.is_open()) {
        color_match_reg_.set_allow_physical_ctrl(allow);
    }
#endif
    save_ui_prefs();
    (void)now_ms;
}

void MonitorApp::trigger_color_oneshot(uint64_t now_ms) {
    state_.color_match_mode = 1;
#if defined(LVM_HAS_COLOR_MATCH)
    if (color_match_reg_.is_open()) {
        if (state_.color_master_stream_id == 0u) {
            for (const auto& gt : state_.grid_tiles) {
                if (gt.assigned && gt.stream_id != 0u) {
                    state_.color_master_stream_id = gt.stream_id;
                    color_match_reg_.set_master_stream_id(gt.stream_id);
                    break;
                }
            }
        }
        color_match_reg_.trigger_one_shot();
    }
#endif
    save_ui_prefs();
    state_.show_toast(state_.lang == UiLang::En ? "Matching all cameras to Master..."
                                                : "Зведення всіх камер під еталон...",
                      now_ms);
}

void MonitorApp::reset_all_color_match(uint64_t now_ms) {
    state_.color_match_mode = 0;
    state_.roi_drag_mode = false;
    for (auto& tr : state_.slot_color_trims) tr = UiStreamColorTrim{};
#if defined(LVM_HAS_COLOR_MATCH)
    if (color_match_reg_.is_open()) {
        color_match_reg_.trigger_reset_all();
    }
#endif
    save_ui_prefs();
    state_.show_toast(state_.lang == UiLang::En ? "All camera color adjustments reset"
                                                : "Усі корекції кольору скинуто в Авто",
                      now_ms);
}

void MonitorApp::update_slot_color_trim(int slot_idx, const UiStreamColorTrim& trim, uint64_t now_ms) {
    if (slot_idx < 0 || size_t(slot_idx) >= kMaxGridSlots) return;
    const size_t si = size_t(slot_idx);
    UiStreamColorTrim clean = trim;
    if (state_.grid_tiles[si].tally_state >= 2u) {
        clean.preview_split = false; // Requirement 2: block Split-Screen on PGM (ON AIR)!
    }
    state_.slot_color_trims[si] = clean;
#if defined(LVM_HAS_COLOR_MATCH)
    const uint16_t sid = grid_slots_[si].stream_id ? grid_slots_[si].stream_id : state_.grid_tiles[si].stream_id;
    if (color_match_reg_.is_open() && sid != 0u) {
        ullc::UllcStreamUserTrim ut{};
        for (int k = 0; k < 4; ++k) ut.roi_rect[k] = clean.roi_rect[k];
        ut.strength        = clean.strength;
        ut.ev_trim         = clean.ev_trim;
        ut.temp_trim       = clean.temp_trim;
        ut.tint_trim       = clean.tint_trim;
        ut.contrast_trim   = clean.contrast_trim;
        ut.saturation_trim = clean.saturation_trim;
        ut.virtual_only    = clean.virtual_only ? 1u : 0u;
        ut.preview_split   = clean.preview_split ? 1u : 0u;
        ut.bypass          = clean.bypass ? 1u : 0u;
        color_match_reg_.write_user_trim(sid, ut);
    }
#endif
    (void)now_ms;
}

void MonitorApp::reset_slot_color_match(int slot_idx, uint64_t now_ms) {
    if (slot_idx < 0 || size_t(slot_idx) >= kMaxGridSlots) return;
    const size_t si = size_t(slot_idx);
    state_.slot_color_trims[si] = UiStreamColorTrim{};
#if defined(LVM_HAS_COLOR_MATCH)
    const uint16_t sid = grid_slots_[si].stream_id ? grid_slots_[si].stream_id : state_.grid_tiles[si].stream_id;
    if (color_match_reg_.is_open() && sid != 0u) {
        color_match_reg_.trigger_reset_camera(sid);
    }
#endif
    state_.show_toast(state_.lang == UiLang::En ? "Camera color reset to Auto"
                                                : "Колір камери скинуто в Авто",
                      now_ms);
}

void MonitorApp::apply_lvsp_color_match_cpu(uint16_t stream_id, bool is_pgm, size_t slot_idx, LvmFrameView& fv) {
#if defined(LVM_HAS_COLOR_MATCH)
    if (!color_match_reg_.is_open() || stream_id == 0u || !fv.data || fv.width < 8 || fv.height < 8) return;
    const bool is_rgba = (fv.pixel_format == LVM_PIXEL_RGBA8888);
    const uint32_t stride = (fv.stride > 0) ? uint32_t(fv.stride) : uint32_t(fv.width * 4);
    const size_t si = std::min(slot_idx, kMaxGridSlots - 1u);

    // 1) Pre-Grade statistics at ~10 Hz (strictly BEFORE apply_studio_color_grade_bgra!)
    if ((lvsp_color_frame_ctr_[si]++ % 6ull) == 0ull) {
        const auto tr = color_match_reg_.read_user_trim(stream_id);
        const auto st = ullc::extract_frame_color_stats_bgra(
            fv.data, uint32_t(fv.width), uint32_t(fv.height), stride,
            tr.roi_rect, fv.frame_seq, monotonic_now_ns(), is_rgba);
        if (st.valid_samples > 0u) {
            color_match_reg_.publish_frame_stats(stream_id, st);
        }
    }

    // 2) Post-stats Virtual Studio Grading (hard-blocking Split-Screen on PGM!)
    const auto gp = color_match_reg_.read_grade_params(stream_id, is_pgm);
    if (gp.enabled == 0u || gp.strength <= 0.0005f) return;

    const size_t row_bytes = size_t(fv.width) * 4u;
    const size_t total_bytes = row_bytes * size_t(fv.height);
    if (lvsp_grade_scratch_.size() < total_bytes) {
        lvsp_grade_scratch_.resize(total_bytes);
    }
    for (int y = 0; y < fv.height; ++y) {
        std::memcpy(lvsp_grade_scratch_.data() + size_t(y) * row_bytes,
                    fv.data + size_t(y) * size_t(stride),
                    row_bytes);
    }
    ullc::apply_studio_color_grade_bgra(
        lvsp_grade_scratch_.data(), uint32_t(fv.width), uint32_t(fv.height),
        uint32_t(row_bytes), gp, is_pgm, is_rgba);
    fv.data   = lvsp_grade_scratch_.data();
    fv.stride = int32_t(row_bytes);
#else
    (void)stream_id;
    (void)is_pgm;
    (void)slot_idx;
    (void)fv;
#endif
}

void MonitorApp::tick_color_match_coordinator(uint64_t now_ms) {
#if defined(LVM_HAS_COLOR_MATCH)
    if (!color_match_reg_.is_open()) return;
    if (now_ms < last_color_solver_ms_ + 100ull && last_color_solver_ms_ != 0ull) return;
    last_color_solver_ms_ = now_ms;

    const uint64_t now_ns = monotonic_now_ns();

    // Register active stream endpoints & PGM tally state into SHM
    uint16_t first_active_sid = 0u;
    bool master_found_online  = false;
    const uint16_t cur_master = color_match_reg_.master_stream_id();
    for (size_t qi = 0; qi < kMaxGridSlots; ++qi) {
        const auto& slot = grid_slots_[qi];
        auto& gt         = state_.grid_tiles[qi];
        if (!gt.assigned || gt.stream_id == 0u) continue;
        if (first_active_sid == 0u) first_active_sid = gt.stream_id;
        if (gt.stream_id == cur_master) master_found_online = true;

        color_match_reg_.register_stream_endpoint(
            gt.stream_id,
            slot.ip.empty() ? nullptr : slot.ip.c_str(),
            slot.lvsp_port ? slot.lvsp_port : 5029u,
            gt.name.c_str());
        color_match_reg_.update_stream_on_air_pgm(gt.stream_id, gt.tally_state >= 2u);

        if (!gt.is_ullc) {
            // Classic LVSP v1 push stream without ULLC control server -> pure 100% virtual GPU/CPU grade
            ullc::UllcStreamPhysFeedback pfb{};
            if (!color_match_reg_.read_phys_feedback(gt.stream_id, pfb) || pfb.phys_caps_mask == 0u) {
                pfb.phys_caps_mask = ullc::kPhysCapReported;
                pfb.updated_ns     = now_ns;
                color_match_reg_.publish_phys_feedback(gt.stream_id, pfb);
            }
        }
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
        else if (!slot.ip.empty()) {
            // If physical capabilities haven't been reported yet (e.g. Secondary reader), probe once every 2.5 s
            ullc::UllcStreamPhysFeedback pfb{};
            const bool have_caps = color_match_reg_.read_phys_feedback(gt.stream_id, pfb) && (pfb.phys_caps_mask != 0u);
            if (!have_caps && now_ms >= last_phys_query_ms_[qi] + 2500ull) {
                last_phys_query_ms_[qi] = now_ms;
                PendingColorCtrlReq qreq{};
                qreq.ip         = slot.ip;
                qreq.lvsp_port  = slot.lvsp_port ? slot.lvsp_port : 5029u;
                qreq.stream_id  = gt.stream_id;
                qreq.query_only = true;
                std::lock_guard<std::mutex> lk(ullc_coord_mu_);
                pending_color_ctrls_.push_back(std::move(qreq));
            }
        }
#endif
    }

    const auto shm_mode = color_match_reg_.mode();
    if ((shm_mode == ullc::AutoMatchMode::OneShotLock || shm_mode == ullc::AutoMatchMode::ContinuousLive) &&
        cur_master == 0u && first_active_sid != 0u) {
        color_match_reg_.set_master_stream_id(first_active_sid);
    }
    (void)master_found_online;

    // Single-leader solver tick (automatically yields if OBS Studio currently holds live leadership!)
    state_.color_is_leader = color_solver_.step_if_leader(color_match_reg_, now_ns);

#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    if (state_.color_is_leader) {
        if (auto* tbl = color_match_reg_.raw()) {
            for (size_t i = 0; i < ullc::UllcColorMatchTableLayout::kMaxStreams; ++i) {
                const uint16_t sid = static_cast<uint16_t>(tbl->entries[i].stream_id.load(std::memory_order_acquire));
                if (sid == 0u) continue;
                ullc::UllcPendingPhysColorCmd pcmd{};
                if (!color_match_reg_.try_pop_pending_phys_cmd(sid, pcmd)) continue;

                char ep_ip[48]{};
                uint16_t ep_port = 5029u;
                if (!color_match_reg_.read_stream_endpoint(sid, ep_ip, sizeof(ep_ip), ep_port) || ep_ip[0] == '\0') {
                    continue;
                }
                PendingColorCtrlReq creq{};
                creq.ip        = ep_ip;
                creq.lvsp_port = ep_port ? ep_port : 5029u;
                creq.stream_id = sid;
                lv_ullc_camera_color_ctrl_init(&creq.cmd);
                creq.cmd.stream_id             = sid;
                creq.cmd.studio_match_role     = pcmd.studio_match_role;
                creq.cmd.ae_lock               = pcmd.ae_lock;
                creq.cmd.wb_mode               = pcmd.wb_mode;
                creq.cmd.flags                 = pcmd.flags;
                creq.cmd.ev_x100               = pcmd.ev_x100;
                creq.cmd.wb_kelvin             = pcmd.wb_kelvin;
                creq.cmd.wb_tint               = pcmd.wb_tint;
                creq.cmd.uvc_brightness_permil = pcmd.uvc_brightness_permil;
                creq.cmd.uvc_contrast_permil   = pcmd.uvc_contrast_permil;
                creq.cmd.uvc_saturation_permil = pcmd.uvc_saturation_permil;
                creq.cmd.uvc_gain_permil       = pcmd.uvc_gain_permil;
                creq.cmd.ctrl_seq              = pcmd.cmd_seq;

                std::lock_guard<std::mutex> lk(ullc_coord_mu_);
                pending_color_ctrls_.push_back(std::move(creq));
            }
        }
    }
#endif

    // Synchronize SHM global & per-tile telemetry back into AppState for real-time UI rendering
    if (const auto* tbl = color_match_reg_.raw()) {
        state_.color_match_mode       = int(color_match_reg_.mode());
        state_.color_master_stream_id = color_match_reg_.master_stream_id();
        state_.color_allow_physical   = color_match_reg_.allow_physical_ctrl();
        state_.color_oneshot_stage    = tbl->one_shot_stage.load(std::memory_order_relaxed);
        state_.color_ref_hold         = (tbl->reference_hold_active.load(std::memory_order_relaxed) != 0u);
    }
    for (size_t qi = 0; qi < kMaxGridSlots; ++qi) {
        auto& gt = state_.grid_tiles[qi];
        if (!gt.assigned || gt.stream_id == 0u) continue;
        gt.is_color_master = (state_.color_match_mode != 3 && gt.stream_id == state_.color_master_stream_id &&
                              state_.color_master_stream_id != 0u);
        const auto gp      = color_match_reg_.read_grade_params(gt.stream_id, gt.tally_state >= 2u);
        gt.color_matched   = (!gt.is_color_master && state_.color_match_mode != 0 && gp.enabled != 0u);

        ullc::UllcStreamPhysFeedback pfb{};
        if (color_match_reg_.read_phys_feedback(gt.stream_id, pfb)) {
            gt.applied_ev_x100  = pfb.applied_ev_x100;
            gt.applied_wb_kelvin = pfb.applied_wb_kelvin;
            gt.phys_caps_mask   = pfb.phys_caps_mask;
            gt.phys_limit_flags = pfb.limit_flags;
        }
        gt.delta_e_ok     = float(color_match_reg_.read_delta_e_x1000(gt.stream_id)) * 0.001f;
        gt.raw_delta_e_ok = float(color_match_reg_.read_raw_delta_e_x1000(gt.stream_id)) * 0.001f;
        const auto ut = color_match_reg_.read_user_trim(gt.stream_id);
        auto& ui_tr = state_.slot_color_trims[qi];
        if (!state_.roi_dragging) {
            for (int k = 0; k < 4; ++k) ui_tr.roi_rect[k] = ut.roi_rect[k];
        }
        ui_tr.strength        = ut.strength;
        ui_tr.ev_trim         = ut.ev_trim;
        ui_tr.temp_trim       = ut.temp_trim;
        ui_tr.tint_trim       = ut.tint_trim;
        ui_tr.contrast_trim   = ut.contrast_trim;
        ui_tr.saturation_trim = ut.saturation_trim;
        ui_tr.virtual_only    = (ut.virtual_only != 0u);
        ui_tr.preview_split   = (gt.tally_state < 2u) && (ut.preview_split != 0u);
        ui_tr.bypass          = (ut.bypass != 0u);
    }
#else
    (void)now_ms;
#endif
}

bool MonitorApp::init(SDL_Window* window, SDL_Renderer* renderer, const AppLaunchOptions& opts) {
    window_ = window;
    renderer_ = renderer;
    disable_config_io_ = opts.disable_config_io;
#if defined(_WIN32)
    {
        DWORD cpus = ::GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
        if (cpus == 0u) {
            SYSTEM_INFO si{};
            ::GetSystemInfo(&si);
            cpus = si.dwNumberOfProcessors;
        }
        MEMORYSTATUSEX ms{};
        ms.dwLength = sizeof(ms);
        uint64_t ram_mb = 0ull;
        if (::GlobalMemoryStatusEx(&ms)) {
            ram_mb = static_cast<uint64_t>(ms.ullTotalPhys / (1024ull * 1024ull));
        }
        low_spec_multiviewer_ = (cpus <= 2u) || (ram_mb > 0ull && ram_mb <= 4608ull);
    }
#endif

    // ARCH-02B: Sovereign Diagnostics Flight Recorder + Crash BlackBox
    if (!opts.allow_ephemeral_port) {
        (void)lv_diag_init("LanVid-Monitor", "3.1.0");
        lv_diag_install_crash_handler();
        state_.flight_diag_enabled = (lv_diag_is_enabled_fast() != 0);
        lv_diag_record(0u, LV_DIAG_DOM_UI, LV_DIAG_EVT_LIFECYCLE, 1, 0);
    }

    // ARCH-02B: Open cross-process Tally Arbitration & ChronoSync SHM
    tally_arb_open_ = (lv_tally_arb_open(&tally_arb_, 1) != 0);
    chronosync_open_ = (lv_chronosync_open(&chronosync_, 1) != 0);

    start_async_lifecycle_worker();

    state_.theme = opts.initial_theme;
    state_.lang = opts.initial_lang;
    state_.tab = opts.initial_tab;
    load_ui_prefs();
    if (opts.disable_config_io) {
        state_.theme = opts.initial_theme;
        state_.lang = opts.initial_lang;
    }
    publish_chronosync_mode_to_shm();

    // Initialize Virtual Camera subsystem (skip OS registry writes during ephemeral/screenshot tests)
    if (!opts.disable_config_io && !opts.allow_ephemeral_port) {
        vcam_mgr_.init();
        state_.vcam_driver_available = vcam_mgr_.driver_available();
        for (size_t i = 0; i < kMaxGridSlots; ++i) {
            if (persisted_vcam_enabled_[i]) {
                vcam_mgr_.set_slot_enabled(i, true);
            }
            const auto vst                    = vcam_mgr_.slot_status(i);
            state_.grid_tiles[i].vcam_enabled     = vst.enabled;
            state_.grid_tiles[i].vcam_readers     = vst.active_readers;
            state_.grid_tiles[i].vcam_device_name = vst.friendly_name;
        }
    } else {
        state_.vcam_driver_available = lvm::vcam::is_virtual_camera_driver_available();
        for (size_t i = 0; i < kMaxGridSlots; ++i) {
            state_.grid_tiles[i].vcam_device_name =
                lvm::vcam::format_virtual_camera_friendly_name(uint32_t(i));
        }
    }

    const float density = window_ ? SDL_GetWindowPixelDensity(window_) : 1.0f;
    fonts_ = load_studio_fonts(density);
    theme_dirty_ = true;

    state_.runtime_info = lvm::Monitor::runtime_info();
    state_.nics = lvm::Monitor::list_network_interfaces(false);
    state_.audio_devices = lvm::Monitor::list_audio_devices();

    LvmConfig cfg = lvm::Monitor::default_config();
    if (!disable_config_io_) {
        lvm_load_config(nullptr, &cfg);
        if (cfg.video_port == 0) {
            cfg.video_port = (cfg.mode == LVM_MODE_DIRECT_RECEIVER) ? 5000 : 5006;
        }
    } else {
        std::snprintf(cfg.config_path, sizeof(cfg.config_path), "none");
    }
    if (opts.allow_ephemeral_port) {
        cfg.allow_ephemeral_port = 1;
        cfg.video_port = opts.override_video_port;
        cfg.tally_port = 0;
        cfg.enable_discovery = 0;
        cfg.enable_mdns = 0;
    } else if (opts.override_video_port != 0) {
        cfg.video_port = opts.override_video_port;
    }
    if (opts.disable_audio) {
        cfg.enable_audio_output = 0;
    }

    if (opts.allow_ephemeral_port) {
        // Ephemeral headless tests inspect bound_video_port() synchronously after init().
        const int rc = monitor_.start(cfg);
        if (rc != LVM_OK) {
            LvmConfig fallback_cfg = cfg;
            fallback_cfg.allow_ephemeral_port = 1;
            fallback_cfg.video_port = 0;
            monitor_.start(fallback_cfg);
        }
        if (is_grid_view_mode(state_.view_mode)) {
            (void)monitor_.set_multiview_enabled(true);
        }
        (void)monitor_.set_pipeline_profile(static_cast<uint8_t>(
            state_.pipeline_profile ? LV_PROFILE_BROADCAST_HQ : LV_PROFILE_STAGE_ULL));
    } else {
        // ARCH-02B V2-05: Launch monitor_.start() off the UI thread so startup never blocks UI!
        const uint8_t init_profile = static_cast<uint8_t>(
            state_.pipeline_profile ? LV_PROFILE_BROADCAST_HQ : LV_PROFILE_STAGE_ULL);
        enqueue_async_task([this, cfg, init_profile]() {
            LvmConfig applied = cfg;
            int rc = monitor_.start(cfg);
            if (rc != LVM_OK) {
                applied.allow_ephemeral_port = 1;
                applied.video_port = 0;
                rc = monitor_.start(applied);
            }
            (void)monitor_.set_pipeline_profile(init_profile);
            CompletedMonitorRestart res{};
            res.ok = (rc == LVM_OK);
            res.applied_cfg = applied;
            res.req_ms = 0;
            std::lock_guard<std::mutex> lk(completed_mu_);
            completed_restarts_.push_back(res);
        });
    }

    state_.config = cfg;
    state_.telemetry = monitor_.telemetry();
    state_.qr_uri = monitor_.connection_qr_uri();
    state_.edit_video_port = int(state_.telemetry.bound_video_port ? state_.telemetry.bound_video_port
                                                                   : cfg.video_port);
    state_.edit_tally_port = int(state_.telemetry.bound_tally_port ? state_.telemetry.bound_tally_port
                                                                   : cfg.tally_port);
    std::snprintf(state_.pin_ip_buf, sizeof(state_.pin_ip_buf), "%s", cfg.pinned_sender_ip);

#if defined(LVM_HAS_COLOR_MATCH)
    if (color_match_reg_.open(opts.allow_ephemeral_port ? "lvm_ephemeral_test" : nullptr)) {
        if (!opts.disable_config_io && !opts.allow_ephemeral_port) {
            // Only seed SHM from Monitor prefs if no active leader is already running (e.g. OBS Studio)
            if (color_match_reg_.raw()->solver_leader_pid.load(std::memory_order_acquire) == 0u) {
                color_match_reg_.set_mode(static_cast<ullc::AutoMatchMode>(state_.color_match_mode));
                if (state_.color_master_stream_id != 0u) {
                    color_match_reg_.set_master_stream_id(state_.color_master_stream_id);
                }
                color_match_reg_.set_allow_physical_ctrl(state_.color_allow_physical);
            }
        }
    }
#endif

#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    ullc_audit_hash_ = opts.ullc_audit_hash;
    if (opts.ullc_stream_id > 0) {
        cli_pinned_ullc_ = true;
        ullc_stream_id_ = opts.ullc_stream_id;
        ullc_port_ = opts.ullc_port;
        ullc_engine_ = std::make_unique<ullc::UllcD3d11ReceiverEngine>();
        ullc::UllcD3d11ReceiverConfig ucfg{};
        ucfg.stream_id = ullc_stream_id_;
        ucfg.listen_port = ullc_port_;
        ucfg.width = 1920;
        ucfg.visible_height = 1080;
        ucfg.obs_required_luid = d3d_adapter_luid_;
        ucfg.is_obs_host = false;
        ucfg.pipeline_profile = static_cast<uint8_t>(
            state_.pipeline_profile ? LV_PROFILE_BROADCAST_HQ : LV_PROFILE_STAGE_ULL);
        ucfg.output_fp16_surface = !low_spec_multiviewer_ && (state_.pipeline_profile == LV_PROFILE_BROADCAST_HQ);
    if (low_spec_multiviewer_) ucfg.rans_worker_threads = 2u;
        ucfg.compute_slot_hash = opts.ullc_audit_hash;
        if (ullc_engine_->start(ucfg)) {
            ullc_engine_->set_obs_tally_state(2u);
            const auto ust = ullc_engine_->stats();
            ullc_port_ = ust.bound_udp_port;
            state_.active_ullc_stream_id = ullc_stream_id_;
            state_.ullc_bound_port = ullc_port_;
            state_.ullc_active = true;
            state_.ullc_is_primary = ust.is_primary;
            state_.telemetry.bound_video_port = ullc_port_;
        }
    } else if (!opts.allow_ephemeral_port) {
        stop_lvsp_worker_.store(false, std::memory_order_release);
        force_discover_.store(true, std::memory_order_release);
        lvsp_worker_thread_ = std::thread([this]() { run_lvsp_discovery_worker(); });
    }
#endif

    if (opts.initial_fullscreen) {
        set_fullscreen(true);
    }
    return true;
}

void MonitorApp::shutdown() {
    if (state_.auto_save_config && !disable_config_io_) {
        monitor_.save_config();
        save_ui_prefs();
    }
    stop_async_lifecycle_worker();
#if defined(LVM_HAS_COLOR_MATCH)
    color_match_reg_.release_leader();
#endif
    vcam_mgr_.shutdown();
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    std::vector<PendingStopReq> final_stops;
    for (size_t i = 0; i < kMaxGridSlots; ++i) {
        auto& slot = grid_slots_[i];
        if (slot.engine) {
            const bool was_last = slot.engine->stop_and_check_last_consumer();
            slot.engine.reset();
            if (!cli_pinned_ullc_ && was_last && slot.stream_id != 0 && !slot.ip.empty()) {
                final_stops.push_back(PendingStopReq{
                    slot.ip, uint16_t(slot.lvsp_port ? slot.lvsp_port : 5029u), slot.stream_id});
            }
        }
        grid_tex_[i].destroy();
    }
    if (ullc_engine_) {
        const bool was_last = ullc_engine_->stop_and_check_last_consumer();
        ullc_engine_.reset();
        if (!cli_pinned_ullc_ && was_last && ullc_stream_id_ != 0 && !active_cam_ip_.empty()) {
            final_stops.push_back(PendingStopReq{
                active_cam_ip_, uint16_t(active_cam_lvsp_port_ ? active_cam_lvsp_port_ : 5029u), ullc_stream_id_});
        }
    }
    stop_lvsp_worker_.store(true, std::memory_order_release);
    if (lvsp_worker_thread_.joinable()) {
        lvsp_worker_thread_.join();
    }
    for (const auto& st : final_stops) {
        LV_UllcStopCmd cmd{};
        cmd.stream_id = st.stream_id;
        cmd.reason = 0;
        lv_ullc_pc_client_send_stop_direct(st.ip.c_str(), st.lvsp_port, &cmd, 350);
    }
#endif
    for (auto& gt : grid_tex_) gt.destroy();
    video_tex_.destroy();
    monitor_.stop();
    if (tally_arb_open_) {
        lv_tally_arb_close(&tally_arb_);
        tally_arb_open_ = false;
    }
    if (chronosync_open_) {
        lv_chronosync_close(&chronosync_);
        chronosync_open_ = false;
    }
    lv_diag_shutdown();
    window_ = nullptr;
    renderer_ = nullptr;
}

void MonitorApp::set_theme(UiThemeMode mode) {
    if (state_.theme != mode) {
        state_.theme = mode;
        theme_dirty_ = true;
        save_ui_prefs();
    }
}

void MonitorApp::set_lang(UiLang lang) {
    if (state_.lang != lang) {
        state_.lang = lang;
        save_ui_prefs();
    }
}

void MonitorApp::set_fullscreen(bool fs) {
    state_.fullscreen = fs;
    if (window_) {
        SDL_SetWindowFullscreen(window_, fs);
    }
}

void MonitorApp::handle_sdl_event(const SDL_Event& ev, uint64_t now_ms) {
    if (ev.type == SDL_EVENT_MOUSE_MOTION || ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
        state_.last_mouse_move_ms = now_ms;
    }
    if (ev.type == SDL_EVENT_DROP_FILE && ev.drop.data && *ev.drop.data) {
        const std::string dropped_utf8(ev.drop.data);
        const std::filesystem::path p = lanvid::fs::utf8_to_path(dropped_utf8);
        std::string ext = lanvid::fs::path_to_utf8(p.extension());
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        if (ext == ".lvmon" || ext == ".json") {
            load_camera_preset_from_path(dropped_utf8, now_ms);
        }
        return;
    }
    if (ev.type == SDL_EVENT_KEY_DOWN && !ImGui::GetIO().WantTextInput) {
        const SDL_Keycode key = ev.key.key;
        const bool mod_cmd = (ev.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;
        const bool mod_shift = (ev.key.mod & SDL_KMOD_SHIFT) != 0;
        if (mod_cmd && key == SDLK_O) {
            open_camera_preset_dialog(now_ms);
            return;
        }
        if (mod_cmd && mod_shift && key == SDLK_S) {
            save_camera_preset_as_dialog(now_ms);
            return;
        }
        if (mod_cmd && !mod_shift && key == SDLK_S) {
            save_snapshot(now_ms);
            return;
        }
        if (key == SDLK_F) {
            set_fullscreen(!state_.fullscreen);
        } else if (key == SDLK_G && !mod_cmd) {
            toggle_grid_solo(now_ms);
        } else if ((key == SDLK_0 || key == SDLK_KP_0) && !mod_cmd) {
            const MonitorViewMode gm = is_grid_view_mode(state_.preferred_grid_mode)
                                           ? state_.preferred_grid_mode
                                           : MonitorViewMode::Grid3x3;
            set_view_mode(gm, now_ms);
        } else if (key == SDLK_ESCAPE) {
            if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
                // no-op: ImGui consumes Escape to dismiss the popup
            } else if (state_.fullscreen) {
                set_fullscreen(false);
            } else if (state_.view_mode == MonitorViewMode::Solo) {
                bool any_grid_sources = !state_.ullc_cameras.empty() || state_.ullc_active;
                if (!any_grid_sources && count_visible_legacy_sources(state_.sources, state_.ullc_cameras) > 1u) {
                    any_grid_sources = true;
                }
                if (any_grid_sources) {
                    const MonitorViewMode gm = is_grid_view_mode(state_.preferred_grid_mode)
                                                   ? state_.preferred_grid_mode
                                                   : MonitorViewMode::Grid3x3;
                    set_view_mode(gm, now_ms);
                }
            }
        } else if (key == SDLK_M) {
            const bool next_m = (state_.config.audio_muted == 0);
            state_.config.audio_muted = next_m ? 1 : 0;
            monitor_.set_audio_mute(next_m);
        } else if (key == SDLK_K) {
            if (!state_.ullc_active) {
                monitor_.request_keyframe();
                state_.show_toast(tr(state_.lang, Str::ToastIdrSent), now_ms);
            }
        } else if (key == SDLK_S && !mod_cmd) {
            save_snapshot(now_ms);
        } else if (mod_cmd && (key == SDLK_EQUALS || key == SDLK_KP_PLUS)) {
            state_.ui_scale = std::clamp(state_.ui_scale + 0.05f, 0.75f, 1.50f);
            theme_dirty_ = true;
            save_ui_prefs();
        } else if (mod_cmd && (key == SDLK_MINUS || key == SDLK_KP_MINUS)) {
            state_.ui_scale = std::clamp(state_.ui_scale - 0.05f, 0.75f, 1.50f);
            theme_dirty_ = true;
            save_ui_prefs();
        } else if (mod_cmd && (key == SDLK_0 || key == SDLK_KP_0)) {
            state_.ui_scale = 1.0f;
            theme_dirty_ = true;
            save_ui_prefs();
        } else {
            int digit_idx = -1;
            if (key >= SDLK_1 && key <= SDLK_9) digit_idx = int(key - SDLK_1);
            else if (key == SDLK_KP_1) digit_idx = 0;
            else if (key == SDLK_KP_2) digit_idx = 1;
            else if (key == SDLK_KP_3) digit_idx = 2;
            else if (key == SDLK_KP_4) digit_idx = 3;
            else if (key == SDLK_KP_5) digit_idx = 4;
            else if (key == SDLK_KP_6) digit_idx = 5;
            else if (key == SDLK_KP_7) digit_idx = 6;
            else if (key == SDLK_KP_8) digit_idx = 7;
            else if (key == SDLK_KP_9) digit_idx = 8;

            if (digit_idx >= 0 && size_t(digit_idx) < kMaxGridSlots) {
                const size_t idx = size_t(digit_idx);
                const bool slot_occupied =
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
                    (grid_slots_[idx].engine != nullptr) ||
#endif
                    grid_slots_[idx].active_lvsp;
                if (slot_occupied || is_grid_view_mode(state_.view_mode)) {
                    open_grid_tile_solo(digit_idx, now_ms);
                } else if (idx < state_.ullc_cameras.size()) {
                    select_ullc_camera(state_.ullc_cameras[idx].uuid, now_ms);
                } else if (idx < state_.sources.size()) {
                    select_lvsp_source_in_pool(state_.sources[idx].source_id, now_ms);
                }
            }
        }
    }
}

void MonitorApp::refresh_backend_state(uint64_t now_ms) {
    while (auto ev = monitor_.poll_event()) {
        if (ev->type == LVM_EVENT_SIGNAL_LOST) {
            state_.last_signal_lost_ms = now_ms;
        }
    }

#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    if (!cli_pinned_ullc_) {
        bool has_ep = false;
        uint8_t ep_id = 0;
        uint8_t ep_therm = 0;
        uint8_t ep_bat = 255;
        bool ep_chg = false;
        uint64_t tx_frames = 0;
        uint32_t hal_us = 0;
        uint16_t cam_ctrl_port = 0;
        std::array<GridSlotCoord, kMaxGridSlots> g_ep{};
        {
            std::lock_guard<std::mutex> lk(ullc_coord_mu_);
            state_.ullc_cameras = worker_discovered_;
            if (worker_has_epoch_update_) {
                has_ep = true;
                ep_id = worker_epoch_id_;
                ep_therm = worker_thermal_level_;
                ep_bat = worker_battery_pct_;
                ep_chg = worker_battery_charging_;
                tx_frames = worker_tx_frames_;
                hal_us = worker_hal_p50_us_;
                cam_ctrl_port = worker_ctrl_port_;
                worker_has_epoch_update_ = false;
            }
            for (size_t qi = 0; qi < kMaxGridSlots; ++qi) {
                g_ep[qi] = grid_coord_[qi];
                grid_coord_[qi].has_epoch_update = false;
            }
        }
        if (ullc_engine_ && has_ep) {
            if (cam_ctrl_port != 0u) ullc_engine_->notify_camera_ctrl_port(cam_ctrl_port);
            const uint32_t w = video_tex_.width() > 0 ? uint32_t(video_tex_.width()) : 1920u;
            const uint32_t h = video_tex_.height() > 0 ? uint32_t(video_tex_.height()) : 1080u;
            ullc_engine_->notify_epoch_info(ep_id, w, h, ep_therm, hal_us);
            if (ep_bat <= 100u) ullc_engine_->notify_battery_status(ep_bat, ep_chg);
            ullc_engine_->notify_lvsp_camera_tx_frames(tx_frames);
            state_.ullc_cam_tx_frames = tx_frames;
        }
        for (size_t qi = 0; qi < kMaxGridSlots; ++qi) {
            auto& slot = grid_slots_[qi];
            if (!slot.engine) continue;
            slot.engine->notify_lvsp_connected(g_ep[qi].lvsp_connected);
            if (g_ep[qi].has_epoch_update) {
                if (g_ep[qi].ctrl_port != 0u) slot.engine->notify_camera_ctrl_port(g_ep[qi].ctrl_port);
                const uint32_t w = grid_tex_[qi].width() > 0 ? uint32_t(grid_tex_[qi].width()) : 1920u;
                const uint32_t h = grid_tex_[qi].height() > 0 ? uint32_t(grid_tex_[qi].height()) : 1080u;
                slot.engine->notify_epoch_info(g_ep[qi].epoch_id, w, h, g_ep[qi].thermal_level, g_ep[qi].hal_p50_us);
                if (g_ep[qi].battery_pct <= 100u) {
                    slot.engine->notify_battery_status(g_ep[qi].battery_pct, g_ep[qi].battery_charging);
                }
                slot.engine->notify_lvsp_camera_tx_frames(g_ep[qi].tx_frames);
            }
        }

        // Always keep the unified 9-slot receiver pool synchronized across Solo, 2x2, 3x3, and Tabs!
        sync_grid_receivers();
    }
#endif

    // Refresh sources, Virtual Camera metadata & telemetry at 4 Hz (250 ms)
    if (now_ms >= state_.last_sample_ms + 250ull || state_.last_sample_ms == 0) {
        state_.last_sample_ms = now_ms;
        const LvmTelemetry raw_tel = monitor_.telemetry();
        state_.telemetry = raw_tel;
        state_.sources = monitor_.list_sources();
        if (state_.qr_uri.empty()) state_.qr_uri = monitor_.connection_qr_uri();

        sync_lvsp_grid_slots();

        uint32_t vcam_live_mask = 0;

#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
        {
            std::lock_guard<std::mutex> lk(ullc_coord_mu_);
            coord_audio_port_ = raw_tel.bound_video_port > 0 ? raw_tel.bound_video_port : 5006u;
            coord_pinned_ip_ = state_.config.pinned_sender_ip;
        }
        auto feed_standalone_audio_vu = [&](ullc::UllcD3d11ReceiverEngine* eng, const std::string& cam_ip) {
            if (!eng || cam_ip.empty()) return;
            for (const auto& src : state_.sources) {
                if (src.online && cam_ip == src.sender_ip && src.audio_peak_dbfs > -119.5f) {
                    const float pk = std::clamp(src.audio_peak_dbfs, -120.0f, 0.0f);
                    const float rms = (pk > -90.0f) ? std::max(-120.0f, pk - 4.5f) : -120.0f;
                    eng->notify_audio_levels(pk, rms);
                    return;
                }
            }
            if (raw_tel.audio_packets > 0 && cam_ip == raw_tel.active_sender_ip) {
                const float pk = std::clamp(std::max(raw_tel.audio_peak_l_dbfs, raw_tel.audio_peak_r_dbfs), -120.0f, 0.0f);
                const float rms = (pk > -90.0f) ? std::max(-120.0f, pk - 4.5f) : -120.0f;
                eng->notify_audio_levels(pk, rms);
            }
        };
        if (ullc_engine_ && ullc_engine_->stats().is_primary) {
            feed_standalone_audio_vu(ullc_engine_.get(), active_cam_ip_);
        }
        for (size_t qi = 0; qi < kMaxGridSlots; ++qi) {
            if (grid_slots_[qi].engine && grid_slots_[qi].engine->stats().is_primary) {
                feed_standalone_audio_vu(grid_slots_[qi].engine.get(), grid_slots_[qi].ip);
            }
        }
        state_.diag_igpu_with_dgpu = ullc::UllcD3d11ReceiverEngine::check_gpu_is_integrated_with_discrete(d3d_adapter_luid_);
        state_.diag_qwave_stopped = ullc::UllcD3d11ReceiverEngine::check_qwave_service_stopped();
#endif

        bool any_ullc_pool_active = false;
        bool any_grid_fw_blocked  = false;

        for (size_t qi = 0; qi < kMaxGridSlots; ++qi) {
            auto& slot = grid_slots_[qi];
            auto& gt   = state_.grid_tiles[qi];
            gt = GridTileState{};

#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
            if (slot.engine) {
                any_ullc_pool_active = true;
                const auto ust = slot.engine->stats();
                gt.assigned           = true;
                gt.is_ullc            = true;
                gt.key                = slot.key;
                gt.uuid               = slot.uuid;
                gt.name               = slot.name;
                gt.ip                 = slot.ip;
                gt.os                 = slot.os;
                gt.codec              = "ULLC-HE";
                gt.stream_id          = slot.stream_id;
                gt.bound_udp_port     = ust.bound_udp_port;
                gt.is_primary         = ust.is_primary;
                gt.has_frame          = grid_tex_[qi].has_frame();
                gt.width              = grid_tex_[qi].has_frame() ? grid_tex_[qi].width() : int(ust.frame_width);
                gt.height             = grid_tex_[qi].has_frame() ? grid_tex_[qi].height() : int(ust.frame_height);
                gt.bitrate_mbps       = float(ust.wire_mbps);
                gt.qdel_p99_ms        = float(ust.qdel_p99_ms);
                gt.thermal_level      = ust.thermal_level;
                gt.battery_pct        = ust.battery_pct;
                gt.battery_charging   = ust.battery_charging;
                gt.audio_peak_dbfs    = ust.audio_peak_dbfs;
                gt.audio_rms_dbfs     = ust.audio_rms_dbfs;
                gt.wifi_rate_scale_pct = ust.wifi_rate_scale_pct;
                gt.wifi_link_grade    = ust.wifi_link_grade;
                gt.firewall_blocked   = ust.firewall_or_isolation_blocked;
                if (gt.firewall_blocked) any_grid_fw_blocked = true;
                if (ust.gpu_is_integrated_with_discrete) state_.diag_igpu_with_dgpu = true;
                if (ust.qwave_service_stopped) state_.diag_qwave_stopped = true;

                uint8_t t_st = ust.effective_tally ? 2u : (ust.obs_tally_state == 1u ? 1u : 0u);
                if (tally_arb_open_ && tally_arb_.view) {
                    LvTallyArbShm arb_snap{};
                    if (lv_tally_arb_read_snapshot(tally_arb_.view, &arb_snap)) {
                        const uint64_t now_ns = monotonic_now_ns();
                        t_st = lv_tally_arb_resolve_stream(&arb_snap, uint32_t(qi), now_ns);
                    }
                }
                gt.tally_state = t_st;

                if (grid_tex_[qi].has_frame()) {
                    const uint64_t cur_seq = grid_tex_[qi].last_seq();
                    if (slot.fps_prev_ms > 0 && now_ms > slot.fps_prev_ms && cur_seq >= slot.fps_prev_seq) {
                        const double dt_s = double(now_ms - slot.fps_prev_ms) / 1000.0;
                        const double inst_fps = double(cur_seq - slot.fps_prev_seq) / dt_s;
                        slot.measured_fps = (slot.measured_fps < 1.0)
                                                ? inst_fps
                                                : (0.7 * slot.measured_fps + 0.3 * inst_fps);
                    }
                    slot.fps_prev_seq = cur_seq;
                    slot.fps_prev_ms = now_ms;
                    if (ust.measured_fps > 1.0) slot.measured_fps = ust.measured_fps;
                    gt.fps = float(slot.measured_fps);
                } else {
                    gt.fps = float(ust.measured_fps);
                }

                {
                    std::lock_guard<std::mutex> lk(ullc_coord_mu_);
                    grid_coord_[qi].stream_id     = slot.stream_id;
                    grid_coord_[qi].bound_port    = ust.bound_udp_port;
                    grid_coord_[qi].is_primary    = ust.is_primary;
                    grid_coord_[qi].rx_packets    = ust.rx_packets;
                    grid_coord_[qi].cam_ip        = slot.ip;
                    grid_coord_[qi].cam_lvsp_port = slot.lvsp_port;
                }
            } else
#endif
            if (slot.active_lvsp) {
                const LvmSourceInfo* ms = nullptr;
                for (const auto& s : state_.sources) {
                    if (s.source_id == slot.lvsp_source_id) {
                        ms = &s;
                        break;
                    }
                }
                gt.assigned       = true;
                gt.is_ullc        = false;
                gt.key            = slot.key;
                gt.lvsp_source_id = slot.lvsp_source_id;
                gt.name           = slot.name;
                gt.ip             = slot.ip;
                gt.codec          = slot.codec;
                gt.stream_id      = slot.stream_id ? slot.stream_id : lv_ullc_stream_id_from_uuid(slot.key.c_str());
                gt.bound_udp_port = raw_tel.bound_video_port;
                gt.is_primary     = true;
                gt.has_frame      = grid_tex_[qi].has_frame();
                gt.width          = grid_tex_[qi].has_frame() ? grid_tex_[qi].width() : (ms ? ms->width : 0);
                gt.height         = grid_tex_[qi].has_frame() ? grid_tex_[qi].height() : (ms ? ms->height : 0);
                gt.fps            = ms ? float(ms->fps) : 0.0f;
                gt.bitrate_mbps   = ms ? float(ms->bitrate_mbps) : 0.0f;
                gt.tally_state    = (state_.view_mode == MonitorViewMode::Solo && int(qi) == state_.solo_tile_index)
                                        ? 2u
                                        : (ms && ms->tally ? ms->tally : 1u);
                if (ms && ms->battery_pct >= 0 && ms->battery_pct <= 100) {
                    gt.battery_pct = uint8_t(ms->battery_pct);
                }
                gt.audio_peak_dbfs = ms ? ms->audio_peak_dbfs : -120.0f;
                gt.audio_rms_dbfs  = (gt.audio_peak_dbfs > -90.0f)
                                         ? std::max(-120.0f, gt.audio_peak_dbfs - 4.5f)
                                         : -120.0f;
            }

            // Synchronize Virtual Camera metadata & capture status for slot `qi`
            vcam_mgr_.sync_slot_metadata(qi, gt.assigned && gt.has_frame, gt.width, gt.height,
                                         gt.fps > 1.0f ? gt.fps : 60.0f, gt.name, gt.stream_id);
            const auto vst      = vcam_mgr_.slot_status(qi);
            gt.vcam_enabled     = vst.enabled;
            gt.vcam_readers     = vst.active_readers;
            gt.vcam_device_name = vst.friendly_name;
            if (vst.active_readers > 0u) {
                vcam_live_mask |= (1u << uint32_t(qi));
            }
        }

        if (vcam_live_mask != prev_vcam_live_mask_) {
            prev_vcam_live_mask_ = vcam_live_mask;
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
            sync_monitor_tally_states();
#endif
        }

#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
        ullc::UllcD3d11ReceiverEngine* active_solo_eng = ullc_engine_.get();
        const VideoTexture* active_solo_tex = &video_tex_;
        uint16_t active_solo_sid = ullc_stream_id_;
        std::string active_solo_name = active_cam_name_;
        if (!active_solo_eng && any_ullc_pool_active) {
            const int si = std::clamp(state_.solo_tile_index, 0, int(kMaxGridSlots) - 1);
            if (grid_slots_[size_t(si)].engine) {
                active_solo_eng  = grid_slots_[size_t(si)].engine.get();
                active_solo_tex  = &grid_tex_[size_t(si)];
                active_solo_sid  = grid_slots_[size_t(si)].stream_id;
                active_solo_name = grid_slots_[size_t(si)].name;
            } else {
                for (size_t i = 0; i < kMaxGridSlots; ++i) {
                    if (grid_slots_[i].engine) {
                        state_.solo_tile_index = int(i);
                        active_solo_eng  = grid_slots_[i].engine.get();
                        active_solo_tex  = &grid_tex_[i];
                        active_solo_sid  = grid_slots_[i].stream_id;
                        active_solo_name = grid_slots_[i].name;
                        break;
                    }
                }
            }
        }

        if (active_solo_eng) {
            const auto ust = active_solo_eng->stats();
            ullc_port_ = ust.bound_udp_port;
            state_.ullc_active = true;
            state_.ullc_is_primary = ust.is_primary;
            state_.ullc_bound_port = ust.bound_udp_port;
            state_.active_ullc_stream_id = active_solo_sid;
            state_.ullc_allow_tearing = d3d_allow_tearing_;
            state_.ullc_firewall_blocked = ust.firewall_or_isolation_blocked || any_grid_fw_blocked;
            state_.ullc_qdel_p99_ms = float(ust.qdel_p99_ms);
            state_.ullc_bitrate_mbps = float(ust.wire_mbps);
            state_.ullc_thermal_level = ust.thermal_level;
            state_.ullc_battery_pct = ust.battery_pct;
            state_.ullc_battery_charging = ust.battery_charging;
            state_.ullc_audio_peak_dbfs = ust.audio_peak_dbfs;
            state_.ullc_audio_rms_dbfs = ust.audio_rms_dbfs;
            state_.ullc_wifi_scale_pct = ust.wifi_rate_scale_pct;
            state_.ullc_wifi_link_grade = ust.wifi_link_grade;
            state_.ullc_tally_state = ust.effective_tally ? 2u : (ust.obs_tally_state == 1u ? 1u : 0u);
            if (tally_arb_open_ && tally_arb_.view) {
                const uint64_t now_ns = monotonic_now_ns();
                const uint32_t solo_slot = ullc_engine_
                                               ? 0u
                                               : uint32_t(std::clamp(state_.solo_tile_index, 0, int(kMaxGridSlots) - 1));
                const uint32_t eff_delay_us =
                    (ust.effective_video_delay_us > 0u)
                        ? ust.effective_video_delay_us
                        : static_cast<uint32_t>(std::clamp(ust.estimated_photon_to_obs_ms * 1000.0, 0.0, 120000.0));
                state_.effective_video_delay_us = eff_delay_us;
                if (active_solo_sid != 0u) {
                    const uint32_t arb_slot = lv_tally_arb_slot_for_stream(tally_arb_.view, active_solo_sid);
                    lv_tally_arb_write_video_delay(
                        tally_arb_.view, arb_slot, eff_delay_us,
                        static_cast<uint8_t>(state_.pipeline_profile ? LV_PROFILE_BROADCAST_HQ : LV_PROFILE_STAGE_ULL),
                        now_ns);
                }
                LvTallyArbShm arb_snap{};
                if (lv_tally_arb_read_snapshot(tally_arb_.view, &arb_snap)) {
                    state_.ullc_tally_state = lv_tally_arb_resolve_stream(&arb_snap, solo_slot, now_ns);
                }
            }

            if (ullc_engine_) {
                std::lock_guard<std::mutex> lk(ullc_coord_mu_);
                coord_stream_id_ = ullc_stream_id_;
                coord_bound_port_ = ust.bound_udp_port;
                coord_is_primary_ = ust.is_primary;
                coord_rx_packets_ = ust.rx_packets;
                coord_cam_ip_ = active_cam_ip_;
                coord_cam_lvsp_port_ = active_cam_lvsp_port_;
            }

            if (active_solo_tex->has_frame()) {
                const uint64_t cur_seq = active_solo_tex->last_seq();
                if (ullc_fps_prev_ms_ > 0 && now_ms > ullc_fps_prev_ms_ && cur_seq >= ullc_fps_prev_seq_) {
                    const double dt_s = double(now_ms - ullc_fps_prev_ms_) / 1000.0;
                    const double inst_fps = double(cur_seq - ullc_fps_prev_seq_) / dt_s;
                    ullc_measured_fps_ = (ullc_measured_fps_ < 1.0)
                                             ? inst_fps
                                             : (0.7 * ullc_measured_fps_ + 0.3 * inst_fps);
                }
                ullc_fps_prev_seq_ = cur_seq;
                ullc_fps_prev_ms_ = now_ms;
                if (ust.measured_fps > 1.0) ullc_measured_fps_ = ust.measured_fps;

                state_.telemetry.state = LVM_STATE_STREAMING;
                state_.telemetry.bound_video_port = ullc_port_;
                state_.telemetry.width = active_solo_tex->width();
                state_.telemetry.height = active_solo_tex->height();
                state_.telemetry.fps = ullc_measured_fps_;
                state_.telemetry.bitrate_mbps = ust.wire_mbps;
                state_.telemetry.frames_total = cur_seq;
                state_.telemetry.frames_delivered = cur_seq;
                state_.telemetry.packets_total = ust.rx_packets;
                state_.telemetry.fec_recovered = ust.fec_recovered_pkts;
                state_.telemetry.latency_p50_ms = ust.last_gpu_recon_us / 1000.0;
                state_.telemetry.effective_playout_ms = 0.0;
                state_.telemetry.playout_delay_ms = 0;
                state_.telemetry.codec_is_hardware = 1;
                std::snprintf(state_.telemetry.codec_name, sizeof(state_.telemetry.codec_name),
                              "%s", ust.is_primary ? "ULLC v12.2 PRI" : "ULLC v12.2 SHM");
                const char* cname = active_solo_name.empty() ? "ULLC Camera" : active_solo_name.c_str();
                std::snprintf(state_.telemetry.active_source_name, sizeof(state_.telemetry.active_source_name),
                              "%s (%s)", cname, ust.effective_tally ? "ON AIR" : "PVW");
            }
        } else if (!cli_pinned_ullc_) {
            state_.ullc_active = false;
            state_.active_ullc_stream_id = 0;
        }
#else
        (void)any_ullc_pool_active;
        (void)any_grid_fw_blocked;
#endif

        const bool glitch = (state_.telemetry.frames_concealed > state_.prev_concealed_frames) ||
                            (state_.telemetry.state == LVM_STATE_SIGNAL_LOST);
        state_.prev_concealed_frames = state_.telemetry.frames_concealed;

        TelemetrySample s{};
        s.bitrate_mbps = float(state_.telemetry.bitrate_mbps);
        const double eff_buf = (state_.telemetry.effective_playout_ms > 0.01)
                                   ? state_.telemetry.effective_playout_ms
                                   : double(state_.telemetry.playout_delay_ms);
        s.latency_ms = float(state_.telemetry.latency_p50_ms + eff_buf);
        s.loss_pct = float(state_.telemetry.packet_loss_pct);
        s.fps = float(state_.telemetry.fps);
        s.glitch = glitch;
        state_.history.push(s);

        // Update Flight Recorder diagnostics UI telemetry
        state_.flight_diag_enabled = (lv_diag_is_enabled_fast() != 0);
        if (auto* st = lv_diag_state(); st && st->mmap_file) {
            state_.flight_diag_events = st->mmap_file->counters.values[LV_DIAG_CTR_EVENTS_RECORDED];
        }
    }

    tick_color_match_coordinator(now_ms);
}

void MonitorApp::restart_with_config(const LvmConfig& next, uint64_t now_ms) {
    video_tex_.clear();
    for (size_t i = 0; i < kMaxGridSlots; ++i) {
        if (grid_slots_[i].active_lvsp) grid_tex_[i].clear();
    }
    const LvmConfig prev_cfg = state_.config;
    // ARCH-02B V2-05: Move monitor_.stop()/start() off the UI thread!
    enqueue_async_task([this, next, prev_cfg, now_ms]() {
        monitor_.stop();
        const int rc = monitor_.start(next);
        CompletedMonitorRestart res{};
        if (rc == LVM_OK) {
            res.ok = true;
            res.applied_cfg = next;
        } else {
            monitor_.start(prev_cfg);
            res.ok = false;
            res.applied_cfg = prev_cfg;
        }
        res.req_ms = now_ms ? now_ms : 1ull;
        std::lock_guard<std::mutex> lk(completed_mu_);
        completed_restarts_.push_back(res);
    });
}

void MonitorApp::save_snapshot(uint64_t now_ms) {
    const std::string path = build_snapshot_path(state_.snapshot_dir);
#if defined(_WIN32)
    if (d3d_dev_ && d3d_ctx_ && active_display_video_texture().save_ppm_d3d11(d3d_dev_, d3d_ctx_, path.c_str())) {
        state_.show_toast(std::string(tr(state_.lang, Str::ToastSnapshotSaved)) + ": " + path, now_ms);
        return;
    }
#endif
    if (monitor_.save_snapshot(path) == LVM_OK) {
        state_.show_toast(std::string(tr(state_.lang, Str::ToastSnapshotSaved)) + ": " + path, now_ms);
    } else {
        state_.show_toast(tr(state_.lang, Str::ToastSnapshotFailed), now_ms, true);
    }
}

void MonitorApp::render_toast(uint64_t now_ms, const StudioPalette& pal) {
    if (state_.toast_text.empty() || now_ms >= state_.toast_until_ms) return;
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    const ImVec2 tsz = ImGui::CalcTextSize(state_.toast_text.c_str());
    const float w = std::min(disp.x - 40.0f, tsz.x + 28.0f);
    const float h = 34.0f;
    const ImVec2 p0((disp.x - w) * 0.5f, disp.y - h - 22.0f);
    const ImVec2 p1(p0.x + w, p0.y + h);

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImVec4 bg = state_.toast_is_error ? pal.accent_red_bg : pal.bg_card;
    const ImVec4 br = state_.toast_is_error ? pal.accent_red : pal.accent_blue;
    dl->AddRectFilled(p0, p1, to_u32(bg), 10.0f);
    dl->AddRect(p0, p1, to_u32(br), 10.0f);
    dl->AddText(ImVec2(p0.x + 14.0f, p0.y + (h - tsz.y) * 0.5f),
                to_u32(pal.text_primary), state_.toast_text.c_str());
}

void MonitorApp::tick_and_render(uint64_t now_ms) {
    lv_diag_ui_heartbeat();
    drain_async_completions(now_ms);

    // ARCH-02B V3-02: Compute ChronoSync group playout horizon (Genlock Studio Sync vs Ultra-Low Solo)
    uint64_t target_horizon_qpc_ns = 0ull;
    if (chronosync_open_ && chronosync_.view) {
        LvChronoSyncShm cs_snap{};
        if (lv_chronosync_read_snapshot(chronosync_.view, &cs_snap)) {
            const uint64_t now_qpc = monotonic_now_ns();
            const uint64_t h_ns = lv_chronosync_effective_horizon_ns(&cs_snap, now_qpc);
            state_.chronosync_horizon_ms = float(double(h_ns) / 1e6);
            if (state_.chronosync_mode == int(LV_CHRONOSYNC_MODE_GENLOCK) && h_ns > 0ull && now_qpc > h_ns) {
                target_horizon_qpc_ns = now_qpc - h_ns;
            }
        }
    }

#if defined(_WIN32)
    if (d3d_dev_ && d3d_ctx_) {
        bool any_pool_updated = false;
        for (size_t qi = 0; qi < kMaxGridSlots; ++qi) {
            if (low_spec_multiviewer_) {
                const bool is_solo = (state_.solo_tile_index == int(qi));
                const bool is_active_tally = (state_.grid_tiles[qi].tally_state > 0u);
                const bool vcam_on = state_.grid_tiles[qi].vcam_enabled;
                // Lightweight Multiviewer Mode (<= 2 cores / <= 4.5 GB RAM): throttle inactive tiles to ~5 Hz.
                if (!is_solo && !is_active_tally && !vcam_on &&
                    grid_last_refresh_ms_[qi] != 0ull && now_ms < grid_last_refresh_ms_[qi] + 200ull) {
                    continue;
                }
            }
#if defined(LVM_HAS_ULLC_D3D11)
            if (grid_slots_[qi].engine) {
                ullc::UllcSharedGpuSlot slot_desc{};
                if (grid_tex_[qi].update_ullc_d3d11(d3d_dev_, *grid_slots_[qi].engine, &slot_desc,
                                                    target_horizon_qpc_ns)) {
                    any_pool_updated = true;
                    grid_last_refresh_ms_[qi] = now_ms;
                }
                vcam_mgr_.maybe_export_d3d11_frame(qi, grid_tex_[qi], slot_desc.capture_ts_ns);
                continue;
            }
#endif
            if (grid_slots_[qi].active_lvsp && !grid_slots_[qi].lvsp_source_id.empty()) {
                uint64_t lvsp_cap_ns = 0ull;
                auto sf = monitor_.acquire_source_frame(grid_slots_[qi].lvsp_source_id, grid_tex_[qi].last_seq());
                if (sf) {
                    LvmFrameView fv = sf.view();
                    lvsp_cap_ns = (fv.captured_steady_us > 0ull) ? (fv.captured_steady_us * 1000ull) : 0ull;
                    const uint16_t lsid = grid_slots_[qi].stream_id
                                              ? grid_slots_[qi].stream_id
                                              : lv_ullc_stream_id_from_uuid(grid_slots_[qi].key.c_str());
                    const bool is_pgm = (state_.grid_tiles[qi].tally_state >= 2u);
                    apply_lvsp_color_match_cpu(lsid, is_pgm, qi, fv);
                    if (grid_tex_[qi].upload_frame_view_d3d11(d3d_dev_, d3d_ctx_, fv)) {
                        any_pool_updated = true;
                        grid_last_refresh_ms_[qi] = now_ms;
                    }
                }
                vcam_mgr_.maybe_export_d3d11_frame(qi, grid_tex_[qi], lvsp_cap_ns);
            }
        }
#if defined(LVM_HAS_ULLC_D3D11)
        if (ullc_engine_) {
            ullc::UllcSharedGpuSlot slot_desc{};
            if (video_tex_.update_ullc_d3d11(d3d_dev_, *ullc_engine_, &slot_desc,
                                             target_horizon_qpc_ns)) {
                any_pool_updated = true;
            }
            vcam_mgr_.maybe_export_d3d11_frame(0, video_tex_, slot_desc.capture_ts_ns);
            if (video_tex_.has_frame()) {
                state_.telemetry.state = LVM_STATE_STREAMING;
                state_.telemetry.width = video_tex_.width();
                state_.telemetry.height = video_tex_.height();
            }
        } else
#endif
        if (!state_.ullc_active) {
            (void)any_pool_updated;
            video_tex_.update_d3d11(d3d_dev_, d3d_ctx_, monitor_);
        }
    } else
#endif
    {
        for (size_t qi = 0; qi < kMaxGridSlots; ++qi) {
            if (grid_slots_[qi].active_lvsp && !grid_slots_[qi].lvsp_source_id.empty()) {
                auto sf = monitor_.acquire_source_frame(grid_slots_[qi].lvsp_source_id,
                                                        grid_tex_[qi].last_seq());
                if (sf) {
                    LvmFrameView fv = sf.view();
                    const uint16_t lsid = grid_slots_[qi].stream_id
                                              ? grid_slots_[qi].stream_id
                                              : lv_ullc_stream_id_from_uuid(grid_slots_[qi].key.c_str());
                    const bool is_pgm = (state_.grid_tiles[qi].tally_state >= 2u);
                    apply_lvsp_color_match_cpu(lsid, is_pgm, qi, fv);
                    grid_tex_[qi].upload_frame_view(renderer_, fv);
                    vcam_mgr_.maybe_export_cpu_frame(
                        qi, fv.data, fv.width, fv.height, fv.stride,
                        fv.pixel_format == LVM_PIXEL_RGBA8888, fv.frame_seq);
                }
            }
        }
        video_tex_.update(renderer_, monitor_);
    }

    refresh_backend_state(now_ms);

    const StudioPalette& pal = get_palette(state_.theme);
    if (theme_dirty_) {
        apply_imgui_theme(pal, state_.ui_scale);
        ImGui::GetIO().FontGlobalScale = state_.ui_scale;
        theme_dirty_ = false;
    }

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);

    const ImGuiWindowFlags root_flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoBringToFrontOnFocus |
                                        ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_NoScrollbar |
                                        ImGuiWindowFlags_NoScrollWithMouse;

    ImGui::PushStyleColor(ImGuiCol_WindowBg, pal.bg_canvas);
    ImGui::Begin("##LanVidMonitorRoot", nullptr, root_flags);
    ImGui::PopStyleColor();

    bool any_live_tex = video_tex_.has_frame();
    for (const auto& gt : grid_tex_) {
        if (gt.has_frame()) any_live_tex = true;
    }
    const bool any_popup_open = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
    const bool mouse_idle_hide = state_.ullc_active && any_live_tex &&
                                 state_.tab == ActiveTab::Monitor && !state_.hud_pinned &&
                                 !any_popup_open &&
                                 (now_ms > state_.last_mouse_move_ms + 2500ull);

    if (!state_.fullscreen && !mouse_idle_hide) {
        TopBarCallbacks tcbs;
        tcbs.on_tab_changed = [&](ActiveTab t) { state_.tab = t; };
        tcbs.on_scale_changed = [&](float s) {
            state_.ui_scale = std::clamp(s, 0.75f, 1.50f);
            theme_dirty_ = true;
            save_ui_prefs();
        };
        tcbs.on_toggle_fullscreen = [&]() { set_fullscreen(!state_.fullscreen); };
        tcbs.on_toggle_theme = [&]() {
            set_theme(state_.theme == UiThemeMode::Dark ? UiThemeMode::Light : UiThemeMode::Dark);
        };
        tcbs.on_lang_changed = [&](UiLang l) { set_lang(l); };
        tcbs.on_hud_pin_changed = [&]() { save_ui_prefs(); };
        tcbs.on_save_config = [&]() {
            monitor_.save_config();
            save_ui_prefs();
            state_.show_toast(tr(state_.lang, Str::ToastConfigSaved), now_ms);
        };
        tcbs.on_save_snapshot = [&]() { save_snapshot(now_ms); };
        tcbs.on_open_snapshot_dir = [&]() { open_snapshot_folder(now_ms); };
        tcbs.on_pick_snapshot_dir = [&]() { pick_snapshot_folder(now_ms); };
        tcbs.on_open_camera_preset = [&]() { open_camera_preset_dialog(now_ms); };
        tcbs.on_save_camera_preset_as = [&]() { save_camera_preset_as_dialog(now_ms); };
        tcbs.on_export_diagnostics = [&]() { export_diagnostics_file(now_ms); };
        render_top_bar(state_, pal, fonts_, tcbs);
    }

    if (state_.tab == ActiveTab::Monitor || state_.fullscreen) {
        MonitorViewCallbacks mcbs;
        mcbs.on_select_source = [&](const std::string& sid) {
            select_lvsp_source_in_pool(sid, now_ms);
        };
        mcbs.on_select_ullc_camera = [&](const std::string& cam_uuid) {
            select_ullc_camera(cam_uuid, now_ms);
        };
        mcbs.on_open_tile_solo = [&](int tile_idx) {
            open_grid_tile_solo(tile_idx, now_ms);
        };
        mcbs.on_set_view_mode = [&](MonitorViewMode mode) {
            set_view_mode(mode, now_ms);
        };
        mcbs.on_toggle_tile_vcam = [&](int tile_idx) {
            toggle_slot_vcam(tile_idx, now_ms);
        };
        mcbs.on_toggle_solo_vcam = [&]() {
            const int si = std::clamp(state_.solo_tile_index, 0, int(kMaxGridSlots) - 1);
            toggle_slot_vcam(si, now_ms);
        };
        mcbs.on_set_ullc_profile = [&](int target_fps, int target_kbps) {
            set_ullc_stream_profile(target_fps, target_kbps, now_ms);
        };
        mcbs.on_camera_ctrl = [&](const RemoteCameraCtrlAction& act) {
            send_ullc_camera_ctrl(act, now_ms);
        };
        mcbs.on_set_color_match_mode = [&](int mode) {
            set_color_match_mode(mode, now_ms);
        };
        mcbs.on_set_color_master = [&](uint16_t sid) {
            set_color_master_stream(sid, now_ms);
        };
        mcbs.on_set_color_allow_phys = [&](bool allow) {
            set_color_allow_physical(allow, now_ms);
        };
        mcbs.on_trigger_color_oneshot = [&]() {
            trigger_color_oneshot(now_ms);
        };
        mcbs.on_reset_all_color_match = [&]() {
            reset_all_color_match(now_ms);
        };
        mcbs.on_update_slot_color_trim = [&](int slot_idx, const UiStreamColorTrim& tr) {
            update_slot_color_trim(slot_idx, tr, now_ms);
        };
        mcbs.on_reset_slot_color_match = [&](int slot_idx) {
            reset_slot_color_match(slot_idx, now_ms);
        };
        mcbs.on_refresh_ullc_cameras = [&]() {
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
            force_discover_.store(true, std::memory_order_release);
#endif
        };
        mcbs.on_request_idr = [&]() {
            monitor_.request_keyframe();
            state_.show_toast(tr(state_.lang, Str::ToastIdrSent), now_ms);
        };
        mcbs.on_save_snapshot = [&]() { save_snapshot(now_ms); };
        mcbs.on_toggle_fullscreen = [&]() { set_fullscreen(!state_.fullscreen); };
        mcbs.on_open_sources_tab = [&]() { state_.tab = ActiveTab::Sources; };
        mcbs.on_copy_address = [&]() {
            SDL_SetClipboardText(state_.qr_uri.c_str());
            state_.show_toast(tr(state_.lang, Str::ToastCopiedClipboard), now_ms);
        };
        mcbs.on_volume_changed = [&](float v) {
            state_.config.audio_volume = v;
            monitor_.set_audio_volume(v);
        };
        mcbs.on_mute_changed = [&](bool m) {
            state_.config.audio_muted = m ? 1 : 0;
            monitor_.set_audio_mute(m);
        };
        mcbs.on_audio_device_changed = [&](const std::string& id) {
            std::snprintf(state_.config.audio_device_id, sizeof(state_.config.audio_device_id),
                          "%s", id.c_str());
            monitor_.set_audio_device(id);
        };

        std::array<const VideoTexture*, kMaxGridSlots> grid_ptrs{};
        for (size_t i = 0; i < kMaxGridSlots; ++i) grid_ptrs[i] = &grid_tex_[i];

        const VideoTexture* solo_tex_ptr = &video_tex_;
        const int si = std::clamp(state_.solo_tile_index, 0, int(kMaxGridSlots) - 1);
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
        if (!ullc_engine_) {
            if (grid_slots_[size_t(si)].engine) {
                solo_tex_ptr = &grid_tex_[size_t(si)];
            } else if (grid_slots_[size_t(si)].active_lvsp && grid_tex_[size_t(si)].has_frame()) {
                solo_tex_ptr = &grid_tex_[size_t(si)];
            }
        }
#else
        if (grid_slots_[size_t(si)].active_lvsp && grid_tex_[size_t(si)].has_frame()) {
            solo_tex_ptr = &grid_tex_[size_t(si)];
        }
#endif
        render_monitor_view(state_, *solo_tex_ptr, grid_ptrs, now_ms, pal, fonts_, mcbs);
    } else if (state_.tab == ActiveTab::Sources) {
        SourcesViewCallbacks scbs;
        scbs.on_select_source = [&](const std::string& sid) {
            select_lvsp_source_in_pool(sid, now_ms);
        };
        scbs.on_select_ullc_camera = [&](const std::string& cam_uuid) {
            select_ullc_camera(cam_uuid, now_ms);
        };
        scbs.on_stop_ullc_camera = [&](const std::string& cam_uuid) {
            stop_ullc_camera_by_uuid(cam_uuid, now_ms);
        };
        scbs.on_assign_camera_slot = [&](const std::string& cam_key, int target_slot) {
            assign_camera_to_slot(cam_key, target_slot, now_ms);
        };
        scbs.on_set_camera_vcam = [&](const std::string& cam_key, bool enabled) {
            set_camera_vcam(cam_key, enabled, now_ms);
        };
        scbs.on_clear_selection = [&]() {
            monitor_.clear_selection();
            video_tex_.clear();
        };
        scbs.on_pin_ip = [&](const std::string& ip) {
            std::snprintf(state_.config.pinned_sender_ip, sizeof(state_.config.pinned_sender_ip),
                          "%s", ip.c_str());
            if (ip.empty()) monitor_.clear_selection();
            else monitor_.select_pinned_ip(ip);
            state_.show_toast(tr(state_.lang, Str::ToastSettingsApplied), now_ms);
        };
        scbs.on_request_idr = [&]() {
            monitor_.request_keyframe();
            state_.show_toast(tr(state_.lang, Str::ToastIdrSent), now_ms);
        };
        scbs.on_refresh_scan = [&]() {
            state_.nics = lvm::Monitor::list_network_interfaces(false);
            state_.sources = monitor_.list_sources();
            state_.qr_uri = monitor_.connection_qr_uri();
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
            force_discover_.store(true, std::memory_order_release);
#endif
        };
        scbs.on_copy_address = [&]() {
            SDL_SetClipboardText(state_.qr_uri.c_str());
            state_.show_toast(tr(state_.lang, Str::ToastCopiedClipboard), now_ms);
        };
        scbs.on_apply_manual_connect = [&](LvmMode mode, uint16_t port, const std::string& pin_ip) {
            LvmConfig next = state_.config;
            next.mode = int32_t(mode);
            next.video_port = port;
            std::snprintf(next.pinned_sender_ip, sizeof(next.pinned_sender_ip), "%s", pin_ip.c_str());
            restart_with_config(next, now_ms);
        };
        scbs.on_switch_to_monitor_tab = [&]() { state_.tab = ActiveTab::Monitor; };
        render_sources_view(state_, pal, fonts_, scbs);
    } else {
        TelemetryViewCallbacks tcbs;
        tcbs.on_request_idr = [&]() {
            monitor_.request_keyframe();
            state_.show_toast(tr(state_.lang, Str::ToastIdrSent), now_ms);
        };
        tcbs.on_reset_counters = [&]() {
            state_.history.reset();
            state_.base_packets_total = state_.telemetry.packets_total;
            state_.base_fec_recovered = state_.telemetry.fec_recovered;
            state_.base_frames_concealed = state_.telemetry.frames_concealed;
            state_.base_frames_delivered = state_.telemetry.frames_delivered;
            state_.show_toast(tr(state_.lang, Str::ToastCountersReset), now_ms);
        };
        tcbs.on_volume_changed = [&](float v) {
            state_.config.audio_volume = v;
            monitor_.set_audio_volume(v);
        };
        tcbs.on_mute_changed = [&](bool m) {
            state_.config.audio_muted = m ? 1 : 0;
            monitor_.set_audio_mute(m);
        };
        tcbs.on_audio_device_changed = [&](const std::string& id) {
            std::snprintf(state_.config.audio_device_id, sizeof(state_.config.audio_device_id),
                          "%s", id.c_str());
            monitor_.set_audio_device(id);
            if (state_.auto_save_config && !disable_config_io_) monitor_.save_config();
        };
        tcbs.on_playout_changed = [&](uint32_t ms, bool fixed) {
            state_.config.playout_delay_ms = ms;
            state_.config.playout_fixed_mode = fixed ? 1 : 0;
            monitor_.set_playout_delay(ms, fixed);
            if (state_.auto_save_config && !disable_config_io_) monitor_.save_config();
        };
        tcbs.on_concealment_changed = [&](LvmConcealmentMode m) {
            state_.config.conceal_mode = int32_t(m);
            monitor_.set_concealment_mode(m);
            if (state_.auto_save_config && !disable_config_io_) monitor_.save_config();
        };
        tcbs.on_restart_with_config = [&](const LvmConfig& next) {
            restart_with_config(next, now_ms);
        };
        tcbs.on_save_config = [&]() {
            monitor_.save_config();
            save_ui_prefs();
            state_.show_toast(tr(state_.lang, Str::ToastConfigSaved), now_ms);
        };
        tcbs.on_chronosync_mode_changed = [&](int mode) {
            set_chronosync_mode(mode, now_ms);
        };
        tcbs.on_pipeline_profile_changed = [&](int prof) {
            set_pipeline_profile(prof, now_ms);
        };
        tcbs.on_gimbal_tripod_changed = [&](bool en) {
            set_gimbal_tripod_no_eis(en, now_ms);
        };
        tcbs.on_diag_toggle = [&](bool enabled) {
            lv_diag_set_policy_enabled(enabled ? 1 : 0);
            state_.flight_diag_enabled = (lv_diag_is_enabled_fast() != 0);
            state_.show_toast(state_.flight_diag_enabled
                                  ? (state_.lang == UiLang::Uk ? "Діагностику увімкнено" : "Diagnostics enabled")
                                  : (state_.lang == UiLang::Uk ? "Діагностику вимкнено" : "Diagnostics disabled"),
                              now_ms);
        };
        tcbs.on_image_profile_changed = [&](int prof) {
            set_image_profile(prof, now_ms);
        };
        tcbs.on_diag_export = [&]() {
            export_diagnostics_file(now_ms);
        };
        tcbs.on_collect_studio_bundle = [&]() {
            collect_studio_diagnostics_bundle(now_ms);
        };
        tcbs.on_pick_snapshot_dir = [&]() {
            pick_snapshot_folder(now_ms);
        };
        tcbs.on_open_snapshot_dir = [&]() {
            open_snapshot_folder(now_ms);
        };
        render_telemetry_view(state_, pal, fonts_, tcbs);
    }

    ImGui::End();
    render_toast(now_ms, pal);
}

}  // namespace lvm::ui
