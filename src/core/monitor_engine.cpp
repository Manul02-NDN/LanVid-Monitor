#include "core/monitor_engine.hpp"

#include <algorithm>
#include <chrono>

#include <lanvid/lanvid_sdk.h>

#include "common/util.hpp"
#include "config/config_store.hpp"
#include "discovery/nic_manager.hpp"
#include "stream/direct_receiver_backend.hpp"
#include "stream/multicam_selector_backend.hpp"
#include "telemetry/stats_aggregator.hpp"

namespace lvm {

MonitorEngine::MonitorEngine() {
    default_config(cfg_);
}

MonitorEngine::~MonitorEngine() {
    stop();
    if (sdk_initialized_) {
        lv_shutdown();
        sdk_initialized_ = false;
    }
}

void MonitorEngine::default_config(LvmConfig& cfg) {
    cfg = LvmConfig{};
    cfg.mode = LVM_MODE_MULTI_SOURCE_DEMUX;
    detail::copy_cstr(cfg.bind_ip, "0.0.0.0");
    cfg.video_port = 5006;
    cfg.tally_port = 5022;
    cfg.discovery_port_video = 5023;
    cfg.discovery_port_legacy = 5099;
    cfg.allow_ephemeral_port = 0;
    cfg.enable_discovery = 1;
    cfg.enable_mdns = 1;
    cfg.enable_tally = 1;
    cfg.enable_tally_indicator = 0;
    detail::copy_cstr(cfg.device_name, "LanVid Monitor");
#if defined(__linux__)
    cfg.output_format = LVM_PIXEL_RGBA8888;
#else
    cfg.output_format = LVM_PIXEL_BGRA8888;
#endif
    cfg.max_slots = 16;
    cfg.decode_threads = 0;
    cfg.conceal_mode = LVM_CONCEAL_PREV_FRAME;
    cfg.playout_delay_ms = 33;
    cfg.playout_fixed_mode = 1;
    cfg.signal_timeout_ms = 1500;
    cfg.switch_timeout_ms = 2000;
    cfg.auto_select_first_source = 1;
    cfg.enable_audio_output = 1;
    cfg.audio_target_ms = 12.0;
    cfg.audio_volume = 1.0f;
    cfg.audio_muted = 0;
}

LvmErrorCode MonitorEngine::runtime_info(LvmRuntimeInfo& out) {
    out = LvmRuntimeInfo{};
    detail::copy_cstr(out.monitor_version, LVM_VERSION_STRING);
    detail::copy_cstr(out.platform_os, detail::current_platform_os());

    if (lv_init() < 0) {
        return LVM_ERR_SDK_INIT;
    }
    const char* ver = lv_get_version_string();
    detail::copy_cstr(out.sdk_version, ver ? ver : "unknown");
    out.sdk_abi_compatible =
        lv_check_abi_compatibility(LV_SDK_VERSION_MAJOR, LV_SDK_VERSION_MINOR) ? 1 : 0;
    const char* simd = lv_get_cpu_simd_info();
    detail::copy_cstr(out.simd_info, simd ? simd : "unknown");
    char* codecs = lv_get_supported_codecs();
    if (codecs) {
        detail::copy_cstr(out.supported_codecs_json, codecs);
        lv_free_string(codecs);
    } else {
        detail::copy_cstr(out.supported_codecs_json, "[]");
    }
    lv_shutdown();
    return LVM_OK;
}

LvmErrorCode MonitorEngine::start(const LvmConfig& cfg) {
    std::lock_guard<std::mutex> lk(api_mu_);
    if (running_.load(std::memory_order_acquire)) {
        return LVM_ERR_ALREADY_RUNNING;
    }

    if (!sdk_initialized_) {
        if (lv_init() < 0) {
            watchdog_.set_error(detail::now_steady_us());
            events_.emit(LVM_EVENT_ERROR, LVM_STATE_ERROR, LVM_ERR_SDK_INIT, "",
                         "Failed to initialize LanVidSDK");
            return LVM_ERR_SDK_INIT;
        }
        sdk_initialized_ = true;
    }

    if (!lv_check_abi_compatibility(LV_SDK_VERSION_MAJOR, LV_SDK_VERSION_MINOR)) {
        watchdog_.set_error(detail::now_steady_us());
        events_.emit(LVM_EVENT_ERROR, LVM_STATE_ERROR, LVM_ERR_SDK_ABI, "",
                     "LanVidSDK ABI version mismatch");
        return LVM_ERR_SDK_ABI;
    }

    cfg_ = cfg;
    if (cfg_.bind_ip[0] == '\0') detail::copy_cstr(cfg_.bind_ip, "0.0.0.0");
    if (cfg_.device_name[0] == '\0') detail::copy_cstr(cfg_.device_name, "LanVid Monitor");
    cfg_.max_slots = std::clamp<uint32_t>(cfg_.max_slots ? cfg_.max_slots : 16u, 1u, 16u);
    cfg_.playout_delay_ms =
        std::clamp<uint32_t>(cfg_.playout_delay_ms ? cfg_.playout_delay_ms : 33u, 5u, 500u);
    cfg_.signal_timeout_ms = cfg_.signal_timeout_ms ? cfg_.signal_timeout_ms : 1500u;
    cfg_.switch_timeout_ms = cfg_.switch_timeout_ms ? cfg_.switch_timeout_ms : 2000u;
    cfg_.audio_volume = std::clamp(cfg_.audio_volume, 0.0f, 1.5f);

    audio_enabled_.store(cfg_.enable_audio_output != 0, std::memory_order_release);
    audio_volume_.store(cfg_.audio_volume, std::memory_order_release);
    audio_muted_.store(cfg_.audio_muted != 0, std::memory_order_release);
    {
        std::lock_guard<std::mutex> alk(audio_mu_);
        audio_device_id_ = cfg_.audio_device_id;
    }

    const uint64_t now = detail::now_steady_us();
    watchdog_.reset();
    watchdog_.configure({cfg_.signal_timeout_ms, cfg_.switch_timeout_ms, 500});
    emit_watchdog_events(watchdog_.set_starting(now), "");

    mailbox_.clear();
    registry_.clear();
    delivered_frames_.store(0, std::memory_order_release);

    std::unique_ptr<IVideoStreamBackend> backend;
    if (cfg_.mode == LVM_MODE_DIRECT_RECEIVER) {
        backend = std::make_unique<DirectReceiverBackend>();
    } else {
        backend = std::make_unique<MultiCamSelectorBackend>();
    }

    const LvmErrorCode rc = backend->start(
        cfg_, &mailbox_,
        [this](const std::string& sid, uint64_t seq, int32_t w, int32_t h, uint64_t ts) {
            handle_frame_published(sid, seq, w, h, ts);
        });
    if (rc != LVM_OK) {
        emit_watchdog_events(watchdog_.set_error(detail::now_steady_us()), "");
        events_.emit(LVM_EVENT_ERROR, LVM_STATE_ERROR, rc, "",
                     "Failed to start LanVid stream backend");
        return rc;
    }

    const uint16_t bound_vport = backend->bound_video_port();
    const uint16_t bound_tport = backend->bound_tally_port();
    {
        std::lock_guard<std::mutex> blk(backend_mu_);
        backend_ = std::move(backend);
    }

    if (cfg_.enable_discovery &&
        (cfg_.discovery_port_video != 0 || cfg_.discovery_port_legacy != 0)) {
        lan_adv_.start(bound_vport, cfg_.device_name, cfg_.discovery_port_video,
                       cfg_.discovery_port_legacy, cfg_.bind_ip);
    }

    if (cfg_.enable_mdns && bound_vport != 0) {
        std::vector<std::pair<std::string, std::string>> txt = {
            {"role", "video"},
            {"ver", lv_get_version_string() ? lv_get_version_string() : "3.0.0"},
        };
        if (bound_tport != 0) {
            txt.emplace_back("tally", std::to_string(bound_tport));
        }
        mdns_adv_.start(cfg_.device_name, bound_vport, txt, "_lanvid._udp");
    }

    if (cfg_.pinned_sender_ip[0] != '\0') {
        registry_.select_by_ip(cfg_.pinned_sender_ip);
    } else if (cfg_.preferred_source_id[0] != '\0') {
        registry_.select(cfg_.preferred_source_id);
        std::lock_guard<std::mutex> blk(backend_mu_);
        if (backend_) backend_->select_source(cfg_.preferred_source_id);
    }

    if (audio_enabled_.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> alk(audio_mu_);
        start_audio_output_locked();
    }

    stop_service_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);
    emit_watchdog_events(watchdog_.set_listening(detail::now_steady_us()), "");

