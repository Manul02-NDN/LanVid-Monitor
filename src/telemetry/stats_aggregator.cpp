#include "telemetry/stats_aggregator.hpp"

#include "common/util.hpp"

namespace lvm {

LvmTelemetry StatsAggregator::build(LvmState state, LvmMode mode, uint16_t video_port,
                                    uint16_t tally_port, const std::optional<LvmSourceInfo>& selected,
                                    const std::string& selected_id, const BackendTelemetry& bt,
                                    const AudioTelemetryInput& audio, uint64_t delivered_frames,
                                    uint32_t playout_delay_ms, bool playout_fixed,
                                    uint32_t online_sources, uint64_t signal_uptime_ms,
                                    uint64_t idr_requests) {
    LvmTelemetry out{};
    out.state = int32_t(state);
    out.mode = int32_t(mode);
    detail::copy_cstr(out.active_source_id, selected ? std::string_view(selected->source_id)
                                                     : std::string_view(selected_id));
    if (selected) {
        detail::copy_cstr(out.active_source_name,
                          selected->source_name[0] ? selected->source_name : selected->label);
        detail::copy_cstr(out.active_sender_ip, selected->sender_ip);
    }
    out.bound_video_port = video_port;
    out.bound_tally_port = tally_port;

    out.width = bt.width;
    out.height = bt.height;
    out.fps = bt.fps;
    out.bitrate_mbps = bt.bitrate_mbps;
    out.latency_p50_ms = bt.latency_p50_ms;
    out.latency_p99_ms = bt.latency_p99_ms;
    out.packet_loss_pct = bt.packet_loss_pct;
    out.frames_total = bt.frames_total;
    out.frames_delivered = delivered_frames;
    out.frames_concealed = bt.frames_concealed;
    out.packets_total = bt.packets_total;
    out.fec_recovered = bt.fec_recovered;
    out.crc_errors = bt.crc_errors;
    out.late_packets = bt.late_packets;
    out.active_codec = bt.active_codec;
    out.codec_is_hardware = bt.codec_is_hardware;
    detail::copy_cstr(out.codec_name, bt.codec_name);
    detail::copy_cstr(out.codec_backend, bt.codec_backend);

    out.audio_packets = bt.audio_packets;
    out.audio_kbps = bt.audio_kbps;
    out.audio_buffer_ms = bt.audio_buffer_ms;

    if (audio.output_active) {
        out.audio_peak_l_dbfs = audio.peak_l_dbfs;
        out.audio_peak_r_dbfs = audio.peak_r_dbfs;
    } else {
        out.audio_peak_l_dbfs = bt.source_audio_peak_dbfs;
        out.audio_peak_r_dbfs = bt.source_audio_peak_dbfs;
    }
    out.audio_output_active = audio.output_active ? 1 : 0;
    out.audio_muted = audio.muted ? 1 : 0;
    out.audio_volume = audio.volume;
    out.playout_delay_ms = playout_delay_ms;
    out.playout_fixed_mode = playout_fixed ? 1 : 0;
    out.effective_playout_ms = bt.effective_playout_ms;
    out.playout_jitter_ms = bt.playout_jitter_ms;
    out.playout_queued_frames = bt.playout_queued_frames;
    out.online_sources_count = online_sources;
    out.signal_uptime_ms = signal_uptime_ms;
    out.idr_requests_sent = idr_requests;
    return out;
}

}  // namespace lvm
