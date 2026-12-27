#pragma once
// DirectReceiverBackend: 1-to-1 LanVid receiver built on LvReceiverHandle.
// Provides full multi-core decode, high-res anti-striping integrity gate, unified FramePlayoutQueue
// (Fixed Delay 5..500 ms + Adaptive Auto), full stereo PCM16 pull, and rich LV_StreamStats.

#include <atomic>
#include <mutex>
#include <string>

#include <lanvid/lanvid_sdk.h>

#include "stream/frame_integrity.hpp"
#include "stream/playout_queue.hpp"
#include "stream/stream_backend.hpp"

namespace lvm {

class DirectReceiverBackend final : public IVideoStreamBackend {
public:
    DirectReceiverBackend() = default;
    ~DirectReceiverBackend() override;

    LvmErrorCode start(const LvmConfig& cfg, FrameMailbox* mailbox,
                       FramePublishedCallback on_published) override;
    void stop() override;
    bool is_running() const override { return running_.load(std::memory_order_acquire); }

    uint16_t bound_video_port() const override { return bound_port_.load(std::memory_order_acquire); }
    uint16_t bound_tally_port() const override { return 0; }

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
    LvmErrorCode set_pipeline_profile(uint8_t profile) override;

    int pop_audio_pcm16(int16_t* stereo_out, int num_frames) override;
    bool supports_pcm_audio_pull() const override { return true; }

    BackendTelemetry collect_telemetry() const override;

private:
    static void video_cb_trampoline(const LV_VideoFrameView* frame, void* ud);
    static void audio_cb_trampoline(const LV_AudioChunkView* audio, void* ud);

    void on_video_frame(const LV_VideoFrameView& frame);
    void on_audio_chunk(const LV_AudioChunkView& audio);

    mutable std::mutex handle_mu_;
    LvReceiverHandle* rx_ = nullptr;
    FramePlayoutQueue playout_;
    FrameIntegrityGate integrity_;

    LV_ReceiverConfig active_rcfg_{};
    LvmPixelFormat dst_format_ = LVM_PIXEL_BGRA8888;
    std::string source_id_ = "direct:0";
    std::string device_name_ = "Direct LanVid Stream";
    std::string pinned_ip_;
    double base_audio_target_ms_ = 12.0;

    std::atomic<bool> running_{false};
    std::atomic<uint16_t> bound_port_{0};
    std::atomic<uint64_t> last_frame_us_{0};
    std::atomic<float> audio_peak_dbfs_{-120.0f};
    std::atomic<uint8_t> pipeline_profile_{0u};
    uint64_t silence_late_baseline_ = 0;
    uint64_t last_restart_us_ = 0;
    bool tracking_silence_ = false;
};

}  // namespace lvm
