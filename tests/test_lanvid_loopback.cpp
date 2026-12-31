#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include <lanvid/lanvid.hpp>

#include "lanvid_monitor/monitor_engine.hpp"

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                         \
    do {                                                                                    \
        if (!(cond)) {                                                                      \
            std::fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++g_failures;                                                                   \
        }                                                                                   \
    } while (0)

std::vector<uint8_t> make_solid_bgra(int w, int h, uint8_t b, uint8_t g, uint8_t r) {
    std::vector<uint8_t> out(size_t(w) * size_t(h) * 4u);
    for (size_t i = 0; i < size_t(w) * size_t(h); ++i) {
        out[i * 4 + 0] = b;
        out[i * 4 + 1] = g;
        out[i * 4 + 2] = r;
        out[i * 4 + 3] = 255;
    }
    return out;
}

template <typename Pred>
bool wait_until(Pred&& pred, int timeout_ms) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return pred();
}

void test_runtime_introspection() {
    CHECK(lvm_check_abi_compatibility(LVM_VERSION_MAJOR, LVM_VERSION_MINOR) == 1);
    const auto info = lvm::Monitor::runtime_info();
    CHECK(info.sdk_abi_compatible == 1);
    CHECK(info.sdk_version[0] != '\0');
    CHECK(info.simd_info[0] != '\0');
    CHECK(info.platform_os[0] != '\0');
    std::printf("[info] Monitor v%s | LanVidSDK v%s | OS=%s | SIMD=%s\n",
                info.monitor_version, info.sdk_version, info.platform_os, info.simd_info);
}

