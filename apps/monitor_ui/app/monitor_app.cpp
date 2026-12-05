#include "app/monitor_app.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <imgui.h>

#include "theme/i18n.hpp"
#include "views/monitor_view.hpp"
#include "views/sources_view.hpp"
#include "views/telemetry_view.hpp"
#include "views/top_bar_view.hpp"

#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
#include <ullc/d3d11_receiver.hpp>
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
    }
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
        // Retry on OS ephemeral port if default port was occupied by another instance.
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
    if (opts.ullc_stream_id > 0) {
        ullc_stream_id_ = opts.ullc_stream_id;
        ullc_port_ = opts.ullc_port ? opts.ullc_port : 5100;
        ullc_engine_ = std::make_unique<ullc::UllcD3d11ReceiverEngine>();
        ullc::UllcD3d11ReceiverConfig ucfg{};
        ucfg.stream_id = ullc_stream_id_;
        ucfg.listen_port = ullc_port_;
        ucfg.width = 1920;
        ucfg.visible_height = 1080;
        ucfg.obs_required_luid = d3d_adapter_luid_;
        ucfg.is_obs_host = false;
        ucfg.compute_slot_hash = opts.ullc_audit_hash;
        ullc_engine_->start(ucfg);
        state_.telemetry.bound_video_port = ullc_port_;
        state_.edit_video_port = int(ullc_port_);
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
    if (ullc_engine_) {
        ullc_engine_->stop();
        ullc_engine_.reset();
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
    if (ev.type == SDL_EVENT_MOUSE_MOTION) {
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
            if (idx < state_.sources.size()) {
                monitor_.select_source(state_.sources[idx].source_id);
                video_tex_.clear();
                state_.show_toast(tr(state_.lang, Str::ToastSourceSelected), now_ms);
            }
        }
    }
}

void MonitorApp::refresh_backend_state(uint64_t now_ms) {
    // Poll events quickly
    while (auto ev = monitor_.poll_event()) {
        if (ev->type == LVM_EVENT_SIGNAL_LOST) {
            state_.last_signal_lost_ms = now_ms;
        }
    }

    // Refresh sources & telemetry at 4 Hz (250 ms)
    if (now_ms >= state_.last_sample_ms + 250ull || state_.last_sample_ms == 0) {
        state_.last_sample_ms = now_ms;
        state_.telemetry = monitor_.telemetry();
        state_.sources = monitor_.list_sources();
        if (state_.qr_uri.empty()) state_.qr_uri = monitor_.connection_qr_uri();

#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
        if (ullc_engine_ && video_tex_.has_frame()) {
            const auto ust = ullc_engine_->stats();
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

            state_.telemetry.state = LVM_STATE_STREAMING;
            state_.telemetry.bound_video_port = ullc_port_;
            state_.telemetry.width = video_tex_.width();
            state_.telemetry.height = video_tex_.height();
            state_.telemetry.fps = ullc_measured_fps_;
            state_.telemetry.frames_total = cur_seq;
            state_.telemetry.frames_delivered = cur_seq;
            state_.telemetry.packets_total = ust.rx_packets;
            state_.telemetry.fec_recovered = ust.fec_recovered_pkts;
            state_.telemetry.latency_p50_ms = ust.last_gpu_recon_us / 1000.0;
            state_.telemetry.effective_playout_ms = 0.0;
            state_.telemetry.playout_delay_ms = 0;
            state_.telemetry.codec_is_hardware = 1;
            std::snprintf(state_.telemetry.codec_name, sizeof(state_.telemetry.codec_name),
                          "%s", ust.is_primary ? "ULLC D3D11 PRI" : "ULLC D3D11 SHM");
            std::snprintf(state_.telemetry.active_source_name, sizeof(state_.telemetry.active_source_name),
                          "ULLC #%u (%s)", unsigned(ullc_stream_id_),
                          ust.effective_tally ? "ON AIR" : "PVW");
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
    // Upload / acquire latest GPU video frame immediately on every display refresh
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

    // Top Navigation Bar (hidden in Clean Feed Fullscreen)
    if (!state_.fullscreen) {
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

    // Active View Area
    if (state_.tab == ActiveTab::Monitor || state_.fullscreen) {
        MonitorViewCallbacks mcbs;
        mcbs.on_select_source = [&](const std::string& sid) {
            if (monitor_.select_source(sid) == LVM_OK) {
                video_tex_.clear();
                state_.show_toast(tr(state_.lang, Str::ToastSourceSelected), now_ms);
            }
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
