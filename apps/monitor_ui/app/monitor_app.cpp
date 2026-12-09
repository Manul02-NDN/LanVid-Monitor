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
        else if (k == "selected_ullc_uuid") state_.selected_ullc_uuid = v;
    }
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

        std::lock_guard<std::mutex> lk(ullc_coord_mu_);
        coord_stream_id_ = cam.stream_id;
        coord_bound_port_ = ust.bound_udp_port;
        coord_is_primary_ = ust.is_primary;
        coord_rx_packets_ = ust.rx_packets;
        coord_cam_ip_ = active_cam_ip_;
        coord_cam_lvsp_port_ = active_cam_lvsp_port_;
    } else {
        ullc_engine_.reset();
    }
}

void MonitorApp::run_lvsp_discovery_worker() {
    LvUllcPcClientHandle* lvsp_client = nullptr;
    uint16_t client_sid = 0;
    std::string client_ip;
    bool prev_primary = false;
    auto last_disc = std::chrono::steady_clock::now() - std::chrono::seconds(5);
    auto last_conn = std::chrono::steady_clock::now() - std::chrono::seconds(5);

    ullc::UllcSharedTdmaRegistry tdma_reg;
    const bool has_tdma = tdma_reg.open();

    while (!stop_lvsp_worker_.load(std::memory_order_acquire)) {
        const auto now = std::chrono::steady_clock::now();

        // 1. Flush any pending LVSP_ULLC_STOP requests (strictly when Monitor was the LAST local consumer!)
        std::vector<PendingStopReq> stops;
        uint16_t cur_sid = 0;
        uint16_t cur_port = 0;
        bool cur_primary = false;
        uint64_t cur_rx_pkts = 0;
        std::string cur_ip;
        uint16_t cur_lvsp_port = 5029;
        {
            std::lock_guard<std::mutex> lk(ullc_coord_mu_);
            stops.swap(pending_stops_);
            cur_sid = coord_stream_id_;
            cur_port = coord_bound_port_;
            cur_primary = coord_is_primary_;
            cur_rx_pkts = coord_rx_packets_;
            cur_ip = coord_cam_ip_;
            cur_lvsp_port = coord_cam_lvsp_port_ ? coord_cam_lvsp_port_ : 5029;
        }

        for (const auto& s : stops) {
            if (!s.ip.empty() && s.stream_id != 0) {
                LV_UllcStopCmd cmd{};
                cmd.stream_id = s.stream_id;
                cmd.reason = 0;
                lv_ullc_pc_client_send_stop_direct(s.ip.c_str(), s.lvsp_port ? s.lvsp_port : 5029, &cmd, 350);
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
                        scmd.rx_audio_port = 5006;
                        scmd.rx_intercom_port = 5022;
                        scmd.width = 1920;
                        scmd.height = 1080;
                        scmd.fps = 60;
                        scmd.on_air_kbps = 35000;
                        scmd.preview_kbps = 12000;
                        scmd.auto_tally_bitrate = 1;
                        scmd.initial_tally = 2;  // Standalone Monitor Primary defaults to crisp On-Air 35 Mbps

                        LV_UllcStartAck ack{};
                        if (lv_ullc_pc_client_send_start(lvsp_client, &scmd, &ack, 800) == 0 && ack.status == 0) {
                            std::lock_guard<std::mutex> lk(ullc_coord_mu_);
                            worker_epoch_id_ = ack.epoch_id ? ack.epoch_id : 1u;
                            worker_hal_p50_us_ = ack.t_hal_p50_us;
                            worker_ctrl_port_ = ack.canonical_ctrl_port;
                            worker_has_epoch_update_ = true;
                        } else {
                            lv_ullc_pc_client_destroy(lvsp_client);
                            lvsp_client = nullptr;
                        }
                    }
                } else {
                    lv_ullc_pc_client_destroy(lvsp_client);
                    lvsp_client = nullptr;
                }
            }

            if (lvsp_client) {
                for (int k = 0; k < 4; ++k) {
                    LV_UllcEpochInfo ep{};
                    const int pr = lv_ullc_pc_client_poll_epoch_info(lvsp_client, &ep);
                    if (pr == 1) {
                        std::lock_guard<std::mutex> lk(ullc_coord_mu_);
                        worker_epoch_id_ = ep.epoch_id;
                        worker_tx_frames_ = ep.tx_frames_sent;
                        worker_hal_p50_us_ = ep.t_hal_p50_us;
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

        std::this_thread::sleep_for(std::chrono::milliseconds(40));
    }

    if (lvsp_client) {
        lv_ullc_pc_client_destroy(lvsp_client);
        lvsp_client = nullptr;
    }
}
#endif

void MonitorApp::select_ullc_camera(const std::string& cam_uuid, uint64_t now_ms) {
    state_.selected_ullc_uuid = cam_uuid;
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    for (const auto& c : state_.ullc_cameras) {
        if (c.uuid == cam_uuid && c.supports_ullc) {
            start_ullc_for_camera(c);
            save_ui_prefs();
            state_.show_toast(c.name + " (" + c.ip + ")", now_ms);
            return;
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
        cfg.allow_ephemeral_port = 1;
        cfg.video_port = 0;
        monitor_.start(cfg);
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
            const auto ust = ullc_engine_->stats();
            ullc_port_ = ust.bound_udp_port;
            state_.active_ullc_stream_id = ullc_stream_id_;
            state_.ullc_bound_port = ullc_port_;
            state_.ullc_active = true;
            state_.ullc_is_primary = ust.is_primary;
            state_.telemetry.bound_video_port = ullc_port_;
            state_.edit_video_port = int(ullc_port_);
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
    std::string stop_ip;
    uint16_t stop_lvsp_port = 5029;
    uint16_t stop_sid = 0;
    if (ullc_engine_) {
        const bool was_last = ullc_engine_->stop_and_check_last_consumer();
        ullc_engine_.reset();
        if (!cli_pinned_ullc_ && was_last && ullc_stream_id_ != 0 && !active_cam_ip_.empty()) {
            stop_ip = active_cam_ip_;
            stop_lvsp_port = active_cam_lvsp_port_ ? active_cam_lvsp_port_ : 5029;
            stop_sid = ullc_stream_id_;
        }
    }
    stop_lvsp_worker_.store(true, std::memory_order_release);
    if (lvsp_worker_thread_.joinable()) {
        lvsp_worker_thread_.join();
    }
    if (!stop_ip.empty() && stop_sid != 0) {
        LV_UllcStopCmd cmd{};
        cmd.stream_id = stop_sid;
        cmd.reason = 0;
        lv_ullc_pc_client_send_stop_direct(stop_ip.c_str(), stop_lvsp_port, &cmd, 350);
    }
#endif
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
        } else if (key == SDLK_ESCAPE && state_.fullscreen) {
            set_fullscreen(false);
        } else if (key == SDLK_M) {
            const bool next_m = (state_.config.audio_muted == 0);
            state_.config.audio_muted = next_m ? 1 : 0;
            monitor_.set_audio_mute(next_m);
        } else if (key == SDLK_K) {
            monitor_.request_keyframe();
            state_.show_toast(tr(state_.lang, Str::ToastIdrSent), now_ms);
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
            if (idx < state_.ullc_cameras.size()) {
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
        uint64_t tx_frames = 0;
        uint32_t hal_us = 0;
        uint16_t cam_ctrl_port = 0;
        {
            std::lock_guard<std::mutex> lk(ullc_coord_mu_);
            state_.ullc_cameras = worker_discovered_;
            if (worker_has_epoch_update_) {
                has_ep = true;
                ep_id = worker_epoch_id_;
                tx_frames = worker_tx_frames_;
                hal_us = worker_hal_p50_us_;
                cam_ctrl_port = worker_ctrl_port_;
                worker_has_epoch_update_ = false;
            }
        }
        if (ullc_engine_ && has_ep) {
            if (cam_ctrl_port != 0u) {
                ullc_engine_->notify_camera_ctrl_port(cam_ctrl_port);
            }
            const uint32_t w = video_tex_.width() > 0 ? uint32_t(video_tex_.width()) : 1920u;
            const uint32_t h = video_tex_.height() > 0 ? uint32_t(video_tex_.height()) : 1080u;
            ullc_engine_->notify_epoch_info(ep_id, w, h, 0u, hal_us);
            ullc_engine_->notify_lvsp_camera_tx_frames(tx_frames);
            state_.ullc_cam_tx_frames = tx_frames;
        }

        // Auto-bind to user's saved camera UUID, or ON AIR camera, or first discovered ULLC camera!
        if (!ullc_engine_ && !state_.ullc_cameras.empty()) {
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
        state_.telemetry = monitor_.telemetry();
        state_.sources = monitor_.list_sources();
        if (state_.qr_uri.empty()) state_.qr_uri = monitor_.connection_qr_uri();

#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
        if (ullc_engine_) {
            const auto ust = ullc_engine_->stats();
            ullc_port_ = ust.bound_udp_port;
            state_.ullc_active = true;
            state_.ullc_is_primary = ust.is_primary;
            state_.ullc_bound_port = ust.bound_udp_port;
            state_.ullc_allow_tearing = d3d_allow_tearing_;
            state_.ullc_firewall_blocked = ust.firewall_or_isolation_blocked;
            state_.ullc_qdel_p99_ms = float(ust.qdel_p99_ms);
            state_.ullc_bitrate_mbps = float(ust.wire_mbps);
            state_.ullc_tally_state = ust.effective_tally ? 2u : 1u;
            for (const auto& c : state_.ullc_cameras) {
                if (c.stream_id == ullc_stream_id_) {
                    state_.ullc_tally_state = ust.effective_tally ? 2u : std::max<uint8_t>(1u, c.tally_state);
                    break;
                }
            }

            {
                std::lock_guard<std::mutex> lk(ullc_coord_mu_);
                coord_stream_id_ = ullc_stream_id_;
                coord_bound_port_ = ust.bound_udp_port;
                coord_is_primary_ = ust.is_primary;
                coord_rx_packets_ = ust.rx_packets;
                coord_cam_ip_ = active_cam_ip_;
                coord_cam_lvsp_port_ = active_cam_lvsp_port_;
            }

            if (video_tex_.has_frame()) {
                const uint64_t cur_seq = video_tex_.last_seq();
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
                state_.telemetry.width = video_tex_.width();
                state_.telemetry.height = video_tex_.height();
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
                const char* cname = active_cam_name_.empty() ? "ULLC Camera" : active_cam_name_.c_str();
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
        bool updated_ullc = false;
#if defined(LVM_HAS_ULLC_D3D11)
        if (ullc_engine_) {
            ullc::UllcSharedGpuSlot slot_desc{};
            updated_ullc = video_tex_.update_ullc_d3d11(d3d_dev_, *ullc_engine_, &slot_desc);
            if (video_tex_.has_frame()) {
                state_.telemetry.state = LVM_STATE_STREAMING;
                state_.telemetry.width = video_tex_.width();
                state_.telemetry.height = video_tex_.height();
            }
            (void)updated_ullc;
        } else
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

    // Gate M5.2 Section 4.3: Auto-hide chrome after 2.5 s of mouse idle while live ULLC video is playing!
    const bool mouse_idle_hide = state_.ullc_active && video_tex_.has_frame() &&
                                 state_.tab == ActiveTab::Monitor && !state_.hud_pinned &&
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
        render_monitor_view(state_, video_tex_, now_ms, pal, fonts_, mcbs);
    } else if (state_.tab == ActiveTab::Sources) {
        SourcesViewCallbacks scbs;
        scbs.on_select_source = [&](const std::string& sid) {
            if (monitor_.select_source(sid) == LVM_OK) {
                video_tex_.clear();
                state_.show_toast(tr(state_.lang, Str::ToastSourceSelected), now_ms);
            }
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