void test_direct_receiver_dct_audio_snapshot_and_watchdog() {
    lvm::Monitor mon;
    LvmConfig cfg = lvm::Monitor::default_config();
    cfg.mode = LVM_MODE_DIRECT_RECEIVER;
    cfg.video_port = 0;
    cfg.allow_ephemeral_port = 1;
    cfg.enable_discovery = 0;
    cfg.enable_mdns = 0;
    cfg.enable_audio_output = 0;  // keep test silent & deterministic on headless CI
    cfg.output_format = LVM_PIXEL_RGBA8888;
    cfg.signal_timeout_ms = 350;
    std::snprintf(cfg.config_path, sizeof(cfg.config_path), "none");

    std::atomic<int> ready_hits{0};
    std::atomic<int> lost_events{0};
    std::atomic<int> restored_events{0};
    mon.on_frame_ready([&](uint64_t, int32_t, int32_t) {
        ready_hits.fetch_add(1, std::memory_order_relaxed);
    });
    mon.on_event([&](const LvmEvent& ev) {
        if (ev.type == LVM_EVENT_SIGNAL_LOST) lost_events.fetch_add(1, std::memory_order_relaxed);
        if (ev.type == LVM_EVENT_SIGNAL_RESTORED) restored_events.fetch_add(1, std::memory_order_relaxed);
    });

    CHECK(mon.start(cfg) == LVM_OK);
    const uint16_t port = mon.telemetry().bound_video_port;
    CHECK(port > 0);
    CHECK(mon.state() == LVM_STATE_LISTENING);

    lanvid::Sender tx;
    auto scfg = lanvid::Sender::default_config("127.0.0.1", port);
    scfg.width = 160;
    scfg.height = 96;
    scfg.quality = 85;
    scfg.codec = LV_CODEC_LANVID_DCT;
    CHECK(tx.start(scfg).is_ok());

    const auto green = make_solid_bgra(160, 96, 20, 220, 30);
    std::vector<int16_t> pcm(240 * 2, 4000);
    for (int i = 0; i < 6; ++i) {
        CHECK(tx.push_frame(green.data(), 160, 96).is_ok());
        CHECK(tx.push_audio(pcm.data(), 240, 48000, 2, LV_AUDIO_FORMAT_PCM16).is_ok());
        std::this_thread::sleep_for(std::chrono::milliseconds(12));
    }

    CHECK(wait_until([&]() { return ready_hits.load() >= 3 && mon.state() == LVM_STATE_STREAMING; }, 2000));

    auto fg = mon.acquire_latest_frame(0);
    CHECK(bool(fg));
    if (fg) {
        CHECK(fg.view().width == 160 && fg.view().height == 96);
        CHECK(fg.view().pixel_format == LVM_PIXEL_RGBA8888);
        // RGBA output: green channel should dominate strongly
        const size_t mid = (size_t(48) * 160u + 80u) * 4u;
        CHECK(fg.view().data[mid + 1] > 180);
        CHECK(fg.view().data[mid + 0] < 90);
        CHECK(fg.view().data[mid + 2] < 90);
        fg.release();
    }

    const auto tel = mon.telemetry();
    CHECK(tel.state == LVM_STATE_STREAMING);
    CHECK(tel.frames_delivered >= 3);
    CHECK(tel.audio_packets > 0);

    // Snapshot test
    namespace fs = std::filesystem;
    const fs::path snap = fs::temp_directory_path() / "lvm_test_snap.ppm";
    std::error_code ec;
    fs::remove(snap, ec);
    CHECK(mon.save_snapshot(snap.string()) == LVM_OK);
    CHECK(fs::exists(snap));
    {
        std::ifstream in(snap, std::ios::binary);
        std::string magic;
        int sw = 0, sh = 0, smax = 0;
        in >> magic >> sw >> sh >> smax;
        CHECK(magic == "P6" && sw == 160 && sh == 96 && smax == 255);
    }
    fs::remove(snap, ec);

    // Stop sender -> watchdog must detect SignalLost within ~700 ms
    tx.stop();
    CHECK(wait_until([&]() { return mon.state() == LVM_STATE_SIGNAL_LOST && lost_events.load() >= 1; }, 2000));

    // Restart sender -> DirectReceiverBackend auto-recovers even when sender frame_id resets to 1
    CHECK(tx.start(scfg).is_ok());
    std::atomic<bool> stop_recovery_tx{false};
    std::thread recovery_feed([&]() {
        while (!stop_recovery_tx.load(std::memory_order_acquire)) {
            tx.push_frame(green.data(), 160, 96);
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
    });
    CHECK(wait_until([&]() { return mon.state() == LVM_STATE_STREAMING && restored_events.load() >= 1; }, 2500));
    stop_recovery_tx.store(true, std::memory_order_release);
    recovery_feed.join();

    tx.stop();
    mon.stop();
    CHECK(mon.state() == LVM_STATE_STOPPED);
}

void test_multicam_two_sources_selection_and_live_switch() {
    lvm::Monitor mon;
    LvmConfig cfg = lvm::Monitor::default_config();
    cfg.mode = LVM_MODE_MULTI_SOURCE_DEMUX;
    cfg.video_port = 0;
    cfg.tally_port = 0;
    cfg.allow_ephemeral_port = 1;
    cfg.enable_discovery = 0;
    cfg.enable_mdns = 0;
    cfg.enable_tally = 1;
    cfg.enable_audio_output = 0;
    cfg.output_format = LVM_PIXEL_BGRA8888;
    cfg.playout_delay_ms = 10;
    cfg.playout_fixed_mode = 1;
    cfg.auto_select_first_source = 1;
    std::snprintf(cfg.config_path, sizeof(cfg.config_path), "none");

    CHECK(mon.start(cfg) == LVM_OK);
    const uint16_t port = mon.telemetry().bound_video_port;
    CHECK(port > 0);

    // Launch TWO independent senders to the SAME Monitor demux port:
    //   Sender A -> bright RED  (BGRA: B=15, G=15, R=235)
    //   Sender B -> bright BLUE (BGRA: B=235, G=15, R=15)
    lanvid::Sender tx_a;
    lanvid::Sender tx_b;
    auto scfg = lanvid::Sender::default_config("127.0.0.1", port);
    scfg.width = 160;
    scfg.height = 96;
    scfg.quality = 85;
    scfg.codec = LV_CODEC_LANVID_DCT;
    CHECK(tx_a.start(scfg).is_ok());
    CHECK(tx_b.start(scfg).is_ok());

    const auto red = make_solid_bgra(160, 96, 15, 15, 235);
    const auto blue = make_solid_bgra(160, 96, 235, 15, 15);

    std::atomic<bool> stop_tx{false};
    std::thread feed([&]() {
        while (!stop_tx.load(std::memory_order_acquire)) {
            tx_a.push_frame(red.data(), 160, 96);
            tx_b.push_frame(blue.data(), 160, 96);
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
    });

    // Wait until Monitor discovers both senders in SourceRegistry
    CHECK(wait_until([&]() { return mon.list_sources().size() >= 2; }, 3000));
    const auto sources = mon.list_sources();
    CHECK(sources.size() >= 2);

    if (sources.size() >= 2) {
        const std::string id0 = sources[0].source_id;
        const std::string id1 = sources[1].source_id;

        auto sample_color = [&](const std::string& sid, uint8_t& out_b, uint8_t& out_r) -> bool {
            CHECK(mon.select_source(sid) == LVM_OK);
            uint64_t seq = 0;
            bool got = wait_until([&]() {
                if (auto fg = mon.acquire_latest_frame(seq)) {
                    const size_t mid = (size_t(fg.view().height / 2) * size_t(fg.view().width) +
                                        size_t(fg.view().width / 2)) *
                                       4u;
                    out_b = fg.view().data[mid + 0];
                    out_r = fg.view().data[mid + 2];
                    seq = fg.view().frame_seq;
                    return true;
                }
                return false;
            }, 2000);
            return got;
        };

        uint8_t b0 = 0, r0 = 0, b1 = 0, r1 = 0;
        CHECK(sample_color(id0, b0, r0));
        CHECK(sample_color(id1, b1, r1));
        std::printf("[info] Demux switch verified: %s(B=%u,R=%u) <-> %s(B=%u,R=%u)\n",
                    id0.c_str(), unsigned(b0), unsigned(r0), id1.c_str(), unsigned(b1), unsigned(r1));
        // One source must be strongly RED and the other strongly BLUE!
        const bool a_red_b_blue = (r0 > 180 && b0 < 80 && b1 > 180 && r1 < 80);
        const bool a_blue_b_red = (b0 > 180 && r0 < 80 && r1 > 180 && b1 < 80);
        CHECK(a_red_b_blue || a_blue_b_red);
    }

    stop_tx.store(true, std::memory_order_release);
    feed.join();
    tx_a.stop();
    tx_b.stop();
    mon.stop();
}

void test_direct_receiver_h264_codec() {
    const auto info = lvm::Monitor::runtime_info();
    const char* h264_pos = std::strstr(info.supported_codecs_json, "\"name\":\"H264\"");
    if (!h264_pos) h264_pos = std::strstr(info.supported_codecs_json, "H.264");
    const char* h264_end = h264_pos ? std::strchr(h264_pos, '}') : nullptr;
    const std::string h264_entry =
        (h264_pos && h264_end && h264_end > h264_pos)
            ? std::string(h264_pos, static_cast<size_t>(h264_end - h264_pos))
            : std::string();
    if (h264_entry.find("\"encoder\":true") == std::string::npos ||
        h264_entry.find("\"decoder\":true") == std::string::npos) {
        std::printf("[skip] H.264 encoder+decoder not available on this host\n");
        return;
    }

    lvm::Monitor mon;
    LvmConfig cfg = lvm::Monitor::default_config();
    cfg.mode = LVM_MODE_DIRECT_RECEIVER;
    cfg.video_port = 0;
    cfg.allow_ephemeral_port = 1;
    cfg.enable_discovery = 0;
    cfg.enable_mdns = 0;
    cfg.enable_audio_output = 0;
    cfg.output_format = LVM_PIXEL_BGRA8888;
    std::snprintf(cfg.config_path, sizeof(cfg.config_path), "none");

    CHECK(mon.start(cfg) == LVM_OK);
    const uint16_t port = mon.telemetry().bound_video_port;
    CHECK(port > 0);

    lanvid::Sender tx;
    auto scfg = lanvid::Sender::default_config("127.0.0.1", port);
    scfg.width = 320;
    scfg.height = 180;
    scfg.fps = 30.0;
    scfg.codec = LV_CODEC_H264;
    scfg.bitrate_kbps = 4000;
    scfg.keyframe_interval = 15;
    if (!tx.start(scfg).is_ok()) {
        std::printf("[skip] H.264 encoder unavailable on this host\n");
        mon.stop();
        return;
    }

    const auto cyan = make_solid_bgra(320, 180, 220, 220, 20);
    for (int i = 0; i < 12; ++i) {
        tx.push_frame(cyan.data(), 320, 180);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    CHECK(wait_until([&]() { return mon.telemetry().frames_delivered >= 2; }, 2500));
    auto fg = mon.acquire_latest_frame(0);
    CHECK(bool(fg));
    if (fg) {
        CHECK(fg.view().width == 320 && fg.view().height == 180);
        CHECK(fg.view().codec == LVM_CODEC_H264);
        fg.release();
    }
    const auto tel = mon.telemetry();
    std::printf("[info] H.264 loopback: codec=%s hw=%d backend=\"%s\" frames=%llu\n",
                tel.codec_name, tel.codec_is_hardware, tel.codec_backend,
                static_cast<unsigned long long>(tel.frames_delivered));

    tx.stop();
    mon.stop();
}

void test_dual_port_lan_discovery() {
    lvm::Monitor mon;
    LvmConfig cfg = lvm::Monitor::default_config();
    cfg.mode = LVM_MODE_MULTI_SOURCE_DEMUX;
    cfg.video_port = 0;
    cfg.tally_port = 0;
    cfg.allow_ephemeral_port = 1;
    cfg.enable_discovery = 1;
    cfg.discovery_port_video = 15223;
    cfg.discovery_port_legacy = 15299;
    cfg.enable_mdns = 0;
    cfg.enable_tally = 0;
    cfg.enable_audio_output = 0;
    std::snprintf(cfg.device_name, sizeof(cfg.device_name), "MonitorLoopbackNode");
    std::snprintf(cfg.config_path, sizeof(cfg.config_path), "none");

    CHECK(mon.start(cfg) == LVM_OK);
    const uint16_t vport = mon.telemetry().bound_video_port;
    CHECK(vport > 0);

    auto has_self = [&](const std::vector<LvmLanPeer>& peers) {
        for (const auto& p : peers) {
            if (p.port == vport && std::strcmp(p.name, "MonitorLoopbackNode") == 0) return true;
        }
        return false;
    };

    const auto p_video = lvm::Monitor::scan_lan_peers(300, 15223);
    const auto p_legacy = lvm::Monitor::scan_lan_peers(300, 15299);
    CHECK(has_self(p_video));
    CHECK(has_self(p_legacy));

    mon.stop();
}

void test_fixed_delay_vs_auto_both_modes() {
    using Clock = std::chrono::steady_clock;
    auto now_us = []() {
        return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                            Clock::now().time_since_epoch())
                            .count());
    };

    for (LvmMode mode : {LVM_MODE_MULTI_SOURCE_DEMUX, LVM_MODE_DIRECT_RECEIVER}) {
        lvm::Monitor mon;
        LvmConfig cfg = lvm::Monitor::default_config();
        cfg.mode = mode;
        cfg.output_format = LVM_PIXEL_BGRA8888;
        cfg.video_port = 0;
        cfg.tally_port = 0;
        cfg.allow_ephemeral_port = 1;
        cfg.enable_discovery = 0;
        cfg.enable_mdns = 0;
        cfg.enable_tally = 0;
        cfg.enable_audio_output = 0;
        cfg.playout_delay_ms = 180;
        cfg.playout_fixed_mode = 1;
        std::snprintf(cfg.config_path, sizeof(cfg.config_path), "none");

        CHECK(mon.start(cfg) == LVM_OK);
        const uint16_t port = mon.telemetry().bound_video_port;
        CHECK(port > 0);

        lanvid::Sender tx;
        auto scfg = lanvid::Sender::default_config("127.0.0.1", port);
        scfg.width = 160;
        scfg.height = 96;
        scfg.fps = 30.0;
        scfg.quality = 80;
        scfg.codec = LV_CODEC_LANVID_DCT;
        CHECK(tx.start(scfg).is_ok());

        const auto red = make_solid_bgra(160, 96, 15, 15, 235);
        const auto blue = make_solid_bgra(160, 96, 235, 15, 15);

        std::atomic<uint64_t> flip_send_us{0};
        std::atomic<bool> stop_tx{false};
        std::thread feed([&]() {
            for (int i = 0; i < 45 && !stop_tx.load(std::memory_order_acquire); ++i) {
                if (i == 18) flip_send_us.store(now_us(), std::memory_order_release);
                tx.push_frame((i < 18) ? red.data() : blue.data(), 160, 96);
                std::this_thread::sleep_for(std::chrono::milliseconds(30));
            }
        });

        uint64_t seq = 0;
        double fixed_flip_ms = -1.0;
        const uint64_t deadline = now_us() + 2'500'000ull;
        while (now_us() < deadline && fixed_flip_ms < 0.0) {
            if (auto fg = mon.acquire_latest_frame(seq)) {
                seq = fg.view().frame_seq;
                const size_t mid = (size_t(fg.view().height / 2) * size_t(fg.view().width) +
                                    size_t(fg.view().width / 2)) *
                                   4u;
                const uint8_t b = fg.view().data[mid + 0];
                const uint8_t r = fg.view().data[mid + 2];
                const uint64_t fsu = flip_send_us.load(std::memory_order_acquire);
                if (fsu > 0 && b > 170 && r < 80) {
                    fixed_flip_ms = double(now_us() - fsu) / 1000.0;
                }
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        }
        const auto tel_fixed = mon.telemetry();
        std::printf("[info] Fixed 180ms (%s): measured_flip=%.1fms eff_buf=%.1fms queued=%u\n",
                    mode == LVM_MODE_DIRECT_RECEIVER ? "Direct" : "Demux", fixed_flip_ms,
                    tel_fixed.effective_playout_ms, unsigned(tel_fixed.playout_queued_frames));
        CHECK(fixed_flip_ms >= 140.0 && fixed_flip_ms <= 320.0);
        CHECK(tel_fixed.effective_playout_ms >= 175.0 && tel_fixed.effective_playout_ms <= 185.0);

        // Toggle live from Fixed 180 ms -> Auto Adaptive: effective buffer must drop to low-latency floor!
        CHECK(mon.set_playout_delay(180, false) == LVM_OK);
        const auto tel_auto = mon.telemetry();
        std::printf("[info] Live Auto switch (%s): eff_buf=%.1fms jitter=%.1fms\n",
                    mode == LVM_MODE_DIRECT_RECEIVER ? "Direct" : "Demux",
                    tel_auto.effective_playout_ms, tel_auto.playout_jitter_ms);
        CHECK(tel_auto.playout_fixed_mode == 0);
        // Auto = clamp(3 x jitter + 10 ms floor): it must leave the fixed 180 ms buffer and track the measured jitter.
        // A flat `< 80 ms` only holds on quiet hosts; sanitizer builds on shared CI VMs measure 30+ ms of jitter.
        CHECK(tel_auto.effective_playout_ms < tel_fixed.effective_playout_ms);
        CHECK(tel_auto.effective_playout_ms < 80.0 ||
              tel_auto.effective_playout_ms <= tel_auto.playout_jitter_ms * 3.0 + 10.0 + 1.0);

        stop_tx.store(true, std::memory_order_release);
        feed.join();
        tx.stop();
        mon.stop();
    }
}

void test_highres_4k_portrait_zero_striping_and_res_switch() {
#if defined(__SANITIZE_THREAD__) || defined(__SANITIZE_ADDRESS__)
    constexpr bool kUnderTsan = true;
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer) || __has_feature(address_sanitizer)
    constexpr bool kUnderTsan = true;
#else
    constexpr bool kUnderTsan = false;
#endif
#else
    constexpr bool kUnderTsan = false;
#endif
    // 1. Portrait 4K (2160x3840, 240 DCT slices) must have 0 horizontal striping artifacts.
    // Under TSan (15-20x instrumented memory overhead on 33 MB frames), exercise 640x960 Portrait
    // (60 horizontal slices) to verify full multi-slice race-freedom without false UDP timeouts.
    {
        const bool in_ci = (std::getenv("CI") != nullptr);
        const int test_w = kUnderTsan ? 640 : 2160;
        const int test_h = kUnderTsan ? 960 : 3840;
        const int target_rx = kUnderTsan ? 4 : 8;
        const int frame_gap_ms = kUnderTsan ? 80 : (in_ci ? 70 : 35);

        lvm::Monitor mon;
        LvmConfig cfg = lvm::Monitor::default_config();
        cfg.mode = LVM_MODE_MULTI_SOURCE_DEMUX;
        cfg.output_format = LVM_PIXEL_BGRA8888;
        cfg.video_port = 0;
        cfg.tally_port = 0;
        cfg.allow_ephemeral_port = 1;
        cfg.enable_discovery = 0;
        cfg.enable_mdns = 0;
        cfg.enable_tally = 0;
        cfg.enable_audio_output = 0;
        cfg.conceal_mode = LVM_CONCEAL_GRAY;
        cfg.playout_delay_ms = kUnderTsan ? 200 : (in_ci ? 110 : 33);
        cfg.playout_fixed_mode = 1;
        std::snprintf(cfg.config_path, sizeof(cfg.config_path), "none");

        CHECK(mon.start(cfg) == LVM_OK);
        const uint16_t port = mon.telemetry().bound_video_port;

        lanvid::Sender tx;
        auto scfg = lanvid::Sender::default_config("127.0.0.1", port);
        scfg.width = test_w;
        scfg.height = test_h;
        scfg.fps = 30.0;
        scfg.quality = 80;
        scfg.codec = LV_CODEC_LANVID_DCT;
        CHECK(tx.start(scfg).is_ok());

        // Textured high-entropy pattern (never gray)
        std::vector<uint8_t> frame(size_t(test_w) * size_t(test_h) * 4u);
        uint32_t s = 987654321u;
        for (size_t i = 0; i < size_t(test_w) * size_t(test_h); ++i) {
            s ^= s << 13; s ^= s >> 17; s ^= s << 5;
            frame[i * 4 + 0] = uint8_t(20 + ((s >> 16) & 40));
            frame[i * 4 + 1] = uint8_t(30 + ((s >> 8) & 40));
            frame[i * 4 + 2] = uint8_t(175 + (s & 45));
            frame[i * 4 + 3] = 255;
        }

        std::atomic<bool> stop_feed{false};
        std::thread feed([&]() {
            for (int i = 0; i < 40 && !stop_feed.load(std::memory_order_acquire); ++i) {
                tx.push_frame(frame.data(), test_w, test_h);
                std::this_thread::sleep_for(std::chrono::milliseconds(frame_gap_ms));
            }
        });

        uint64_t seq = 0;
        int rx_frames = 0;
        int striped_frames = 0;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(10000);
        while (std::chrono::steady_clock::now() < deadline && rx_frames < target_rx) {
            if (auto fg = mon.acquire_latest_frame(seq)) {
                seq = fg.view().frame_seq;
                ++rx_frames;
                int bad = 0;
                for (int y = 0; y < fg.view().height; y += 16) {
                    const uint8_t* p = fg.view().data + size_t(y) * size_t(fg.view().stride) +
                                       size_t(fg.view().width / 2) * 4u;
                    if (p[2] < 130 || p[1] > 105 || p[0] > 105) ++bad;
                }
                if (bad > 0) ++striped_frames;
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        }
        stop_feed.store(true, std::memory_order_release);
        feed.join();
        const auto tel4k = mon.telemetry();
        std::printf("[info] Demux High-Res Portrait %dx%d DCT: rx=%d striped=%d pkts=%llu conc=%llu late=%llu\n",
                    test_w, test_h, rx_frames, striped_frames, (unsigned long long)tel4k.packets_total,
                    (unsigned long long)tel4k.frames_concealed, (unsigned long long)tel4k.late_packets);
        CHECK(rx_frames >= 3);
        CHECK(striped_frames == 0);
        tx.stop();
        mon.stop();
    }

    // 2. Seamless resolution switch via new ephemeral port (mimics LanVid Camera 720p -> 1080p)
    {
        lvm::Monitor mon;
        LvmConfig cfg = lvm::Monitor::default_config();
        cfg.mode = LVM_MODE_MULTI_SOURCE_DEMUX;
        cfg.video_port = 0;
        cfg.tally_port = 0;
        cfg.allow_ephemeral_port = 1;
        cfg.enable_discovery = 0;
        cfg.enable_mdns = 0;
        cfg.enable_tally = 0;
        cfg.enable_audio_output = 0;
        cfg.playout_delay_ms = 16;
        cfg.playout_fixed_mode = 1;
        std::snprintf(cfg.config_path, sizeof(cfg.config_path), "none");

        CHECK(mon.start(cfg) == LVM_OK);
        const uint16_t port = mon.telemetry().bound_video_port;

        auto push_res = [&](int w, int h, int count) {
            lanvid::Sender tx;
            auto scfg = lanvid::Sender::default_config("127.0.0.1", port);
            scfg.width = w; scfg.height = h; scfg.fps = 30.0; scfg.quality = 80;
            scfg.codec = LV_CODEC_LANVID_DCT;
            CHECK(tx.start(scfg).is_ok());
            const auto img = make_solid_bgra(w, h, 30, 180, 40);
            for (int i = 0; i < count; ++i) {
                tx.push_frame(img.data(), w, h);
                std::this_thread::sleep_for(std::chrono::milliseconds(25));
            }
            tx.stop();
        };

        std::thread feed([&]() {
            push_res(1280, 720, 10);
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            push_res(1920, 1080, 20);
        });

        uint64_t seq = 0;
        bool saw_720 = false;
        bool saw_1080 = false;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(5000);
        while (std::chrono::steady_clock::now() < deadline && !(saw_720 && saw_1080)) {
            if (auto fg = mon.acquire_latest_frame(seq)) {
                seq = fg.view().frame_seq;
                if (fg.view().width == 1280 && fg.view().height == 720) saw_720 = true;
                if (fg.view().width == 1920 && fg.view().height == 1080) saw_1080 = true;
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        }
        feed.join();
        std::printf("[info] Demux ResSwitch 720p->1080p: saw_720=%d saw_1080=%d\n",
                    saw_720 ? 1 : 0, saw_1080 ? 1 : 0);
        CHECK(saw_720);
        CHECK(saw_1080);
        mon.stop();
    }
}

}  // namespace

int main() {
    test_runtime_introspection();
    test_direct_receiver_dct_audio_snapshot_and_watchdog();
    test_direct_receiver_h264_codec();
    test_multicam_two_sources_selection_and_live_switch();
    test_dual_port_lan_discovery();
    test_fixed_delay_vs_auto_both_modes();
    test_highres_4k_portrait_zero_striping_and_res_switch();

    if (g_failures == 0) {
        std::printf("[PASS] test_lanvid_loopback\n");
        return 0;
    }
    std::fprintf(stderr, "[FAIL] test_lanvid_loopback: %d failure(s)\n", g_failures);
    return 1;
}