    service_thread_ = std::thread(&MonitorEngine::service_loop, this);
    return LVM_OK;
}

void MonitorEngine::stop() {
    std::lock_guard<std::mutex> lk(api_mu_);
    const bool was_running = running_.exchange(false, std::memory_order_acq_rel);

    // 1. Stop service thread first.
    stop_service_.store(true, std::memory_order_release);
    if (service_thread_.joinable()) service_thread_.join();

    // 2. Stop LAN / mDNS discovery advertisers.
    mdns_adv_.stop();
    lan_adv_.stop();

    // 3. Stop audio output BEFORE backend so RT audio thread never accesses a destroyed receiver.
    {
        std::lock_guard<std::mutex> alk(audio_mu_);
        stop_audio_output_locked();
    }

    // 4. Stop and destroy video stream backend outside backend_mu_ lock.
    std::unique_ptr<IVideoStreamBackend> dead_backend;
    {
        std::lock_guard<std::mutex> blk(backend_mu_);
        dead_backend = std::move(backend_);
    }
    if (dead_backend) {
        dead_backend->stop();
        dead_backend.reset();
    }

    // 5. Clear future frame visibility without invalidating in-flight reader leases.
    mailbox_.clear();

    if (was_running) {
        emit_watchdog_events(watchdog_.set_stopped(detail::now_steady_us()), "");
    }
}

