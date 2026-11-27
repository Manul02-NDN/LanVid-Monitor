// lanvid_monitor_cli: Headless diagnostic & control runner for LanVid Monitor backend.
// Verifies discovery, single-source selection, frame reception, telemetry, snapshots, and audio
// without any frontend / GUI dependencies.

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>

#include "lanvid_monitor/monitor_engine.hpp"

namespace {

std::atomic<bool> g_stop{false};

void on_sigint(int) {
    g_stop.store(true, std::memory_order_release);
}

void print_usage() {
    std::printf(
        "LanVid Monitor Backend CLI v%s\n"
        "Usage: lanvid_monitor_cli [options]\n"
        "  --runtime-info          Print SDK/SIMD/codec runtime info and exit\n"
        "  --list-nics             List active network interfaces and exit\n"
        "  --list-audio            List OS audio output devices and exit\n"
        "  --scan [ms]             Scan LAN for LanVid peers and exit\n"
        "  --mode demux|direct     Receive mode (default: demux)\n"
        "  --port <N>              Video UDP port (default: 5006 demux / 5000 direct)\n"
        "  --bind <ipv4>           Bind IPv4 interface (default: 0.0.0.0)\n"
        "  --name <label>          Advertised device name (default: LanVid Monitor)\n"
        "  --format bgra|rgba      Mailbox output pixel format\n"
        "  --select <source_id>    Initial selected source ID (e.g. slot:0)\n"
        "  --pin-ip <ipv4>         Pin monitor to specific sender IP\n"
        "  --no-audio              Disable native audio output\n"
        "  --no-discovery          Disable UDP LAN discovery responder\n"
        "  --no-mdns               Disable mDNS _lanvid._udp advertising\n"
        "  --snapshot <path.ppm>   Save snapshot once streaming begins\n"
        "  --duration <sec>        Run for N seconds then exit (0 = until Ctrl+C)\n"
        "  --interactive           Enable interactive stdin control commands\n"
        "  -h, --help              Show this help\n",
        lvm_get_version_string());
}

void print_sources(const lvm::Monitor& mon) {
    const auto sources = mon.list_sources();
    if (sources.empty()) {
        std::printf("[sources] none observed yet\n");
        return;
    }
    for (const auto& s : sources) {
        std::printf("  %s id=%-10s name=\"%s\" ip=%s %dx%d %.1ffps %s %.2fMbps online=%d stream=%d\n",
                    s.is_selected ? "*" : " ", s.source_id,
                    s.source_name[0] ? s.source_name : s.label, s.sender_ip, s.width, s.height,
                    s.fps, s.codec, s.bitrate_mbps, s.online, s.streaming);
    }
}

void print_telemetry(const LvmTelemetry& t) {
    std::printf(
        "[%s] src=%s (%s) %dx%d | %.1f FPS | %.2f Mbps | lat=%.1f/%.1f ms | loss=%.2f%% | "
        "codec=%s(hw=%d) | frames=%llu | aud=%.1f/%.1f dBFS | sources=%u\n",
        lvm_state_string(t.state),
        t.active_source_id[0] ? t.active_source_id : "-",
        t.active_sender_ip[0] ? t.active_sender_ip : "-",
        t.width, t.height, t.fps, t.bitrate_mbps, t.latency_p50_ms, t.latency_p99_ms,
        t.packet_loss_pct, t.codec_name[0] ? t.codec_name : "-", t.codec_is_hardware,
        static_cast<unsigned long long>(t.frames_delivered),
        t.audio_peak_l_dbfs, t.audio_peak_r_dbfs, t.online_sources_count);
}

}  // namespace

