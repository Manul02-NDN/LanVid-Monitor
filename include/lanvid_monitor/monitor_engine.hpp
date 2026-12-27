#pragma once
// LanVid Monitor — Header-Only C++20 RAII Facade over monitor_c_api.h
// Zero STL ABI coupling across shared-library boundaries.

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "lanvid_monitor/monitor_c_api.h"

namespace lvm {

class FrameGuard {
public:
    FrameGuard() = default;
    FrameGuard(LvmMonitorHandle* h, const LvmFrameView& view, LvmFrameLease lease)
        : handle_(h), view_(view), lease_(lease), active_(true) {}
    ~FrameGuard() { release(); }

    FrameGuard(const FrameGuard&) = delete;
    FrameGuard& operator=(const FrameGuard&) = delete;

    FrameGuard(FrameGuard&& other) noexcept
        : handle_(other.handle_), view_(other.view_), lease_(other.lease_), active_(other.active_) {
        other.active_ = false;
        other.handle_ = nullptr;
        other.lease_ = 0;
    }
    FrameGuard& operator=(FrameGuard&& other) noexcept {
        if (this != &other) {
            release();
            handle_ = other.handle_;
            view_ = other.view_;
            lease_ = other.lease_;
            active_ = other.active_;
            other.active_ = false;
            other.handle_ = nullptr;
            other.lease_ = 0;
        }
        return *this;
    }

    explicit operator bool() const noexcept { return active_; }
    const LvmFrameView& view() const noexcept { return view_; }

    void release() noexcept {
        if (active_ && handle_) {
            lvm_release_frame(handle_, lease_);
        }
        active_ = false;
        handle_ = nullptr;
        lease_ = 0;
    }

private:
    LvmMonitorHandle* handle_ = nullptr;
    LvmFrameView view_{};
    LvmFrameLease lease_ = 0;
    bool active_ = false;
};

class SourceFrameGuard {
public:
    SourceFrameGuard() = default;
    SourceFrameGuard(LvmMonitorHandle* h, std::string sid, const LvmFrameView& view, LvmFrameLease lease)
        : handle_(h), sid_(std::move(sid)), view_(view), lease_(lease), active_(true) {}
    ~SourceFrameGuard() { release(); }

    SourceFrameGuard(const SourceFrameGuard&) = delete;
    SourceFrameGuard& operator=(const SourceFrameGuard&) = delete;

    SourceFrameGuard(SourceFrameGuard&& other) noexcept
        : handle_(other.handle_), sid_(std::move(other.sid_)), view_(other.view_),
          lease_(other.lease_), active_(other.active_) {
        other.active_ = false;
        other.handle_ = nullptr;
        other.lease_  = 0;
    }
    SourceFrameGuard& operator=(SourceFrameGuard&& other) noexcept {
        if (this != &other) {
            release();
            handle_       = other.handle_;
            sid_          = std::move(other.sid_);
            view_         = other.view_;
            lease_        = other.lease_;
            active_       = other.active_;
            other.active_ = false;
            other.handle_ = nullptr;
            other.lease_  = 0;
        }
        return *this;
    }

    explicit operator bool() const noexcept { return active_; }
    const LvmFrameView& view() const noexcept { return view_; }

    void release() noexcept {
        if (active_ && handle_) {
            lvm_release_source_frame(handle_, sid_.c_str(), lease_);
        }
        active_ = false;
        handle_ = nullptr;
        lease_  = 0;
    }

private:
    LvmMonitorHandle* handle_ = nullptr;
    std::string       sid_;
    LvmFrameView      view_{};
    LvmFrameLease     lease_  = 0;
    bool              active_ = false;
};

class Monitor {
public:
    using FrameReadyCallback = std::function<void(uint64_t seq, int32_t w, int32_t h)>;
    using EventCallback = std::function<void(const LvmEvent&)>;

    Monitor() : handle_(lvm_create()) {}
    ~Monitor() {
        if (handle_) {
            lvm_set_frame_ready_callback(handle_, nullptr, nullptr);
            lvm_set_event_callback(handle_, nullptr, nullptr);
            lvm_destroy(handle_);
        }
    }

    Monitor(const Monitor&) = delete;
    Monitor& operator=(const Monitor&) = delete;

    static LvmConfig default_config() {
        LvmConfig c{};
        lvm_config_default(&c);
        return c;
    }

    static LvmRuntimeInfo runtime_info() {
        LvmRuntimeInfo info{};
        lvm_get_runtime_info(&info);
        return info;
    }

    static std::vector<LvmNetInterface> list_network_interfaces(bool include_disconnected = false) {
        std::vector<LvmNetInterface> buf(32);
        const int n = lvm_list_network_interfaces(buf.data(), int(buf.size()),
                                                  include_disconnected ? 1 : 0);
        buf.resize(size_t(n > 0 ? n : 0));
        return buf;
    }

    static std::vector<LvmAudioDevice> list_audio_devices() {
        std::vector<LvmAudioDevice> buf(32);
        const int n = lvm_list_audio_devices(buf.data(), int(buf.size()));
        buf.resize(size_t(n > 0 ? n : 0));
        return buf;
    }

    static std::vector<LvmLanPeer> scan_lan_peers(int timeout_ms = 350, uint16_t port = 0) {
        std::vector<LvmLanPeer> buf(64);
        const int n = lvm_scan_lan_peers(timeout_ms, port, buf.data(), int(buf.size()));
        buf.resize(size_t(n > 0 ? n : 0));
        return buf;
    }

    int start(const LvmConfig& cfg) { return lvm_start(handle_, &cfg); }
    void stop() { lvm_stop(handle_); }
    bool is_running() const { return lvm_is_running(handle_) != 0; }
    LvmState state() const { return LvmState(lvm_get_state(handle_)); }

