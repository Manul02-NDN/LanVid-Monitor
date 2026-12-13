#pragma once
// MultiCamSelectorBackend: high-performance single-socket LVSP v1 Demux router (1..16 senders on
// default UDP :5006) feeding an internal full-multicore LvReceiverHandle ONLY for the ONE selected
// source, with:
//   * Zero CPU decode on unselected sources
//   * Full hardware-concurrency DCT/H.264/HEVC decode & >= 85 ms high-res frame assembly timeout
//   * Anti-striping FrameIntegrityGate + live concealment mode switching
//   * Unified FramePlayoutQueue (exact Fixed Delay 5..500 ms + Adaptive Auto)
//   * Full 48 kHz Stereo PCM audio pull & complete LV_StreamStats (loss, FEC, packets, HW codec)
//   * Seamless same-IP resolution-switch reconnection (e.g. LanVid Camera 720p -> 1080p -> 4K)
//   * Bidirectional TallyIntercom (:5022) + direct LVSP PLI + LV_VideoConfigSync

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <lanvid/lanvid_sdk.h>

#include "stream/frame_integrity.hpp"
#include "stream/playout_queue.hpp"
#include "stream/stream_backend.hpp"

namespace lvm {

class MultiCamSelectorBackend final : public IVideoStreamBackend {
public:
    MultiCamSelectorBackend() = default;
    ~MultiCamSelectorBackend() override;

    LvmErrorCode start(const LvmConfig& cfg, FrameMailbox* mailbox,
                       FramePublishedCallback on_published) override;
    void stop() override;
    bool is_running() const override { return running_.load(std::memory_order_acquire); }

    uint16_t bound_video_port() const override { return bound_video_port_.load(std::memory_order_acquire); }
    uint16_t bound_tally_port() const override { return bound_tally_port_.load(std::memory_order_acquire); }

    void service(uint64_t now_us) override;
    std::vector<LvmSourceInfo> query_sources() override;

    LvmErrorCode select_source(const std::string& source_id) override;
    LvmErrorCode pin_sender_ip(const std::string& sender_ip) override;
    void clear_selection() override;

    LvmErrorCode request_keyframe() override;
    LvmErrorCode set_playout_delay(uint32_t delay_ms, bool fixed_mode) override;
    LvmErrorCode set_concealment_mode(LvmConcealmentMode mode) override;
    LvmErrorCode set_audio_target_ms(double target_ms) override;
    void set_audio_volume(float volume) override;

    int pop_audio_pcm16(int16_t* stereo_out, int num_frames) override;
    bool supports_pcm_audio_pull() const override { return true; }

    void set_multiview_enabled(bool enabled) override;
    int acquire_source_frame(const std::string& source_id, uint64_t min_seq,
                             LvmFrameView& out_view, LvmFrameLease& out_lease) override;
    void release_source_frame(const std::string& source_id, LvmFrameLease lease) override;

    BackendTelemetry collect_telemetry() const override;

private:
    static constexpr size_t kMaxDemuxSlots        = 16;
    static constexpr size_t kMaxConcurrentStreams = 9;

    struct AuxCallbackCtx {
        MultiCamSelectorBackend* self = nullptr;
        int                      slot = 0;
    };

    struct AuxDecoderSlot {
        LvReceiverHandle*  rx            = nullptr;
        uint16_t           loopback_port = 0;
        uint64_t           ep_key        = 0;
        std::mutex         gate_mu;
        FrameIntegrityGate integrity;
        AuxCallbackCtx     cb_ctx{};
    };
    struct SourceSlot {
        bool bound = false;
        uint32_t ip_be = 0;
        uint16_t port = 0;
        std::string sender_ip;
        std::string pinned_ip;
        std::string label;
        std::string source_name;
        uint32_t camera_id = 0;
        uint8_t tally = 0;
        int32_t width = 0;
        int32_t height = 0;
        int32_t codec = LVM_CODEC_UNKNOWN;
        uint64_t last_pkt_us = 0;
        uint64_t bytes_total = 0;
        uint64_t br_t0_us = 0;
        uint64_t br_b0 = 0;
        double bitrate_mbps = 0.0;
        uint32_t last_frame_id = 0;
        bool has_frame_id = false;
        uint64_t frame_count = 0;
        uint64_t fps_t0_us = 0;
        uint32_t fps_n = 0;
        double fps = 0.0;
    };

