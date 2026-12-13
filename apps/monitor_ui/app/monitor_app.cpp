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
    if (state_.view_mode == MonitorViewMode::Solo &&
        state_.solo_tile_index >= 0 && state_.solo_tile_index < 4 &&
        quad_slots_[size_t(state_.solo_tile_index)].engine) {
        return quad_tex_[size_t(state_.solo_tile_index)];
    }
    for (size_t i = 0; i < 4; ++i) {
        if (quad_slots_[i].engine) return quad_tex_[i];
    }
#endif
    return video_tex_;
}

#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
ullc::UllcD3d11ReceiverEngine* MonitorApp::active_display_ullc_engine() const noexcept {
    if (ullc_engine_) return ullc_engine_.get();
    if (state_.view_mode == MonitorViewMode::Solo &&
        state_.solo_tile_index >= 0 && state_.solo_tile_index < 4 &&
        quad_slots_[size_t(state_.solo_tile_index)].engine) {
        return quad_slots_[size_t(state_.solo_tile_index)].engine.get();
    }
    for (const auto& qs : quad_slots_) {
        if (qs.engine) return qs.engine.get();
    }
    return nullptr;
}
#endif

namespace {

std::string default_snapshot_path() {
    namespace fs = std::filesystem;
    fs::path dir;
#if defined(_WIN32)
    if (const char* up = std::getenv("USERPROFILE"); up && *up) dir = fs::path(up) / "Pictures" / "LanVid Monitor";
#else
    if (const char* home = std::getenv("HOME"); home && *home) dir = fs::path(home) / "Pictures" / "LanVid Monitor";
#endif
    if (dir.empty()) dir = fs::current_path();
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
    return (dir / fname).string();
}

#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
uint64_t qpc_now_ns() noexcept {
    LARGE_INTEGER qpc{}, freq{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&qpc);
    return (freq.QuadPart > 0)
               ? uint64_t((double(qpc.QuadPart) * 1e9) / double(freq.QuadPart))
               : 0ull;
}
#endif

}  // namespace

std::string MonitorApp::ui_prefs_path() const {
    namespace fs = std::filesystem;
#if defined(_WIN32)
    if (const char* app = std::getenv("APPDATA"); app && *app) {
        return (fs::path(app) / "LanVid Monitor" / "ui_prefs.txt").string();
    }
#elif defined(__APPLE__)
    if (const char* home = std::getenv("HOME"); home && *home) {
        return (fs::path(home) / "Library" / "Application Support" / "LanVid Monitor" / "ui_prefs.txt").string();
    }
#else
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) {
        return (fs::path(xdg) / "lanvid-monitor" / "ui_prefs.txt").string();
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        return (fs::path(home) / ".config" / "lanvid-monitor" / "ui_prefs.txt").string();
    }
#endif
    return "lanvid_monitor_ui_prefs.txt";
}

void MonitorApp::save_ui_prefs() const {
    if (disable_config_io_) return;
    namespace fs = std::filesystem;
    const fs::path p(ui_prefs_path());
    std::error_code ec;
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::trunc);
    if (!out.is_open()) return;
    out << "lang=" << (state_.lang == UiLang::En ? "en" : "uk") << "\n";
    out << "theme=" << (state_.theme == UiThemeMode::Light ? "light" : "dark") << "\n";
    out << "scale=" << state_.ui_scale << "\n";
    out << "hud_pinned=" << (state_.hud_pinned ? 1 : 0) << "\n";
    out << "view_mode=" << (state_.view_mode == MonitorViewMode::Quad2x2 ? "quad" : "solo") << "\n";
    out << "ullc_target_fps=" << state_.ullc_target_fps << "\n";
    out << "ullc_target_kbps=" << state_.ullc_target_kbps << "\n";
    if (!state_.selected_ullc_uuid.empty()) {
        out << "selected_ullc_uuid=" << state_.selected_ullc_uuid << "\n";
    }
}

