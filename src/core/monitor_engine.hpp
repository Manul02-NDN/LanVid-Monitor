#pragma once
// MonitorEngine: top-level backend orchestrator uniting FSM, SourceRegistry, Discovery,
// IVideoStreamBackend, FrameMailbox, AudioOutput, StatsAggregator, EventBus, and ConfigStore.

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "audio/audio_output.hpp"
#include "core/event_bus.hpp"
#include "discovery/lan_advertiser.hpp"
#include "discovery/mdns_advertiser.hpp"
#include "discovery/source_registry.hpp"
#include "lanvid_monitor/monitor_c_api.h"
#include "lanvid_monitor/monitor_types.h"
#include "stream/frame_mailbox.hpp"
#include "stream/signal_watchdog.hpp"
#include "stream/stream_backend.hpp"

namespace lvm {

class MonitorEngine {
public:
    MonitorEngine();
    ~MonitorEngine();

    MonitorEngine(const MonitorEngine&) = delete;
    MonitorEngine& operator=(const MonitorEngine&) = delete;

    static void default_config(LvmConfig& cfg);
    static LvmErrorCode runtime_info(LvmRuntimeInfo& out);

    LvmErrorCode start(const LvmConfig& cfg);
    void stop();
    bool is_running() const noexcept { return running_.load(std::memory_order_acquire); }
    LvmState state() const { return watchdog_.state(); }

    LvmConfig config() const;
    LvmErrorCode save_config(const std::string& path_override = {}) const;

    LvmErrorCode set_bind_interface(const std::string& ipv4);
    std::string connection_qr_uri() const;

    std::vector<LvmSourceInfo> list_sources() const;
    LvmErrorCode get_selected_source(LvmSourceInfo& out) const;
    LvmErrorCode select_source(const std::string& source_id);
    LvmErrorCode select_pinned_ip(const std::string& sender_ip);
    LvmErrorCode clear_selection();
    LvmErrorCode request_keyframe();

    void set_frame_ready_callback(LvmFrameReadyCallback cb, void* user_data);
    int acquire_latest_frame(uint64_t min_seq, LvmFrameView& out_view, LvmFrameLease& out_lease);
    void release_frame(LvmFrameLease lease);
    LvmErrorCode set_multiview_enabled(bool enabled);
    int acquire_source_frame(const std::string& source_id, uint64_t min_seq,
                             LvmFrameView& out_view, LvmFrameLease& out_lease);
    void release_source_frame(const std::string& source_id, LvmFrameLease lease);
    LvmErrorCode save_snapshot(const std::string& path);

    LvmErrorCode set_playout_delay(uint32_t delay_ms, bool fixed_mode);
    LvmErrorCode set_concealment_mode(LvmConcealmentMode mode);

    LvmErrorCode set_audio_device(const std::string& device_id);
    LvmErrorCode set_audio_enabled(bool enabled);
    LvmErrorCode set_audio_volume(float volume);
    LvmErrorCode set_audio_mute(bool muted);
    LvmErrorCode set_source_tally(const std::string& source_id, uint8_t tally_state,
                                  uint32_t lease_epoch, uint8_t flags = 0u);
    LvmErrorCode set_pipeline_profile(uint8_t profile);

    void set_event_callback(LvmEventCallback cb, void* user_data);
    int poll_event(LvmEvent& out_event);
    LvmTelemetry telemetry() const;

private:
    void service_loop();
    void handle_frame_published(const std::string& source_id, uint64_t seq, int32_t w, int32_t h,
                                uint64_t now_us);
    void emit_watchdog_events(const WatchdogOutcome& outcome, const std::string& source_id);
    bool start_audio_output_locked();
    void stop_audio_output_locked();

    mutable std::mutex api_mu_;
    LvmConfig cfg_{};
    bool sdk_initialized_ = false;

    FrameMailbox mailbox_;
    EventBus events_;
    SignalWatchdog watchdog_;
    SourceRegistry registry_;
    LanAdvertiser lan_adv_;
    MdnsAdvertiser mdns_adv_;

    mutable std::mutex backend_mu_;
    std::unique_ptr<IVideoStreamBackend> backend_;

    mutable std::mutex audio_mu_;
    std::unique_ptr<IAudioOutput> audio_out_;
    std::atomic<bool> audio_enabled_{true};
    std::atomic<float> audio_volume_{1.0f};
    std::atomic<bool> audio_muted_{false};
    std::string audio_device_id_;

    std::mutex frame_cb_mu_;
    LvmFrameReadyCallback frame_cb_ = nullptr;
    void* frame_cb_ud_ = nullptr;

    std::atomic<bool> running_{false};
    std::atomic<bool> stop_service_{false};
    std::atomic<uint64_t> delivered_frames_{0};
    std::thread service_thread_;
};

}  // namespace lvm
