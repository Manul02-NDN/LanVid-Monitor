#pragma once
// Abstract interface for LanVid video receive backends (MultiSourceDemux & DirectReceiver).

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "lanvid_monitor/monitor_types.h"
#include "stream/frame_mailbox.hpp"

namespace lvm {

struct BackendTelemetry {
    int32_t width = 0;
    int32_t height = 0;
    double fps = 0.0;
    double bitrate_mbps = 0.0;
    double latency_p50_ms = 0.0;
    double latency_p99_ms = 0.0;
    double packet_loss_pct = 0.0;
    uint64_t frames_total = 0;
    uint64_t frames_concealed = 0;
    uint64_t packets_total = 0;
    uint64_t fec_recovered = 0;
    uint64_t crc_errors = 0;
    uint64_t late_packets = 0;
    int32_t active_codec = LVM_CODEC_UNKNOWN;
    int32_t codec_is_hardware = 0;
    std::string codec_name;
    std::string codec_backend;
    uint64_t audio_packets = 0;
    double audio_kbps = 0.0;
    double audio_buffer_ms = 0.0;
    float source_audio_peak_dbfs = -120.0f;
    double effective_playout_ms = 0.0;
    double playout_jitter_ms = 0.0;
    uint32_t playout_queued_frames = 0;
};

using FramePublishedCallback = std::function<void(const std::string& source_id, uint64_t frame_seq,
                                                  int32_t width, int32_t height, uint64_t now_us)>;

class IVideoStreamBackend {
public:
    virtual ~IVideoStreamBackend() = default;

    virtual LvmErrorCode start(const LvmConfig& cfg, FrameMailbox* mailbox,
                               FramePublishedCallback on_published) = 0;
    virtual void stop() = 0;
    virtual bool is_running() const = 0;

    virtual uint16_t bound_video_port() const = 0;
    virtual uint16_t bound_tally_port() const = 0;

    // Periodic housekeeping called from MonitorEngine service thread (20 Hz).
    virtual void service(uint64_t now_us) = 0;

    // Lists currently observed video resources in this backend.
    virtual std::vector<LvmSourceInfo> query_sources() = 0;

    // Switches which single source is actively published into FrameMailbox.
    virtual LvmErrorCode select_source(const std::string& source_id) = 0;
    virtual LvmErrorCode pin_sender_ip(const std::string& sender_ip) = 0;
    virtual void clear_selection() = 0;

    virtual LvmErrorCode request_keyframe() = 0;
    virtual LvmErrorCode set_playout_delay(uint32_t delay_ms, bool fixed_mode) = 0;
    virtual LvmErrorCode set_concealment_mode(LvmConcealmentMode mode) = 0;
    virtual LvmErrorCode set_audio_target_ms(double target_ms) = 0;
    virtual void set_audio_volume(float volume) = 0;

    // Pulls stereo 48 kHz PCM16 audio for the active source (returns frames read, 0 if none/unsupported).
    virtual int pop_audio_pcm16(int16_t* stereo_out, int num_frames) = 0;
    virtual bool supports_pcm_audio_pull() const = 0;

    // Optional 9-stream Multiview parallel decode extensions
    virtual void set_multiview_enabled(bool /*enabled*/) {}
    virtual int acquire_source_frame(const std::string& /*source_id*/, uint64_t /*min_seq*/,
                                     LvmFrameView& /*out_view*/, LvmFrameLease& /*out_lease*/) {
        return 0;
    }
    virtual void release_source_frame(const std::string& /*source_id*/, LvmFrameLease /*lease*/) {}

    // Symmetric Media-Socket Return 3-state Tally (kTallyState v2 directly from bound media UDP socket).
    virtual LvmErrorCode set_source_tally(const std::string& /*source_id*/, uint8_t /*tally_state*/,
                                          uint32_t /*lease_epoch*/, uint8_t /*flags*/ = 0u) {
        return LVM_ERR_UNSUPPORTED;
    }

    // ARCH-03: Pipeline Profile (0 = Stage ULL <= 20 ms, 1 = Broadcast HQ <= 100 ms).
    virtual LvmErrorCode set_pipeline_profile(uint8_t /*profile*/) { return LVM_OK; }

    virtual BackendTelemetry collect_telemetry() const = 0;
};

}  // namespace lvm