    static int parse_slot_index(const std::string& source_id);
    static uint64_t make_ep_key(uint32_t ip_be, uint16_t port) noexcept {
        return (uint64_t(ip_be) << 16) | uint64_t(port);
    }
    static void video_cb_trampoline(const LV_VideoFrameView* frame, void* ud);
    static void audio_cb_trampoline(const LV_AudioChunkView* audio, void* ud);
    static void aux_video_cb_trampoline(const LV_VideoFrameView* frame, void* ud);
    static void aux_audio_cb_trampoline(const LV_AudioChunkView* audio, void* ud);
    static void config_sync_cb_trampoline(const LV_VideoConfigSync* cfg, void* ud);

    void on_video_frame(const LV_VideoFrameView& frame);
    void on_audio_chunk(const LV_AudioChunkView& audio);
    void on_aux_video_frame(int slot_idx, const LV_VideoFrameView& frame);
    void on_aux_audio_chunk(int slot_idx, const LV_AudioChunkView& audio);
    void on_remote_config_sync(const LV_VideoConfigSync& cfg);

    void demux_loop();
    int match_or_assign_slot_locked(uint32_t ip_be, uint16_t port, uint64_t now_us,
                                    bool& rebound_selected);
    bool restart_internal_receiver_locked();
    void sync_aux_decoders(uint64_t now_us);
    void stop_aux_decoder_locked(size_t slot_idx);
    void stop_all_aux_decoders_locked();
    void send_pli_to_endpoint(uint32_t ip_be, uint16_t port);
    void send_playout_config_sync_locked();
    void update_tally_locked(int new_slot, int old_slot);

    mutable std::mutex slots_mu_;
    std::vector<SourceSlot> slots_;

    mutable std::mutex rx_mu_;
    LvReceiverHandle* rx_ = nullptr;
    LV_ReceiverConfig rx_cfg_{};
    LvTallyIntercomHandle* tally_ = nullptr;
    FramePlayoutQueue playout_;
    FrameIntegrityGate integrity_;

    LvmPixelFormat dst_format_ = LVM_PIXEL_BGRA8888;
    uint32_t max_slots_ = 16;
    uint32_t playout_delay_ms_ = 33;
    bool playout_fixed_ = true;
    double base_audio_target_ms_ = 12.0;
    float audio_volume_ = 1.0f;
    bool enable_tally_indicator_ = false;
    uint64_t config_sync_rev_ = 1;

    // Raw sockets stored as int64_t so header stays free of Winsock/POSIX socket headers
    std::atomic<int64_t> demux_sock_{-1};
    std::atomic<int64_t> relay_sock_{-1};
    std::atomic<uint16_t> rx_loopback_port_{0};

    std::atomic<int> selected_slot_{-1};
    std::atomic<uint64_t> selected_ep_key_{0};
    std::atomic<uint64_t> selected_gen_{0};
    std::atomic<bool> pending_rx_reset_{false};

    std::atomic<bool> stop_demux_{false};
    std::atomic<bool> running_{false};
    std::atomic<uint16_t> bound_video_port_{0};
    std::atomic<uint16_t> bound_tally_port_{0};
    std::atomic<uint64_t> last_decoded_frame_us_{0};
    std::atomic<float> audio_peak_dbfs_{-120.0f};

    std::atomic<bool> multiview_enabled_{false};
    std::array<FrameMailbox, kMaxDemuxSlots> slot_mailboxes_{};
    std::array<std::atomic<float>, kMaxDemuxSlots> slot_audio_peak_dbfs_{};
    std::array<std::atomic<uint64_t>, kMaxDemuxSlots> aux_ep_keys_{};
    std::array<std::atomic<uint16_t>, kMaxDemuxSlots> aux_loopback_ports_{};
    std::array<std::unique_ptr<AuxDecoderSlot>, kMaxDemuxSlots> aux_decoders_{};

    uint64_t silence_late_baseline_ = 0;
    uint64_t last_epoch_reset_us_ = 0;
    bool tracking_silence_ = false;

    std::thread demux_thread_;
};

}  // namespace lvm