void MonitorApp::load_ui_prefs() {
    if (disable_config_io_) return;
    std::ifstream in(ui_prefs_path());
    if (!in.is_open()) return;
    std::string line;
    while (std::getline(in, line)) {
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq);
        const std::string v = line.substr(eq + 1);
        if (k == "lang") state_.lang = (v == "en") ? UiLang::En : UiLang::Uk;
        else if (k == "theme") state_.theme = (v == "light") ? UiThemeMode::Light : UiThemeMode::Dark;
        else if (k == "scale") state_.ui_scale = std::clamp(std::strtof(v.c_str(), nullptr), 0.75f, 1.50f);
        else if (k == "hud_pinned") state_.hud_pinned = (v == "1");
        else if (k == "view_mode") state_.view_mode = (v == "quad") ? MonitorViewMode::Quad2x2 : MonitorViewMode::Solo;
        else if (k == "selected_ullc_uuid") state_.selected_ullc_uuid = v;
        else if (k == "ullc_target_fps") {
            const int f = std::atoi(v.c_str());
            state_.ullc_target_fps = (f == 24 || f == 25 || f == 30 || f == 50 || f == 60) ? f : 0;
        } else if (k == "ullc_target_kbps") {
            const int kb = std::atoi(v.c_str());
            state_.ullc_target_kbps = (kb >= 3000 && kb <= 80000) ? kb : 0;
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

#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
void MonitorApp::stop_current_ullc(bool allow_lvsp_stop) {
    if (!ullc_engine_) return;
    const bool was_last = ullc_engine_->stop_and_check_last_consumer();
    ullc_engine_.reset();
    if (allow_lvsp_stop && was_last && ullc_stream_id_ != 0 && !active_cam_ip_.empty()) {
        std::lock_guard<std::mutex> lk(ullc_coord_mu_);
        pending_stops_.push_back(PendingStopReq{active_cam_ip_, active_cam_lvsp_port_, ullc_stream_id_});
        coord_stream_id_ = 0;
        coord_bound_port_ = 0;
        coord_is_primary_ = false;
        coord_rx_packets_ = 0;
        coord_cam_ip_.clear();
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

    ullc_engine_ = std::make_unique<ullc::UllcD3d11ReceiverEngine>();
    ullc::UllcD3d11ReceiverConfig ucfg{};
    ucfg.stream_id = cam.stream_id;
    ucfg.listen_port = 0;  // 51220..51235 pool if Primary, or attach to OBS's Local\LanVidUllcRing_<sid>
    ucfg.width = 1920;
    ucfg.visible_height = 1080;
    ucfg.obs_required_luid = d3d_adapter_luid_;
    ucfg.is_obs_host = false;
    ucfg.compute_slot_hash = ullc_audit_hash_;

    if (ullc_engine_->start(ucfg)) {
        const auto ust = ullc_engine_->stats();
        ullc_stream_id_ = cam.stream_id;
        ullc_port_ = ust.bound_udp_port;
        active_cam_ip_ = cam.ip;
        active_cam_lvsp_port_ = cam.lvsp_port ? cam.lvsp_port : 5029;
        active_cam_name_ = cam.name;

        state_.selected_ullc_uuid = cam.uuid;
        state_.active_ullc_stream_id = cam.stream_id;
        state_.ullc_bound_port = ust.bound_udp_port;
        state_.ullc_active = true;
        state_.ullc_is_primary = ust.is_primary;

        {
            std::lock_guard<std::mutex> lk(ullc_coord_mu_);
            coord_stream_id_ = cam.stream_id;
            coord_bound_port_ = ust.bound_udp_port;
            coord_is_primary_ = ust.is_primary;
            coord_rx_packets_ = ust.rx_packets;
            coord_cam_ip_ = active_cam_ip_;
            coord_cam_lvsp_port_ = active_cam_lvsp_port_;
        }
        sync_monitor_tally_states();
    } else {
        ullc_engine_.reset();
    }
}

void MonitorApp::stop_quad_tile(int idx, bool allow_lvsp_stop) {
    if (idx < 0 || idx >= 4) return;
    auto& slot = quad_slots_[size_t(idx)];
    if (slot.engine) {
        const bool was_last = slot.engine->stop_and_check_last_consumer();
        slot.engine.reset();
        if (allow_lvsp_stop && was_last && slot.stream_id != 0 && !slot.ip.empty()) {
            std::lock_guard<std::mutex> lk(ullc_coord_mu_);
            pending_stops_.push_back(PendingStopReq{slot.ip, uint16_t(slot.lvsp_port ? slot.lvsp_port : 5029u), slot.stream_id});
        }
    }
    quad_tex_[size_t(idx)].clear();
    slot = QuadSlotRuntime{};
    {
        std::lock_guard<std::mutex> lk(ullc_coord_mu_);
        quad_coord_[size_t(idx)] = QuadSlotCoord{};
    }
    state_.quad_tiles[size_t(idx)] = QuadTileState{};
}

void MonitorApp::sync_monitor_tally_states() {
    if (state_.view_mode == MonitorViewMode::Solo) {
        if (ullc_engine_) {
            ullc_engine_->set_obs_tally_state(2u);
            for (auto& s : quad_slots_) {
                if (s.engine) s.engine->set_obs_tally_state(1u);
            }
        } else {
            const int si = std::clamp(state_.solo_tile_index, 0, 3);
            for (int i = 0; i < 4; ++i) {
                if (quad_slots_[size_t(i)].engine) {
                    quad_slots_[size_t(i)].engine->set_obs_tally_state((i == si) ? 2u : 1u);
                }
            }
        }
    } else {
        if (ullc_engine_) ullc_engine_->set_obs_tally_state(1u);
        for (auto& s : quad_slots_) {
            if (s.engine) s.engine->set_obs_tally_state(1u);
        }
    }
}

void MonitorApp::stop_all_quad_tiles(bool allow_lvsp_stop) {
    for (int i = 0; i < 4; ++i) {
        stop_quad_tile(i, allow_lvsp_stop);
    }
}

void MonitorApp::sync_quad_receivers() {
    if (cli_pinned_ullc_) return;
    // Collect discovered ULLC-capable cameras
    std::vector<const DiscoveredUllcCamera*> discovered;
    discovered.reserve(8);
    for (const auto& c : state_.ullc_cameras) {
        if (c.supports_ullc && c.stream_id != 0) {
            discovered.push_back(&c);
        }
    }

    // 1. Preserve existing tile assignments so mDNS reply arrival order or a single missed broadcast
    //    NEVER swaps tile numbers (1..4) or bounces a live stream with LVSP_ULLC_STOP!
    std::array<const DiscoveredUllcCamera*, 4> assigned{nullptr, nullptr, nullptr, nullptr};
    for (size_t i = 0; i < 4; ++i) {
        auto& slot = quad_slots_[i];
        if (!slot.engine || slot.stream_id == 0) continue;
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
        } else if (++slot.missed_disc_scans < 6u) {
            // Keep running tile alive across transient Wi-Fi mDNS broadcast loss (~9.6 s grace)
            continue;
        } else {
            stop_quad_tile(int(i), true);
            state_.quad_tiles[i] = QuadTileState{};
        }
    }

    // 2. Place any newly discovered cameras into empty tile slots [0..3]
    for (const auto* c : discovered) {
        bool already_in_grid = false;
        for (size_t i = 0; i < 4; ++i) {
            if ((assigned[i] && assigned[i]->stream_id == c->stream_id) ||
                (quad_slots_[i].engine && quad_slots_[i].stream_id == c->stream_id)) {
                already_in_grid = true;
                break;
            }
        }
        if (already_in_grid) continue;
        for (size_t i = 0; i < 4; ++i) {
            if (!assigned[i] && !quad_slots_[i].engine) {
                assigned[i] = c;
                break;
            }
        }
    }

    // 3. Start or refresh each tile [0..3]
    for (size_t i = 0; i < 4; ++i) {
        auto& slot = quad_slots_[i];
        if (!assigned[i]) {
            if (!slot.engine) state_.quad_tiles[i] = QuadTileState{};
            continue;
        }
        const DiscoveredUllcCamera& cam = *assigned[i];
        if (slot.engine && slot.stream_id == cam.stream_id) {
            slot.ip = cam.ip;
            slot.lvsp_port = cam.lvsp_port ? cam.lvsp_port : 5029;
            slot.name = cam.name;
            slot.os = cam.os;
            continue;
        }
        if (slot.engine) {
            stop_quad_tile(int(i), true);
        }

        // Reuse existing Solo engine if same stream_id (0 ms handoff, 0 duplicate traffic)
        if (ullc_engine_ && ullc_stream_id_ == cam.stream_id) {
            slot.engine = std::move(ullc_engine_);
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
        } else {
            slot.engine = std::make_unique<ullc::UllcD3d11ReceiverEngine>();
            ullc::UllcD3d11ReceiverConfig ucfg{};
            ucfg.stream_id = cam.stream_id;
            ucfg.listen_port = 0;
            ucfg.width = 1920;
            ucfg.visible_height = 1080;
            ucfg.obs_required_luid = d3d_adapter_luid_;
            ucfg.is_obs_host = false;
            ucfg.compute_slot_hash = ullc_audit_hash_;
            if (!slot.engine->start(ucfg)) {
                slot.engine.reset();
                continue;
            }
        }

        slot.uuid = cam.uuid;
        slot.name = cam.name;
        slot.ip = cam.ip;
        slot.os = cam.os;
        slot.lvsp_port = cam.lvsp_port ? cam.lvsp_port : 5029;
        slot.stream_id = cam.stream_id;
        slot.fps_prev_seq = 0;
        slot.fps_prev_ms = 0;
        slot.measured_fps = 0.0;

        const auto ust = slot.engine->stats();
        {
            std::lock_guard<std::mutex> lk(ullc_coord_mu_);
            auto& qc = quad_coord_[i];
            qc.stream_id = cam.stream_id;
            qc.bound_port = ust.bound_udp_port;
            qc.is_primary = ust.is_primary;
            qc.rx_packets = ust.rx_packets;
            qc.cam_ip = slot.ip;
            qc.cam_lvsp_port = slot.lvsp_port;
        }
    }
    sync_monitor_tally_states();
}

void MonitorApp::run_lvsp_discovery_worker() {
    LvUllcPcClientHandle* lvsp_client = nullptr;
    uint16_t client_sid = 0;
    std::string client_ip;
    bool prev_primary = false;
    uint64_t solo_applied_prof_rev = 0;
    std::array<LvUllcPcClientHandle*, 4> quad_lvsp{};
    std::array<uint16_t, 4> quad_client_sid{};
    std::array<std::string, 4> quad_client_ip{};
    std::array<bool, 4> quad_prev_primary{};
    std::array<uint64_t, 4> quad_applied_prof_rev{};
    std::array<std::chrono::steady_clock::time_point, 4> quad_last_conn{};
    for (auto& tp : quad_last_conn) tp = std::chrono::steady_clock::now() - std::chrono::seconds(5);
    auto last_disc = std::chrono::steady_clock::now() - std::chrono::seconds(5);
    auto last_conn = std::chrono::steady_clock::now() - std::chrono::seconds(5);

    ullc::UllcSharedTdmaRegistry tdma_reg;
    const bool has_tdma = tdma_reg.open();

    while (!stop_lvsp_worker_.load(std::memory_order_acquire)) {
        const auto now = std::chrono::steady_clock::now();

        // 1. Flush any pending LVSP_ULLC_STOP & remote camera control requests
        std::vector<PendingStopReq> stops;
        std::vector<PendingCamCtrlReq> cam_ctrls;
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
        const uint32_t eff_on_air_kbps = (cur_target_kbps >= 3000) ? uint32_t(cur_target_kbps) : 40000u;
        const uint32_t eff_pvw_kbps = (cur_target_kbps >= 3000) ? uint32_t(cur_target_kbps) : 15000u;
        const uint8_t eff_auto_tally = (cur_target_kbps == 0) ? 1u : 0u;
        const uint32_t eff_fps_u32 = (cur_target_fps >= 15 && cur_target_fps <= 60) ? uint32_t(cur_target_fps) : 0u;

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
                    for (size_t qi = 0; qi < 4; ++qi) {
                        if (quad_lvsp[qi] && quad_client_ip[qi] == cc.ip &&
                            (cc.stream_id == 0 || quad_client_sid[qi] == cc.stream_id)) {
                            if (lv_ullc_pc_client_send_camera_ctrl(quad_lvsp[qi], &wcmd) == 0) {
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

        // 2. Periodic mDNS (`_lanvid._tcp`) + UDP camera discovery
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

        // 3. Primary vs Secondary LVSP Control Coordination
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
                        scmd.initial_tally = 2;  // Standalone Monitor Solo defaults to crisp On-Air Studio HQ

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
            }
        }

        // 4. Gate M9: Per-tile LVSP Primary Control for 2x2 Quad Multiview (strictly when tile is Primary!)
        std::array<QuadSlotCoord, 4> qsnap{};
        {
            std::lock_guard<std::mutex> lk(ullc_coord_mu_);
            qsnap = quad_coord_;
        }
        for (size_t qi = 0; qi < 4; ++qi) {
            const auto& qc = qsnap[qi];
            auto*& qcli = quad_lvsp[qi];
            if (qc.stream_id == 0 || !qc.is_primary || qc.cam_ip.empty() || qc.bound_port == 0) {
                if (qcli) {
                    lv_ullc_pc_client_destroy(qcli);
                    qcli = nullptr;
                }
                quad_client_sid[qi] = 0;
                quad_client_ip[qi].clear();
                quad_prev_primary[qi] = qc.is_primary;
                std::lock_guard<std::mutex> lk(ullc_coord_mu_);
                quad_coord_[qi].lvsp_connected = false;
                continue;
            }
            if (qcli && (quad_client_sid[qi] != qc.stream_id || quad_client_ip[qi] != qc.cam_ip)) {
                lv_ullc_pc_client_destroy(qcli);
                qcli = nullptr;
            }
            const bool q_failover = (!quad_prev_primary[qi] && qc.rx_packets > 0);
            quad_prev_primary[qi] = true;

            if (!qcli && (now - quad_last_conn[qi]) >= std::chrono::milliseconds(800)) {
                quad_last_conn[qi] = now;
                qcli = lv_ullc_pc_client_create();
                char routed_ip[48]{};
                if (lv_ullc_pc_client_connect_and_get_routed_ip(
                        qcli, qc.cam_ip.c_str(), qc.cam_lvsp_port ? qc.cam_lvsp_port : 5029,
                        routed_ip, sizeof(routed_ip), 600) == 0) {
                    quad_client_sid[qi] = qc.stream_id;
                    quad_client_ip[qi] = qc.cam_ip;
                    if (!q_failover) {
                        LV_UllcStartCmd scmd{};
                        scmd.stream_id = qc.stream_id;
                        std::snprintf(scmd.rx_ipv4, sizeof(scmd.rx_ipv4), "%s", routed_ip);
                        scmd.rx_udp_port = qc.bound_port;
                        scmd.rx_audio_port = cur_audio_port;
                        scmd.rx_intercom_port = 5022;
                        scmd.width = 1920;
                        scmd.height = 1080;
                        scmd.fps = eff_fps_u32;
                        scmd.on_air_kbps = eff_on_air_kbps;
                        scmd.preview_kbps = eff_pvw_kbps;
                        scmd.auto_tally_bitrate = eff_auto_tally;
                        scmd.initial_tally = 1;  // Quad Multiview standalone Primary defaults to Preview; Solo promotes via C(t)!

                        LV_UllcStartAck ack{};
                        if (lv_ullc_pc_client_send_start(qcli, &scmd, &ack, 800) == 0 && ack.status == 0) {
                            quad_applied_prof_rev[qi] = cur_prof_rev;
                            std::lock_guard<std::mutex> lk(ullc_coord_mu_);
                            quad_coord_[qi].epoch_id = ack.epoch_id ? ack.epoch_id : 1u;
                            quad_coord_[qi].hal_p50_us = ack.t_hal_p50_us;
                            quad_coord_[qi].ctrl_port = ack.canonical_ctrl_port;
                            quad_coord_[qi].thermal_level = ack.thermal_level;
                            quad_coord_[qi].has_epoch_update = true;
                            quad_coord_[qi].lvsp_connected = true;
                        } else {
                            lv_ullc_pc_client_destroy(qcli);
                            qcli = nullptr;
                        }
                    } else {
                        quad_applied_prof_rev[qi] = cur_prof_rev;
                        std::lock_guard<std::mutex> lk(ullc_coord_mu_);
                        quad_coord_[qi].lvsp_connected = true;
                    }
                } else {
                    lv_ullc_pc_client_destroy(qcli);
                    qcli = nullptr;
                }
            }

            if (qcli && quad_applied_prof_rev[qi] != cur_prof_rev) {
                LV_UllcReconfigCmd rcmd{};
                rcmd.stream_id = qc.stream_id;
                rcmd.width = 0;
                rcmd.height = 0;
                rcmd.fps = eff_fps_u32;
                rcmd.on_air_kbps = eff_on_air_kbps;
                rcmd.preview_kbps = eff_pvw_kbps;
                rcmd.auto_tally_bitrate = eff_auto_tally;
                if (lv_ullc_pc_client_send_reconfig(qcli, &rcmd) == 0) {
                    quad_applied_prof_rev[qi] = cur_prof_rev;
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
                        quad_coord_[qi].epoch_id = ep.epoch_id;
                        quad_coord_[qi].tx_frames = ep.tx_frames_sent;
                        quad_coord_[qi].hal_p50_us = ep.t_hal_p50_us;
                        quad_coord_[qi].thermal_level = ep.thermal_level;
                        if (has_bat) {
                            quad_coord_[qi].battery_pct = bpct;
                            quad_coord_[qi].battery_charging = (bchg != 0u);
                        }
                        quad_coord_[qi].has_epoch_update = true;
                    } else if (pr < 0) {
                        lv_ullc_pc_client_destroy(qcli);
                        qcli = nullptr;
                        std::lock_guard<std::mutex> lk(ullc_coord_mu_);
                        quad_coord_[qi].lvsp_connected = false;
                        break;
                    } else {
                        break;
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
    for (auto*& qcli : quad_lvsp) {
        if (qcli) {
            lv_ullc_pc_client_destroy(qcli);
            qcli = nullptr;
        }
    }
}
#endif

void MonitorApp::set_view_mode(MonitorViewMode mode, uint64_t now_ms) {
    if (state_.view_mode == mode) return;
    state_.view_mode = mode;
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    if (mode == MonitorViewMode::Quad2x2) {
        sync_quad_receivers();
    } else {
        sync_monitor_tally_states();
    }
#endif
    if (mode == MonitorViewMode::Quad2x2) {
        state_.show_toast(state_.lang == UiLang::En ? "2×2 Quad Multiview" : "Режим сітки 2×2", now_ms);
    }
    save_ui_prefs();
}

void MonitorApp::open_quad_tile_solo(int tile_idx, uint64_t now_ms) {
    if (tile_idx < 0 || tile_idx >= 4) return;
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    if (quad_slots_[size_t(tile_idx)].engine) {
        state_.solo_tile_index = tile_idx;
        state_.selected_ullc_uuid = quad_slots_[size_t(tile_idx)].uuid;
        state_.view_mode = MonitorViewMode::Solo;
        if (!quad_slots_[size_t(tile_idx)].ip.empty()) {
            monitor_.select_pinned_ip(quad_slots_[size_t(tile_idx)].ip);  // camera mic audio follows the Solo camera
        }
        sync_monitor_tally_states();
        state_.show_toast(quad_slots_[size_t(tile_idx)].name, now_ms);
        save_ui_prefs();
        return;
    }
    // An empty 2x2 slot stays empty: only fall back to the discovery list when no tile is assigned at all.
    for (const auto& qs : quad_slots_) {
        if (qs.engine) return;
    }
#endif
    if (size_t(tile_idx) < state_.ullc_cameras.size()) {
        state_.view_mode = MonitorViewMode::Solo;
        select_ullc_camera(state_.ullc_cameras[size_t(tile_idx)].uuid, now_ms);
    }
}

void MonitorApp::select_ullc_camera(const std::string& cam_uuid, uint64_t now_ms) {
    state_.selected_ullc_uuid = cam_uuid;
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    // If this camera is already live in a Quad slot, switch to it instantaneously (0 ms, 0 reconnect)!
    for (int i = 0; i < 4; ++i) {
        if (quad_slots_[size_t(i)].engine && quad_slots_[size_t(i)].uuid == cam_uuid) {
            state_.solo_tile_index = i;
            state_.view_mode = MonitorViewMode::Solo;
            if (!quad_slots_[size_t(i)].ip.empty()) monitor_.select_pinned_ip(quad_slots_[size_t(i)].ip);
            sync_monitor_tally_states();
            save_ui_prefs();
            state_.show_toast(quad_slots_[size_t(i)].name + " (" + quad_slots_[size_t(i)].ip + ")", now_ms);
            return;
        }
    }
    for (const auto& c : state_.ullc_cameras) {
        if (c.uuid == cam_uuid && c.supports_ullc) {
            state_.view_mode = MonitorViewMode::Solo;
            stop_all_quad_tiles(true);
            start_ullc_for_camera(c);
            if (!c.ip.empty()) monitor_.select_pinned_ip(c.ip);  // camera mic audio follows the Solo camera
            save_ui_prefs();
            state_.show_toast(c.name + " (" + c.ip + ")", now_ms);
            return;
        }
    }
#else
    (void)now_ms;
#endif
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
        const int si = std::clamp(state_.solo_tile_index, 0, 3);
        if (quad_slots_[size_t(si)].engine && !quad_slots_[size_t(si)].ip.empty()) {
            target_ip = quad_slots_[size_t(si)].ip;
            target_port = quad_slots_[size_t(si)].lvsp_port ? quad_slots_[size_t(si)].lvsp_port : 5029u;
            target_sid = quad_slots_[size_t(si)].stream_id;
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
        // Coalesce rapid zoom-slider drags while preserving distinct lens/reset commands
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

bool MonitorApp::init(SDL_Window* window, SDL_Renderer* renderer, const AppLaunchOptions& opts) {
    window_ = window;
    renderer_ = renderer;
    disable_config_io_ = opts.disable_config_io;

    state_.theme = opts.initial_theme;
    state_.lang = opts.initial_lang;
    state_.tab = opts.initial_tab;
    load_ui_prefs();
    if (opts.disable_config_io) {
        state_.theme = opts.initial_theme;
        state_.lang = opts.initial_lang;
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
            // Heal legacy config.json that previously persisted ephemeral fallback port 0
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

    const int rc = monitor_.start(cfg);
    if (rc != LVM_OK) {
        // Port 5006 is temporarily occupied (e.g. OBS Studio is running): bind an ephemeral LVSP port
        // for this session WITHOUT overwriting the persisted `cfg.video_port` in `state_.config`!
        LvmConfig fallback_cfg = cfg;
        fallback_cfg.allow_ephemeral_port = 1;
        fallback_cfg.video_port = 0;
        monitor_.start(fallback_cfg);
    }

    state_.config = cfg;
    state_.telemetry = monitor_.telemetry();
    state_.qr_uri = monitor_.connection_qr_uri();
    state_.edit_video_port = int(state_.telemetry.bound_video_port ? state_.telemetry.bound_video_port
                                                                   : cfg.video_port);
    state_.edit_tally_port = int(state_.telemetry.bound_tally_port ? state_.telemetry.bound_tally_port
                                                                   : cfg.tally_port);
    std::snprintf(state_.pin_ip_buf, sizeof(state_.pin_ip_buf), "%s", cfg.pinned_sender_ip);

#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    ullc_audit_hash_ = opts.ullc_audit_hash;
    if (opts.ullc_stream_id > 0) {
        cli_pinned_ullc_ = true;
        ullc_stream_id_ = opts.ullc_stream_id;
        ullc_port_ = opts.ullc_port;  // 0 = 51220..51235 pool, >0 = explicit CLI port
        ullc_engine_ = std::make_unique<ullc::UllcD3d11ReceiverEngine>();
        ullc::UllcD3d11ReceiverConfig ucfg{};
        ucfg.stream_id = ullc_stream_id_;
        ucfg.listen_port = ullc_port_;
        ucfg.width = 1920;
        ucfg.visible_height = 1080;
        ucfg.obs_required_luid = d3d_adapter_luid_;
        ucfg.is_obs_host = false;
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
        // Gate M5.2 Zero-Arg Production Launch: start automatic mDNS/LVSP camera discovery & coordination!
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
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    std::vector<PendingStopReq> final_stops;
    for (int i = 0; i < 4; ++i) {
        auto& slot = quad_slots_[size_t(i)];
        if (slot.engine) {
            const bool was_last = slot.engine->stop_and_check_last_consumer();
            slot.engine.reset();
            if (!cli_pinned_ullc_ && was_last && slot.stream_id != 0 && !slot.ip.empty()) {
                final_stops.push_back(PendingStopReq{slot.ip, uint16_t(slot.lvsp_port ? slot.lvsp_port : 5029u), slot.stream_id});
            }
        }
        quad_tex_[size_t(i)].destroy();
    }
    if (ullc_engine_) {
        const bool was_last = ullc_engine_->stop_and_check_last_consumer();
        ullc_engine_.reset();
        if (!cli_pinned_ullc_ && was_last && ullc_stream_id_ != 0 && !active_cam_ip_.empty()) {
            final_stops.push_back(PendingStopReq{active_cam_ip_, uint16_t(active_cam_lvsp_port_ ? active_cam_lvsp_port_ : 5029u), ullc_stream_id_});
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
    for (auto& qt : quad_tex_) qt.destroy();
    video_tex_.destroy();
    monitor_.stop();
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
    if (ev.type == SDL_EVENT_KEY_DOWN && !ImGui::GetIO().WantTextInput) {
        const SDL_Keycode key = ev.key.key;
        const bool mod_cmd = (ev.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;
        if (key == SDLK_F) {
            set_fullscreen(!state_.fullscreen);
        } else if (key == SDLK_G && !mod_cmd) {
            set_view_mode(state_.view_mode == MonitorViewMode::Quad2x2 ? MonitorViewMode::Solo : MonitorViewMode::Quad2x2, now_ms);
        } else if (key == SDLK_0 && !mod_cmd) {
            set_view_mode(MonitorViewMode::Quad2x2, now_ms);
        } else if (key == SDLK_ESCAPE) {
            // Esc closes the topmost open popup/modal first (handled by ImGui) without exiting Fullscreen or Solo.
            if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
                // no-op: ImGui consumes Escape to dismiss the popup
            } else if (state_.fullscreen) {
                set_fullscreen(false);
            } else if (state_.view_mode == MonitorViewMode::Solo &&
                       (state_.ullc_active || !state_.ullc_cameras.empty())) {
                set_view_mode(MonitorViewMode::Quad2x2, now_ms);
            }
        } else if (key == SDLK_M) {
            const bool next_m = (state_.config.audio_muted == 0);
            state_.config.audio_muted = next_m ? 1 : 0;
            monitor_.set_audio_mute(next_m);
        } else if (key == SDLK_K) {
            // ULLC has no IDR keyframes (continuous intra refresh + clean reference slots): only legacy streams.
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
        } else if (mod_cmd && key == SDLK_0) {
            state_.ui_scale = 1.0f;
            theme_dirty_ = true;
            save_ui_prefs();
        } else if (key >= SDLK_1 && key <= SDLK_9) {
            const size_t idx = size_t(key - SDLK_1);
            if (idx < 4 && (state_.view_mode == MonitorViewMode::Quad2x2 ||
                            idx < state_.ullc_cameras.size())) {
                open_quad_tile_solo(int(idx), now_ms);
            } else if (idx < state_.ullc_cameras.size()) {
                select_ullc_camera(state_.ullc_cameras[idx].uuid, now_ms);
            } else if (idx < state_.sources.size()) {
                monitor_.select_source(state_.sources[idx].source_id);
                video_tex_.clear();
                state_.show_toast(tr(state_.lang, Str::ToastSourceSelected), now_ms);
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
        std::array<QuadSlotCoord, 4> q_ep{};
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
            for (size_t qi = 0; qi < 4; ++qi) {
                q_ep[qi] = quad_coord_[qi];
                quad_coord_[qi].has_epoch_update = false;
            }
        }
        if (ullc_engine_ && has_ep) {
            if (cam_ctrl_port != 0u) {
                ullc_engine_->notify_camera_ctrl_port(cam_ctrl_port);
            }
            const uint32_t w = video_tex_.width() > 0 ? uint32_t(video_tex_.width()) : 1920u;
            const uint32_t h = video_tex_.height() > 0 ? uint32_t(video_tex_.height()) : 1080u;
            ullc_engine_->notify_epoch_info(ep_id, w, h, ep_therm, hal_us);
            if (ep_bat <= 100u) ullc_engine_->notify_battery_status(ep_bat, ep_chg);
            ullc_engine_->notify_lvsp_camera_tx_frames(tx_frames);
            state_.ullc_cam_tx_frames = tx_frames;
        }
        for (size_t qi = 0; qi < 4; ++qi) {
            auto& slot = quad_slots_[qi];
            if (!slot.engine) continue;
            slot.engine->notify_lvsp_connected(q_ep[qi].lvsp_connected);
            if (q_ep[qi].has_epoch_update) {
                if (q_ep[qi].ctrl_port != 0u) slot.engine->notify_camera_ctrl_port(q_ep[qi].ctrl_port);
                const uint32_t w = quad_tex_[qi].width() > 0 ? uint32_t(quad_tex_[qi].width()) : 1920u;
                const uint32_t h = quad_tex_[qi].height() > 0 ? uint32_t(quad_tex_[qi].height()) : 1080u;
                slot.engine->notify_epoch_info(q_ep[qi].epoch_id, w, h, q_ep[qi].thermal_level, q_ep[qi].hal_p50_us);
                if (q_ep[qi].battery_pct <= 100u) {
                    slot.engine->notify_battery_status(q_ep[qi].battery_pct, q_ep[qi].battery_charging);
                }
                slot.engine->notify_lvsp_camera_tx_frames(q_ep[qi].tx_frames);
            }
        }

        // Keep 2x2 Quad receivers synchronized with discovered cameras
        if (state_.view_mode == MonitorViewMode::Quad2x2) {
            sync_quad_receivers();
        }

        // Auto-bind to user's saved camera UUID, or ON AIR camera, or first discovered ULLC camera!
        const bool any_quad_running =
            std::any_of(quad_slots_.begin(), quad_slots_.end(), [](const QuadSlotRuntime& s) { return s.engine != nullptr; });
        if (state_.view_mode == MonitorViewMode::Solo && !ullc_engine_ && !any_quad_running && !state_.ullc_cameras.empty()) {
            const DiscoveredUllcCamera* pick = nullptr;
            if (!state_.selected_ullc_uuid.empty()) {
                for (const auto& c : state_.ullc_cameras) {
                    if (c.uuid == state_.selected_ullc_uuid && c.supports_ullc) {
                        pick = &c;
                        break;
                    }
                }
            }
            if (!pick) {
                for (const auto& c : state_.ullc_cameras) {
                    if (c.supports_ullc && c.tally_state == 2) {
                        pick = &c;
                        break;
                    }
                }
            }
            if (!pick) {
                for (const auto& c : state_.ullc_cameras) {
                    if (c.supports_ullc) {
                        pick = &c;
                        break;
                    }
                }
            }
            if (pick) {
                start_ullc_for_camera(*pick);
            }
        } else if (ullc_engine_) {
            // Keep active camera's IP fresh if DHCP updated it
            for (const auto& c : state_.ullc_cameras) {
                if (c.stream_id == ullc_stream_id_) {
                    active_cam_ip_ = c.ip;
                    active_cam_lvsp_port_ = c.lvsp_port ? c.lvsp_port : 5029;
                    active_cam_name_ = c.name;
                    break;
                }
            }
        }
    }
#endif

    // Refresh sources & telemetry at 4 Hz (250 ms)
    if (now_ms >= state_.last_sample_ms + 250ull || state_.last_sample_ms == 0) {
        state_.last_sample_ms = now_ms;
        const LvmTelemetry raw_tel = monitor_.telemetry();
        state_.telemetry = raw_tel;
        state_.sources = monitor_.list_sources();
        if (state_.qr_uri.empty()) state_.qr_uri = monitor_.connection_qr_uri();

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
        for (size_t qi = 0; qi < 4; ++qi) {
            if (quad_slots_[qi].engine && quad_slots_[qi].engine->stats().is_primary) {
                feed_standalone_audio_vu(quad_slots_[qi].engine.get(), quad_slots_[qi].ip);
            }
        }
        // Gate M9 system-wide auto-diagnostics (iGPU with discrete GPU present, QWAVE stopped)
        state_.diag_igpu_with_dgpu = ullc::UllcD3d11ReceiverEngine::check_gpu_is_integrated_with_discrete(d3d_adapter_luid_);
        state_.diag_qwave_stopped = ullc::UllcD3d11ReceiverEngine::check_qwave_service_stopped();

        // Update all active 2x2 Quad tile telemetry
        bool any_quad_active = false;
        bool any_quad_fw_blocked = false;
        for (size_t qi = 0; qi < 4; ++qi) {
            auto& slot = quad_slots_[qi];
            auto& qt = state_.quad_tiles[qi];
            if (!slot.engine) {
                qt = QuadTileState{};
                continue;
            }
            any_quad_active = true;
            const auto ust = slot.engine->stats();
            qt.assigned = true;
            qt.uuid = slot.uuid;
            qt.name = slot.name;
            qt.ip = slot.ip;
            qt.os = slot.os;
            qt.stream_id = slot.stream_id;
            qt.bound_udp_port = ust.bound_udp_port;
            qt.is_primary = ust.is_primary;
            qt.has_frame = quad_tex_[qi].has_frame();
            qt.width = quad_tex_[qi].has_frame() ? quad_tex_[qi].width() : int(ust.frame_width);
            qt.height = quad_tex_[qi].has_frame() ? quad_tex_[qi].height() : int(ust.frame_height);
            qt.bitrate_mbps = float(ust.wire_mbps);
            qt.qdel_p99_ms = float(ust.qdel_p99_ms);
            qt.thermal_level = ust.thermal_level;
            qt.battery_pct = ust.battery_pct;
            qt.battery_charging = ust.battery_charging;
            qt.audio_peak_dbfs = ust.audio_peak_dbfs;
            qt.audio_rms_dbfs = ust.audio_rms_dbfs;
            qt.wifi_rate_scale_pct = ust.wifi_rate_scale_pct;
            qt.wifi_link_grade = ust.wifi_link_grade;
            qt.firewall_blocked = ust.firewall_or_isolation_blocked;
            if (qt.firewall_blocked) any_quad_fw_blocked = true;
            if (ust.gpu_is_integrated_with_discrete) state_.diag_igpu_with_dgpu = true;
            if (ust.qwave_service_stopped) state_.diag_qwave_stopped = true;

            // Tally priority: SHM obs_tally_state / effective_tally > mDNS tally_state
            uint8_t t_st = ust.effective_tally ? 2u : (ust.obs_tally_state == 1u ? 1u : 0u);
            for (const auto& c : state_.ullc_cameras) {
                if (c.stream_id == slot.stream_id) {
                    if (t_st == 0u) t_st = c.tally_state;
                    break;
                }
            }
            qt.tally_state = t_st;

            if (quad_tex_[qi].has_frame()) {
                const uint64_t cur_seq = quad_tex_[qi].last_seq();
                if (slot.fps_prev_ms > 0 && now_ms > slot.fps_prev_ms && cur_seq >= slot.fps_prev_seq) {
                    const double dt_s = double(now_ms - slot.fps_prev_ms) / 1000.0;
                    const double inst_fps = double(cur_seq - slot.fps_prev_seq) / dt_s;
                    slot.measured_fps = (slot.measured_fps < 1.0) ? inst_fps : (0.7 * slot.measured_fps + 0.3 * inst_fps);
                }
                slot.fps_prev_seq = cur_seq;
                slot.fps_prev_ms = now_ms;
                if (ust.measured_fps > 1.0) slot.measured_fps = ust.measured_fps;
                qt.fps = float(slot.measured_fps);
            } else {
                qt.fps = float(ust.measured_fps);
            }

            {
                std::lock_guard<std::mutex> lk(ullc_coord_mu_);
                quad_coord_[qi].stream_id = slot.stream_id;
                quad_coord_[qi].bound_port = ust.bound_udp_port;
                quad_coord_[qi].is_primary = ust.is_primary;
                quad_coord_[qi].rx_packets = ust.rx_packets;
                quad_coord_[qi].cam_ip = slot.ip;
                quad_coord_[qi].cam_lvsp_port = slot.lvsp_port;
            }
        }

        // Determine active Solo engine (either dedicated ullc_engine_ or the selected quad_slots_[solo_tile_index])
        ullc::UllcD3d11ReceiverEngine* active_solo_eng = ullc_engine_.get();
        const VideoTexture* active_solo_tex = &video_tex_;
        uint16_t active_solo_sid = ullc_stream_id_;
        std::string active_solo_name = active_cam_name_;
        if (!active_solo_eng && any_quad_active) {
            const int si = std::clamp(state_.solo_tile_index, 0, 3);
            if (quad_slots_[size_t(si)].engine) {
                active_solo_eng = quad_slots_[size_t(si)].engine.get();
                active_solo_tex = &quad_tex_[size_t(si)];
                active_solo_sid = quad_slots_[size_t(si)].stream_id;
                active_solo_name = quad_slots_[size_t(si)].name;
            } else {
                for (int i = 0; i < 4; ++i) {
                    if (quad_slots_[size_t(i)].engine) {
                        state_.solo_tile_index = i;
                        active_solo_eng = quad_slots_[size_t(i)].engine.get();
                        active_solo_tex = &quad_tex_[size_t(i)];
                        active_solo_sid = quad_slots_[size_t(i)].stream_id;
                        active_solo_name = quad_slots_[size_t(i)].name;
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
            state_.ullc_firewall_blocked = ust.firewall_or_isolation_blocked || any_quad_fw_blocked;
            state_.ullc_qdel_p99_ms = float(ust.qdel_p99_ms);
            state_.ullc_bitrate_mbps = float(ust.wire_mbps);
            state_.ullc_thermal_level = ust.thermal_level;
            state_.ullc_battery_pct = ust.battery_pct;
            state_.ullc_battery_charging = ust.battery_charging;
            state_.ullc_audio_peak_dbfs = ust.audio_peak_dbfs;
            state_.ullc_audio_rms_dbfs = ust.audio_rms_dbfs;
            state_.ullc_wifi_scale_pct = ust.wifi_rate_scale_pct;
            state_.ullc_wifi_link_grade = ust.wifi_link_grade;
            state_.ullc_tally_state = ust.effective_tally ? 2u : 1u;
            for (const auto& c : state_.ullc_cameras) {
                if (c.stream_id == active_solo_sid) {
                    state_.ullc_tally_state = ust.effective_tally ? 2u : std::max<uint8_t>(1u, c.tally_state);
                    break;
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
        }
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
    }
}

void MonitorApp::restart_with_config(const LvmConfig& next, uint64_t now_ms) {
    monitor_.stop();
    video_tex_.clear();
    const int rc = monitor_.start(next);
    if (rc != LVM_OK) {
        monitor_.start(state_.config);
        state_.show_toast(tr(state_.lang, Str::ToastRestartFailed), now_ms, true);
        return;
    }
    state_.config = next;
    state_.telemetry = monitor_.telemetry();
    state_.qr_uri = monitor_.connection_qr_uri();
    state_.edit_video_port = int(state_.telemetry.bound_video_port);
    state_.edit_tally_port = int(state_.telemetry.bound_tally_port);
    if (state_.auto_save_config && !disable_config_io_) monitor_.save_config();
    state_.show_toast(tr(state_.lang, Str::ToastSettingsApplied), now_ms);
}

void MonitorApp::save_snapshot(uint64_t now_ms) {
    const std::string path = default_snapshot_path();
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
#if defined(_WIN32)
    if (d3d_dev_ && d3d_ctx_) {
        bool any_ullc_updated = false;
#if defined(LVM_HAS_ULLC_D3D11)
        for (size_t qi = 0; qi < 4; ++qi) {
            if (quad_slots_[qi].engine) {
                ullc::UllcSharedGpuSlot slot_desc{};
                if (quad_tex_[qi].update_ullc_d3d11(d3d_dev_, *quad_slots_[qi].engine, &slot_desc)) {
                    any_ullc_updated = true;
                }
            }
        }
        if (ullc_engine_) {
            ullc::UllcSharedGpuSlot slot_desc{};
            if (video_tex_.update_ullc_d3d11(d3d_dev_, *ullc_engine_, &slot_desc)) {
                any_ullc_updated = true;
            }
            if (video_tex_.has_frame()) {
                state_.telemetry.state = LVM_STATE_STREAMING;
                state_.telemetry.width = video_tex_.width();
                state_.telemetry.height = video_tex_.height();
            }
        } else if (!any_ullc_updated && !state_.ullc_active)
#endif
        {
            video_tex_.update_d3d11(d3d_dev_, d3d_ctx_, monitor_);
        }
    } else
#endif
    {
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

    // Gate M5.2 Section 4.3 / M9: Auto-hide chrome after 2.5 s of mouse idle while live ULLC video is playing!
    bool any_live_tex = video_tex_.has_frame();
    for (const auto& qt : quad_tex_) {
        if (qt.has_frame()) any_live_tex = true;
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
        render_top_bar(state_, pal, fonts_, tcbs);
    }

    if (state_.tab == ActiveTab::Monitor || state_.fullscreen) {
        MonitorViewCallbacks mcbs;
        mcbs.on_select_source = [&](const std::string& sid) {
            if (monitor_.select_source(sid) == LVM_OK) {
                video_tex_.clear();
                state_.show_toast(tr(state_.lang, Str::ToastSourceSelected), now_ms);
            }
        };
        mcbs.on_select_ullc_camera = [&](const std::string& cam_uuid) {
            select_ullc_camera(cam_uuid, now_ms);
        };
        mcbs.on_open_tile_solo = [&](int tile_idx) {
            open_quad_tile_solo(tile_idx, now_ms);
        };
        mcbs.on_set_view_mode = [&](MonitorViewMode mode) {
            set_view_mode(mode, now_ms);
        };
        mcbs.on_set_ullc_profile = [&](int target_fps, int target_kbps) {
            set_ullc_stream_profile(target_fps, target_kbps, now_ms);
        };
        mcbs.on_camera_ctrl = [&](const RemoteCameraCtrlAction& act) {
            send_ullc_camera_ctrl(act, now_ms);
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
        std::array<const VideoTexture*, 4> quad_ptrs = {
            &quad_tex_[0], &quad_tex_[1], &quad_tex_[2], &quad_tex_[3]
        };
        const VideoTexture* solo_tex_ptr = &video_tex_;
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
        if (!ullc_engine_) {
            const int si = std::clamp(state_.solo_tile_index, 0, 3);
            if (quad_slots_[size_t(si)].engine) {
                solo_tex_ptr = &quad_tex_[size_t(si)];
            }
        }
#endif
        render_monitor_view(state_, *solo_tex_ptr, quad_ptrs, now_ms, pal, fonts_, mcbs);
    } else if (state_.tab == ActiveTab::Sources) {
        SourcesViewCallbacks scbs;
        scbs.on_select_source = [&](const std::string& sid) {
            if (monitor_.select_source(sid) == LVM_OK) {
                video_tex_.clear();
                state_.show_toast(tr(state_.lang, Str::ToastSourceSelected), now_ms);
            }
        };
        scbs.on_select_ullc_camera = [&](const std::string& cam_uuid) {
            select_ullc_camera(cam_uuid, now_ms);
        };
        scbs.on_stop_ullc_camera = [&](const std::string& cam_uuid) {
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
            bool in_quad = false;
            for (int i = 0; i < 4; ++i) {
                if (quad_slots_[size_t(i)].engine && quad_slots_[size_t(i)].uuid == cam_uuid) {
                    stop_quad_tile(i, true);
                    in_quad = true;
                }
            }
            if (!in_quad && state_.selected_ullc_uuid == cam_uuid) {
                stop_current_ullc(true);
            }
#else
            (void)cam_uuid;
#endif
            if (state_.selected_ullc_uuid == cam_uuid) state_.selected_ullc_uuid.clear();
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
        render_telemetry_view(state_, pal, fonts_, tcbs);
    }

    ImGui::End();
    render_toast(now_ms, pal);
}

}  // namespace lvm::ui