bool MonitorEngine::start_audio_output_locked() {
    stop_audio_output_locked();
    bool supports_pull = false;
    {
        std::lock_guard<std::mutex> blk(backend_mu_);
        supports_pull = (backend_ && backend_->supports_pcm_audio_pull());
    }
    if (!supports_pull) return false;

    auto out = IAudioOutput::create();
    if (!out) return false;
    out->set_volume(audio_volume_.load(std::memory_order_relaxed));
    out->set_mute(audio_muted_.load(std::memory_order_relaxed));

    const bool ok = out->start(audio_device_id_, [this](int16_t* stereo_pcm16, int frames) -> int {
        std::lock_guard<std::mutex> blk(backend_mu_);
        if (!backend_ || !backend_->is_running()) return 0;
        return backend_->pop_audio_pcm16(stereo_pcm16, frames);
    });
    if (!ok) return false;
    audio_out_ = std::move(out);
    return true;
}

void MonitorEngine::stop_audio_output_locked() {
    if (audio_out_) {
        audio_out_->stop();
        audio_out_.reset();
    }
}

void MonitorEngine::handle_frame_published(const std::string& source_id, uint64_t seq, int32_t w,
                                           int32_t h, uint64_t now_us) {
    delivered_frames_.fetch_add(1, std::memory_order_relaxed);
    const auto outcome = watchdog_.on_frame_received(source_id, now_us);
    emit_watchdog_events(outcome, source_id);

    LvmFrameReadyCallback cb = nullptr;
    void* ud = nullptr;
    {
        std::lock_guard<std::mutex> lk(frame_cb_mu_);
        cb = frame_cb_;
        ud = frame_cb_ud_;
    }
    if (cb) {
        cb(seq, w, h, ud);
    }
}