int main(int argc, char** argv) {
    std::signal(SIGINT, on_sigint);
    std::signal(SIGTERM, on_sigint);

    LvmConfig cfg = lvm::Monitor::default_config();
    std::snprintf(cfg.config_path, sizeof(cfg.config_path), "none");
    bool port_explicit = false;
    bool interactive = false;
    int duration_sec = 0;
    std::string snapshot_path;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            print_usage();
            return 0;
        }
        if (arg == "--runtime-info") {
            const auto info = lvm::Monitor::runtime_info();
            std::printf("Monitor Version : %s\n", info.monitor_version);
            std::printf("LanVidSDK       : %s (abi_ok=%d)\n", info.sdk_version, info.sdk_abi_compatible);
            std::printf("Platform        : %s\n", info.platform_os);
            std::printf("SIMD            : %s\n", info.simd_info);
            std::printf("Codecs          : %s\n", info.supported_codecs_json);
            return info.sdk_abi_compatible ? 0 : 1;
        }
        if (arg == "--list-nics") {
            const auto nics = lvm::Monitor::list_network_interfaces(true);
            for (const auto& n : nics) {
                std::printf("  %-12s %-24s ipv4=%-15s up=%d type=%u speed=%uMbps\n",
                            n.system_name, n.friendly_name, n.ipv4, n.is_up, unsigned(n.type),
                            n.link_speed_mbps);
            }
            return 0;
        }
        if (arg == "--list-audio") {
            const auto devs = lvm::Monitor::list_audio_devices();
            for (const auto& d : devs) {
                std::printf("  %s id=\"%s\" name=\"%s\" %dHz %dch\n",
                            d.is_default ? "*" : " ", d.id, d.name, d.sample_rate, d.channels);
            }
            return 0;
        }
        if (arg == "--scan") {
            int ms = 400;
            if (i + 1 < argc && argv[i + 1][0] != '-') ms = std::atoi(argv[++i]);
            const auto peers = lvm::Monitor::scan_lan_peers(ms, 0);
            std::printf("Discovered %zu peer(s):\n", peers.size());
            for (const auto& p : peers) {
                std::printf("  %s:%u name=\"%s\" os=%s simd=%s rtt=%ums\n",
                            p.ip, unsigned(p.port), p.name, p.os, p.simd, p.rtt_ms);
            }
            return 0;
        }
        if (arg == "--mode" && i + 1 < argc) {
            const std::string m = argv[++i];
            if (m == "direct") cfg.mode = LVM_MODE_DIRECT_RECEIVER;
            else if (m == "demux") cfg.mode = LVM_MODE_MULTI_SOURCE_DEMUX;
            else {
                std::fprintf(stderr, "Unknown mode: %s\n", m.c_str());
                return 2;
            }
        } else if (arg == "--port" && i + 1 < argc) {
            cfg.video_port = uint16_t(std::atoi(argv[++i]));
            port_explicit = true;
        } else if (arg == "--bind" && i + 1 < argc) {
            std::snprintf(cfg.bind_ip, sizeof(cfg.bind_ip), "%s", argv[++i]);
        } else if (arg == "--name" && i + 1 < argc) {
            std::snprintf(cfg.device_name, sizeof(cfg.device_name), "%s", argv[++i]);
        } else if (arg == "--format" && i + 1 < argc) {
            const std::string f = argv[++i];
            cfg.output_format = (f == "rgba") ? LVM_PIXEL_RGBA8888 : LVM_PIXEL_BGRA8888;
        } else if (arg == "--select" && i + 1 < argc) {
            std::snprintf(cfg.preferred_source_id, sizeof(cfg.preferred_source_id), "%s", argv[++i]);
        } else if (arg == "--pin-ip" && i + 1 < argc) {
            std::snprintf(cfg.pinned_sender_ip, sizeof(cfg.pinned_sender_ip), "%s", argv[++i]);
        } else if (arg == "--no-audio") {
            cfg.enable_audio_output = 0;
        } else if (arg == "--no-discovery") {
            cfg.enable_discovery = 0;
        } else if (arg == "--no-mdns") {
            cfg.enable_mdns = 0;
        } else if (arg == "--snapshot" && i + 1 < argc) {
            snapshot_path = argv[++i];
        } else if (arg == "--duration" && i + 1 < argc) {
            duration_sec = std::atoi(argv[++i]);
        } else if (arg == "--interactive") {
            interactive = true;
        } else {
            std::fprintf(stderr, "Unknown argument: %s\n", arg.c_str());
            return 2;
        }
    }

    if (!port_explicit) {
        cfg.video_port = (cfg.mode == LVM_MODE_DIRECT_RECEIVER) ? 5000 : 5006;
    }

    lvm::Monitor mon;
    mon.on_event([](const LvmEvent& ev) {
        if (ev.type == LVM_EVENT_TELEMETRY) return;
        std::printf("[event] type=%d state=%s src=%s msg=%s\n",
                    ev.type, lvm_state_string(ev.state),
                    ev.source_id[0] ? ev.source_id : "-", ev.message);
    });

    const int rc = mon.start(cfg);
    if (rc != LVM_OK) {
        std::fprintf(stderr, "Failed to start monitor: %s (%d)\n", lvm_error_string(rc), rc);
        return 1;
    }

    const auto tel0 = mon.telemetry();
    std::printf("LanVid Monitor started | mode=%s | video=:%u | tally=:%u | qr=%s\n",
                cfg.mode == LVM_MODE_DIRECT_RECEIVER ? "direct" : "demux",
                unsigned(tel0.bound_video_port), unsigned(tel0.bound_tally_port),
                mon.connection_qr_uri().c_str());

    std::thread repl;
    if (interactive) {
        repl = std::thread([&]() {
            std::printf("Commands: sources | select <id> | pin <ip> | clear | idr | stats | "
                        "snapshot <ppm> | vol <f> | mute | unmute | qr | quit\n");
            std::string line;
            while (!g_stop.load(std::memory_order_acquire) && std::getline(std::cin, line)) {
                std::istringstream iss(line);
                std::string cmd;
                iss >> cmd;
                if (cmd.empty()) continue;
                if (cmd == "quit" || cmd == "exit") {
                    g_stop.store(true, std::memory_order_release);
                    break;
                } else if (cmd == "sources") {
                    print_sources(mon);
                } else if (cmd == "select") {
                    std::string id;
                    iss >> id;
                    std::printf("select(%s) -> %s\n", id.c_str(), lvm_error_string(mon.select_source(id)));
                } else if (cmd == "pin") {
                    std::string ip;
                    iss >> ip;
                    std::printf("pin(%s) -> %s\n", ip.c_str(), lvm_error_string(mon.select_pinned_ip(ip)));
                } else if (cmd == "clear") {
                    mon.clear_selection();
                } else if (cmd == "idr") {
                    mon.request_keyframe();
                } else if (cmd == "stats") {
                    print_telemetry(mon.telemetry());
                } else if (cmd == "snapshot") {
                    std::string p;
                    iss >> p;
                    std::printf("snapshot(%s) -> %s\n", p.c_str(), lvm_error_string(mon.save_snapshot(p)));
                } else if (cmd == "vol") {
                    float v = 1.0f;
                    iss >> v;
                    mon.set_audio_volume(v);
                } else if (cmd == "mute") {
                    mon.set_audio_mute(true);
                } else if (cmd == "unmute") {
                    mon.set_audio_mute(false);
                } else if (cmd == "qr") {
                    std::printf("QR URI: %s\n", mon.connection_qr_uri().c_str());
                } else {
                    std::printf("Unknown command: %s\n", cmd.c_str());
                }
            }
        });
    }

    const auto t_start = std::chrono::steady_clock::now();
    bool snap_saved = false;
    uint64_t last_seq = 0;

    while (!g_stop.load(std::memory_order_acquire)) {
        if (auto fg = mon.acquire_latest_frame(last_seq)) {
            last_seq = fg.view().frame_seq;
            if (!snap_saved && !snapshot_path.empty()) {
                fg.release();
                if (mon.save_snapshot(snapshot_path) == LVM_OK) {
                    std::printf("Saved snapshot to %s\n", snapshot_path.c_str());
                    snap_saved = true;
                }
            }
        }
        if (!interactive) {
            print_telemetry(mon.telemetry());
        }
        if (duration_sec > 0) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::steady_clock::now() - t_start).count();
            if (elapsed >= duration_sec) break;
        }
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }

    g_stop.store(true, std::memory_order_release);
    if (repl.joinable()) repl.join();
    mon.stop();
    return 0;
}
