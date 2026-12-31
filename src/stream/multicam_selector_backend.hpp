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
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <lanvid/lanvid_sdk.h>

#include "common/lv_chronosync_shm.h"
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
    LvmErrorCode set_source_tally(const std::string& source_id, uint8_t tally_state,
                                  uint32_t lease_epoch, uint8_t flags = 0u) override;
    LvmErrorCode set_pipeline_profile(uint8_t profile) override;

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
        uint16_t stream_id = 0;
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

    // Wait-free in-process SPSC packet ring decoupling `demux_loop` from `LvReceiverHandle` loopback I/O.
    struct SpscPacketSlot {
        uint16_t len = 0;
        uint16_t dst_port = 0;
        uint8_t  data[1536]{};
    };
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
    struct SpscPacketRing {
        explicit SpscPacketRing(uint32_t cap = 512u)
            : capacity(cap), mask(cap - 1u), slots(cap) {}

        bool push(const uint8_t* pkt, uint16_t len, uint16_t dst_port) noexcept {
            if (!pkt || len == 0u || len > sizeof(SpscPacketSlot::data)) return false;
            const uint32_t h = head.load(std::memory_order_relaxed);
            const uint32_t t = tail.load(std::memory_order_acquire);
            if ((h - t) >= capacity) {
                dropped.fetch_add(1u, std::memory_order_relaxed);
                return false;
            }
            auto& slot = slots[h & mask];
            slot.len = len;
            slot.dst_port = dst_port;
            std::memcpy(slot.data, pkt, len);
            head.store(h + 1u, std::memory_order_release);
            return true;
        }

        bool pop(SpscPacketSlot& out) noexcept {
            const uint32_t t = tail.load(std::memory_order_relaxed);
            const uint32_t h = head.load(std::memory_order_acquire);
            if (t == h) return false;
            const auto& slot = slots[t & mask];
            out.len = slot.len;
            out.dst_port = slot.dst_port;
            std::memcpy(out.data, slot.data, slot.len);
            tail.store(t + 1u, std::memory_order_release);
            return true;
        }

        const uint32_t capacity;
        const uint32_t mask;
        alignas(64) std::atomic<uint32_t> head{0u};
        alignas(64) std::atomic<uint32_t> tail{0u};
        std::atomic<uint64_t> dropped{0u};
        std::vector<SpscPacketSlot> slots;
    };
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

    static int parse_slot_index(const std::string& source_id);
    static uint16_t extract_lvsp_stream_id(const uint8_t* pkt, size_t len) noexcept {
        if (!pkt || len < 28u) return 0u;
        const uint16_t raw_ts = uint16_t(pkt[14]) | (uint16_t(pkt[15]) << 8u);
        return (raw_ts & 0x8000u) ? uint16_t((raw_ts >> 8u) & 0x7Fu) : 0u;
    }
    static uint64_t make_ep_key(uint32_t ip_be, uint16_t port, uint16_t stream_id = 0u) noexcept {
        if (stream_id != 0u) {
            return (uint64_t(ip_be) << 17u) | (1ull << 16u) | uint64_t(stream_id);
        }
        return (uint64_t(ip_be) << 17u) | uint64_t(port);
    }
    static int compute_decode_threads(bool is_selected, bool multiview_active) noexcept;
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
    void dispatch_loop();
    int match_or_assign_slot_locked(uint32_t ip_be, uint16_t port, uint16_t stream_id,
                                    uint64_t now_us, bool& rebound_selected);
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
    std::atomic<uint32_t> selected_dst_ip_{0};
    std::atomic<uint16_t> selected_dst_port_{0};
    std::atomic<uint64_t> selected_gen_{0};
    std::atomic<bool> pending_rx_reset_{false};

    std::atomic<bool> stop_demux_{false};
    std::atomic<bool> running_{false};
    std::atomic<uint16_t> bound_video_port_{0};
    std::atomic<uint8_t> pipeline_profile_{0u};
    std::atomic<uint16_t> bound_tally_port_{0};
    std::atomic<uint64_t> last_decoded_frame_us_{0};
    std::atomic<float> audio_peak_dbfs_{-120.0f};

    std::atomic<bool> multiview_enabled_{false};
    std::array<FrameMailbox, kMaxDemuxSlots> slot_mailboxes_{};
    std::array<std::atomic<float>, kMaxDemuxSlots> slot_audio_peak_dbfs_{};
    std::array<std::atomic<uint64_t>, kMaxDemuxSlots> aux_ep_keys_{};
    std::array<std::atomic<uint32_t>, kMaxDemuxSlots> aux_dst_ips_{};
    std::array<std::atomic<uint16_t>, kMaxDemuxSlots> aux_dst_ports_{};
    std::array<std::atomic<uint16_t>, kMaxDemuxSlots> aux_loopback_ports_{};
    std::array<std::unique_ptr<AuxDecoderSlot>, kMaxDemuxSlots> aux_decoders_{};
    std::array<std::unique_ptr<SpscPacketRing>, kMaxDemuxSlots> spsc_rings_{};
    std::unique_ptr<SpscPacketRing> selected_spsc_;
    std::mutex dispatch_wake_mu_;
    std::condition_variable dispatch_wake_cv_;
    std::atomic<bool> dispatch_has_work_{false};

    LvChronoSyncHandle chronosync_{};
    bool chronosync_open_ = false;

    uint64_t silence_late_baseline_ = 0;
    uint64_t last_epoch_reset_us_ = 0;
    bool tracking_silence_ = false;

    std::thread demux_thread_;
    std::thread dispatch_thread_;
};

}  // namespace lvm