void MonitorEngine::emit_watchdog_events(const WatchdogOutcome& outcome,
                                         const std::string& source_id) {
    if (outcome.signal_lost) {
        events_.emit(LVM_EVENT_SIGNAL_LOST, outcome.current_state, LVM_OK, source_id,
                     "Signal lost from active video source");
    }
    if (outcome.signal_restored) {
        events_.emit(LVM_EVENT_SIGNAL_RESTORED, outcome.current_state, LVM_OK, source_id,
                     "Signal restored on active video source");
    }
    if (outcome.state_changed) {
        events_.emit(LVM_EVENT_STATE_CHANGED, outcome.current_state, LVM_OK, source_id,
                     lvm_state_string(outcome.current_state));
    }
}

void MonitorEngine::service_loop() {
    uint64_t last_telemetry_us = 0;
    while (!stop_service_.load(std::memory_order_acquire)) {
        const uint64_t now = detail::now_steady_us();

        std::vector<LvmSourceInfo> observed;
        {
            std::lock_guard<std::mutex> blk(backend_mu_);
            if (backend_) {
                backend_->service(now);
                observed = backend_->query_sources();
            }
        }

        if (registry_.sync_observed(observed, now)) {
            events_.emit(LVM_EVENT_SOURCES_UPDATED, watchdog_.state(), LVM_OK,
                         registry_.selected_id(), "Video source list updated");
        }

        if (auto auto_sid =
                registry_.maybe_auto_select(cfg_.auto_select_first_source != 0, cfg_.preferred_source_id)) {
            {
                std::lock_guard<std::mutex> blk(backend_mu_);
                if (backend_) backend_->select_source(*auto_sid);
            }
            emit_watchdog_events(watchdog_.begin_source_switch(*auto_sid, now), *auto_sid);
            events_.emit(LVM_EVENT_SOURCE_SELECTED, watchdog_.state(), LVM_OK, *auto_sid,
                         "Auto-selected video source");
        }

        const auto tick_res = watchdog_.tick(now);
        if (tick_res.request_idr) {
            std::lock_guard<std::mutex> blk(backend_mu_);
            if (backend_) backend_->request_keyframe();
        }
        emit_watchdog_events(tick_res, registry_.selected_id());

        if (now >= last_telemetry_us + 250'000ull) {
            last_telemetry_us = now;
            events_.emit(LVM_EVENT_TELEMETRY, watchdog_.state(), LVM_OK, registry_.selected_id(),
                         "Telemetry updated");
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

LvmConfig MonitorEngine::config() const {
    std::lock_guard<std::mutex> lk(api_mu_);
    return cfg_;
}

LvmErrorCode MonitorEngine::save_config(const std::string& path_override) const {
    LvmConfig snap{};
    {
        std::lock_guard<std::mutex> lk(api_mu_);
        snap = cfg_;
    }
    if (snap.video_port == 0) {
        snap.video_port = (snap.mode == LVM_MODE_DIRECT_RECEIVER) ? 5000 : 5006;
    }
    const std::string sel = registry_.selected_id();
    if (!sel.empty()) {
        detail::copy_cstr(snap.preferred_source_id, sel);
    }
    const std::string target = path_override.empty() ? std::string(snap.config_path) : path_override;
    return ConfigStore::save(target, snap) ? LVM_OK : LVM_ERR_IO;
}

LvmErrorCode MonitorEngine::set_bind_interface(const std::string& ipv4) {
    LvmConfig next{};
    bool was_running = false;
    {
        std::lock_guard<std::mutex> lk(api_mu_);
        detail::copy_cstr(cfg_.bind_ip, ipv4.empty() ? "0.0.0.0" : ipv4);
        next = cfg_;
        was_running = running_.load(std::memory_order_acquire);
    }
    if (was_running) {
        stop();
        return start(next);
    }
    return LVM_OK;
}

std::string MonitorEngine::connection_qr_uri() const {
    std::string bind_ip;
    std::string dev_name;
    uint16_t vport = 0;
    uint16_t tport = 0;
    {
        std::lock_guard<std::mutex> lk(api_mu_);
        bind_ip = cfg_.bind_ip;
        dev_name = cfg_.device_name;
    }
    {
        std::lock_guard<std::mutex> blk(backend_mu_);
        if (backend_) {
            vport = backend_->bound_video_port();
            tport = backend_->bound_tally_port();
        }
    }
    if (vport == 0) vport = 5006;
    const std::string ip = NicManager::resolve_advertised_ipv4(bind_ip);
    return SourceRegistry::build_qr_uri(ip, vport, tport, dev_name);
}

std::vector<LvmSourceInfo> MonitorEngine::list_sources() const {
    return registry_.list();
}

LvmErrorCode MonitorEngine::get_selected_source(LvmSourceInfo& out) const {
    auto sel = registry_.selected();
    if (!sel) return LVM_ERR_NOT_FOUND;
    out = *sel;
    return LVM_OK;
}

LvmErrorCode MonitorEngine::select_source(const std::string& source_id) {
    if (source_id.empty()) return LVM_ERR_INVALID_ARG;
    if (!running_.load(std::memory_order_acquire)) return LVM_ERR_NOT_RUNNING;

    LvmErrorCode rc = LVM_OK;
    {
        std::lock_guard<std::mutex> blk(backend_mu_);
        if (!backend_) return LVM_ERR_NOT_RUNNING;
        rc = backend_->select_source(source_id);
    }
    if (rc != LVM_OK) return rc;

    mailbox_.clear();
    registry_.select(source_id);
    {
        std::lock_guard<std::mutex> lk(api_mu_);
        detail::copy_cstr(cfg_.preferred_source_id, source_id);
    }
    const uint64_t now = detail::now_steady_us();
    emit_watchdog_events(watchdog_.begin_source_switch(source_id, now), source_id);
    events_.emit(LVM_EVENT_SOURCE_SELECTED, watchdog_.state(), LVM_OK, source_id,
                 "Selected active video resource");
    return LVM_OK;
}

LvmErrorCode MonitorEngine::select_pinned_ip(const std::string& sender_ip) {
    if (sender_ip.empty()) return LVM_ERR_INVALID_ARG;
    {
        std::lock_guard<std::mutex> lk(api_mu_);
        detail::copy_cstr(cfg_.pinned_sender_ip, sender_ip);
    }
    {
        std::lock_guard<std::mutex> blk(backend_mu_);
        if (backend_) {
            const LvmErrorCode rc = backend_->pin_sender_ip(sender_ip);
            if (rc != LVM_OK) return rc;
        }
    }
    registry_.select_by_ip(sender_ip);
    const std::string sel = registry_.selected_id();
    if (!sel.empty() && running_.load(std::memory_order_acquire)) {
        return select_source(sel);
    }
    return LVM_OK;
}

LvmErrorCode MonitorEngine::clear_selection() {
    {
        std::lock_guard<std::mutex> lk(api_mu_);
        cfg_.preferred_source_id[0] = '\0';
        cfg_.pinned_sender_ip[0] = '\0';
    }
    registry_.clear_selection();
    mailbox_.clear();
    {
        std::lock_guard<std::mutex> blk(backend_mu_);
        if (backend_) backend_->clear_selection();
    }
    if (running_.load(std::memory_order_acquire)) {
        emit_watchdog_events(watchdog_.set_listening(detail::now_steady_us()), "");
    }
    return LVM_OK;
}

LvmErrorCode MonitorEngine::request_keyframe() {
    std::lock_guard<std::mutex> blk(backend_mu_);
    if (!backend_) return LVM_ERR_NOT_RUNNING;
    return backend_->request_keyframe();
}

void MonitorEngine::set_frame_ready_callback(LvmFrameReadyCallback cb, void* user_data) {
    std::lock_guard<std::mutex> lk(frame_cb_mu_);
    frame_cb_ = cb;
    frame_cb_ud_ = user_data;
}

int MonitorEngine::acquire_latest_frame(uint64_t min_seq, LvmFrameView& out_view,
                                        LvmFrameLease& out_lease) {
    return mailbox_.acquire(min_seq, out_view, out_lease);
}

void MonitorEngine::release_frame(LvmFrameLease lease) {
    mailbox_.release(lease);
}

LvmErrorCode MonitorEngine::set_multiview_enabled(bool enabled) {
    std::lock_guard<std::mutex> blk(backend_mu_);
    if (!backend_) return LVM_ERR_NOT_RUNNING;
    backend_->set_multiview_enabled(enabled);
    return LVM_OK;
}

int MonitorEngine::acquire_source_frame(const std::string& source_id, uint64_t min_seq,
                                        LvmFrameView& out_view, LvmFrameLease& out_lease) {
    if (source_id.empty()) return 0;
    static constexpr LvmFrameLease kPrimaryMailboxBit = (1ull << 63);
    {
        std::lock_guard<std::mutex> blk(backend_mu_);
        if (backend_) {
            const int brc = backend_->acquire_source_frame(source_id, min_seq, out_view, out_lease);
            if (brc == 1) return 1;
        }
    }
    const std::string sel = registry_.selected_id();
    if (!sel.empty() && source_id == sel) {
        LvmFrameLease raw_lease = 0;
        if (mailbox_.acquire(min_seq, out_view, raw_lease) == 1) {
            out_lease = raw_lease | kPrimaryMailboxBit;
            return 1;
        }
    }
    return 0;
}

void MonitorEngine::release_source_frame(const std::string& source_id, LvmFrameLease lease) {
    if (lease == 0) return;
    static constexpr LvmFrameLease kPrimaryMailboxBit = (1ull << 63);
    if ((lease & kPrimaryMailboxBit) != 0ull) {
        mailbox_.release(lease & ~kPrimaryMailboxBit);
        return;
    }
    std::lock_guard<std::mutex> blk(backend_mu_);
    if (backend_) backend_->release_source_frame(source_id, lease);
}

LvmErrorCode MonitorEngine::save_snapshot(const std::string& path) {
    if (path.empty()) return LVM_ERR_INVALID_ARG;
    LvmFrameView view{};
    LvmFrameLease lease = 0;
    if (mailbox_.acquire(0, view, lease) != 1) {
        return LVM_ERR_NOT_FOUND;
    }
    const bool ok = detail::write_ppm_p6(path, view.data, view.width, view.height, view.stride,
                                         LvmPixelFormat(view.pixel_format));
    mailbox_.release(lease);
    return ok ? LVM_OK : LVM_ERR_IO;
}

LvmErrorCode MonitorEngine::set_playout_delay(uint32_t delay_ms, bool fixed_mode) {
    const uint32_t clamped = std::clamp<uint32_t>(delay_ms, 5u, 500u);
    {
        std::lock_guard<std::mutex> lk(api_mu_);
        cfg_.playout_delay_ms = clamped;
        cfg_.playout_fixed_mode = fixed_mode ? 1 : 0;
    }
    std::lock_guard<std::mutex> blk(backend_mu_);
    if (!backend_) return LVM_OK;
    return backend_->set_playout_delay(clamped, fixed_mode);
}

LvmErrorCode MonitorEngine::set_concealment_mode(LvmConcealmentMode mode) {
    {
        std::lock_guard<std::mutex> lk(api_mu_);
        cfg_.conceal_mode = int32_t(mode);
    }
    std::lock_guard<std::mutex> blk(backend_mu_);
    if (!backend_) return LVM_OK;
    return backend_->set_concealment_mode(mode);
}

LvmErrorCode MonitorEngine::set_audio_device(const std::string& device_id) {
    {
        std::lock_guard<std::mutex> lk(api_mu_);
        detail::copy_cstr(cfg_.audio_device_id, device_id);
    }
    std::lock_guard<std::mutex> alk(audio_mu_);
    audio_device_id_ = device_id;
    if (running_.load(std::memory_order_acquire) && audio_enabled_.load(std::memory_order_acquire)) {
        start_audio_output_locked();
    }
    return LVM_OK;
}

LvmErrorCode MonitorEngine::set_audio_enabled(bool enabled) {
    audio_enabled_.store(enabled, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lk(api_mu_);
        cfg_.enable_audio_output = enabled ? 1 : 0;
    }
    std::lock_guard<std::mutex> alk(audio_mu_);
    if (enabled && running_.load(std::memory_order_acquire)) {
        start_audio_output_locked();
    } else {
        stop_audio_output_locked();
    }
    return LVM_OK;
}

LvmErrorCode MonitorEngine::set_audio_volume(float volume) {
    const float clamped = std::clamp(volume, 0.0f, 1.5f);
    audio_volume_.store(clamped, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lk(api_mu_);
        cfg_.audio_volume = clamped;
    }
    {
        std::lock_guard<std::mutex> alk(audio_mu_);
        if (audio_out_) audio_out_->set_volume(clamped);
    }
    {
        std::lock_guard<std::mutex> blk(backend_mu_);
        if (backend_) backend_->set_audio_volume(clamped);
    }
    return LVM_OK;
}

LvmErrorCode MonitorEngine::set_audio_mute(bool muted) {
    audio_muted_.store(muted, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lk(api_mu_);
        cfg_.audio_muted = muted ? 1 : 0;
    }
    std::lock_guard<std::mutex> alk(audio_mu_);
    if (audio_out_) audio_out_->set_mute(muted);
    return LVM_OK;
}

LvmErrorCode MonitorEngine::set_source_tally(const std::string& source_id, uint8_t tally_state,
                                             uint32_t lease_epoch, uint8_t flags) {
    std::lock_guard<std::mutex> blk(backend_mu_);
    if (!backend_) return LVM_ERR_NOT_RUNNING;
    return backend_->set_source_tally(source_id, tally_state, lease_epoch, flags);
}

LvmErrorCode MonitorEngine::set_pipeline_profile(uint8_t profile) {
    std::lock_guard<std::mutex> blk(backend_mu_);
    if (!backend_) return LVM_OK;
    return backend_->set_pipeline_profile(profile);
}

void MonitorEngine::set_event_callback(LvmEventCallback cb, void* user_data) {
    events_.set_callback(cb, user_data);
}

int MonitorEngine::poll_event(LvmEvent& out_event) {
    return events_.poll(out_event);
}

LvmTelemetry MonitorEngine::telemetry() const {
    LvmConfig cfg_snap{};
    {
        std::lock_guard<std::mutex> lk(api_mu_);
        cfg_snap = cfg_;
    }

    BackendTelemetry bt{};
    uint16_t vport = 0;
    uint16_t tport = 0;
    {
        std::lock_guard<std::mutex> blk(backend_mu_);
        if (backend_) {
            bt = backend_->collect_telemetry();
            vport = backend_->bound_video_port();
            tport = backend_->bound_tally_port();
        }
    }

    AudioTelemetryInput audio{};
    audio.muted = audio_muted_.load(std::memory_order_relaxed);
    audio.volume = audio_volume_.load(std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> alk(audio_mu_);
        if (audio_out_ && audio_out_->is_running()) {
            audio.output_active = true;
            audio.peak_l_dbfs = audio_out_->peak_left_dbfs();
            audio.peak_r_dbfs = audio_out_->peak_right_dbfs();
        }
    }

    const uint64_t now = detail::now_steady_us();
    return StatsAggregator::build(
        watchdog_.state(), LvmMode(cfg_snap.mode), vport, tport, registry_.selected(),
        registry_.selected_id(), bt, audio, delivered_frames_.load(std::memory_order_relaxed),
        cfg_snap.playout_delay_ms, cfg_snap.playout_fixed_mode != 0, registry_.online_count(),
        watchdog_.signal_uptime_ms(now), watchdog_.idr_requests_count());
}

}  // namespace lvm