    int set_bind_interface(const std::string& ipv4) {
        return lvm_set_bind_interface(handle_, ipv4.c_str());
    }

    std::string connection_qr_uri() const {
        char buf[512]{};
        if (lvm_get_connection_qr_uri(handle_, buf, sizeof(buf)) == LVM_OK) {
            return std::string(buf);
        }
        return {};
    }

    std::vector<LvmSourceInfo> list_sources() const {
        std::vector<LvmSourceInfo> buf(32);
        const int n = lvm_list_sources(handle_, buf.data(), int(buf.size()));
        buf.resize(size_t(n > 0 ? n : 0));
        return buf;
    }

    std::optional<LvmSourceInfo> selected_source() const {
        LvmSourceInfo s{};
        if (lvm_get_selected_source(handle_, &s) == LVM_OK) return s;
        return std::nullopt;
    }

    int select_source(const std::string& source_id) {
        return lvm_select_source(handle_, source_id.c_str());
    }
    int select_pinned_ip(const std::string& ip) {
        return lvm_select_pinned_ip(handle_, ip.c_str());
    }
    int clear_selection() { return lvm_clear_selection(handle_); }
    int request_keyframe() { return lvm_request_keyframe(handle_); }

    FrameGuard acquire_latest_frame(uint64_t min_seq = 0) {
        LvmFrameView v{};
        LvmFrameLease lease = 0;
        if (lvm_acquire_latest_frame(handle_, min_seq, &v, &lease) == 1) {
            return FrameGuard(handle_, v, lease);
        }
        return {};
    }

    int set_multiview_enabled(bool enabled) {
        return lvm_set_multiview_enabled(handle_, enabled ? 1 : 0);
    }

    SourceFrameGuard acquire_source_frame(const std::string& source_id, uint64_t min_seq = 0) {
        LvmFrameView v{};
        LvmFrameLease lease = 0;
        if (lvm_acquire_source_frame(handle_, source_id.c_str(), min_seq, &v, &lease) == 1) {
            return SourceFrameGuard(handle_, source_id, v, lease);
        }
        return {};
    }

    int save_snapshot(const std::string& path) { return lvm_save_snapshot(handle_, path.c_str()); }
    int save_config(const std::string& path = {}) {
        return lvm_save_config(handle_, path.empty() ? nullptr : path.c_str());
    }

    int set_playout_delay(uint32_t delay_ms, bool fixed_mode) {
        return lvm_set_playout_delay(handle_, delay_ms, fixed_mode ? 1 : 0);
    }
    int set_concealment_mode(LvmConcealmentMode mode) {
        return lvm_set_concealment_mode(handle_, int(mode));
    }

    int set_audio_device(const std::string& id) { return lvm_set_audio_device(handle_, id.c_str()); }
    int set_audio_enabled(bool enabled) { return lvm_set_audio_enabled(handle_, enabled ? 1 : 0); }
    int set_audio_volume(float vol) { return lvm_set_audio_volume(handle_, vol); }
    int set_audio_mute(bool muted) { return lvm_set_audio_mute(handle_, muted ? 1 : 0); }
    int set_source_tally(const std::string& source_id, uint8_t tally_state,
                         uint32_t lease_epoch, uint8_t flags = 0u) {
        return lvm_set_source_tally(handle_, source_id.c_str(), tally_state, lease_epoch, flags);
    }
    int set_pipeline_profile(uint8_t profile) {
        return lvm_set_pipeline_profile(handle_, profile);
    }

    LvmTelemetry telemetry() const {
        LvmTelemetry t{};
        lvm_get_telemetry(handle_, &t);
        return t;
    }

    std::optional<LvmEvent> poll_event() {
        LvmEvent ev{};
        if (lvm_poll_event(handle_, &ev) == 1) return ev;
        return std::nullopt;
    }

    void on_frame_ready(FrameReadyCallback cb) {
        bool has_cb = false;
        {
            std::lock_guard<std::mutex> lk(cb_mu_);
            frame_cb_ = std::move(cb);
            has_cb = static_cast<bool>(frame_cb_);
        }
        lvm_set_frame_ready_callback(handle_, has_cb ? &Monitor::frame_trampoline : nullptr, this);
    }

    void on_event(EventCallback cb) {
        bool has_cb = false;
        {
            std::lock_guard<std::mutex> lk(cb_mu_);
            event_cb_ = std::move(cb);
            has_cb = static_cast<bool>(event_cb_);
        }
        lvm_set_event_callback(handle_, has_cb ? &Monitor::event_trampoline : nullptr, this);
    }

    LvmMonitorHandle* raw_handle() const noexcept { return handle_; }

private:
    static void frame_trampoline(uint64_t seq, int32_t w, int32_t h, void* ud) {
        if (!ud) return;
        auto* self = static_cast<Monitor*>(ud);
        FrameReadyCallback cb;
        {
            std::lock_guard<std::mutex> lk(self->cb_mu_);
            cb = self->frame_cb_;
        }
        if (cb) cb(seq, w, h);
    }

    static void event_trampoline(const LvmEvent* ev, void* ud) {
        if (!ev || !ud) return;
        auto* self = static_cast<Monitor*>(ud);
        EventCallback cb;
        {
            std::lock_guard<std::mutex> lk(self->cb_mu_);
            cb = self->event_cb_;
        }
        if (cb) cb(*ev);
    }

    LvmMonitorHandle* handle_ = nullptr;
    mutable std::mutex cb_mu_;
    FrameReadyCallback frame_cb_;
    EventCallback event_cb_;
};

}  // namespace lvm
