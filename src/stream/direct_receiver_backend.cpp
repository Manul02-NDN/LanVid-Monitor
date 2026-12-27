#include "stream/direct_receiver_backend.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "common/util.hpp"

namespace lvm {

namespace {

const char* codec_to_name(int32_t codec) noexcept {
    switch (codec) {
        case LV_CODEC_LANVID_DCT: return "DCT";
        case LV_CODEC_H264: return "H.264";
        case LV_CODEC_H265: return "H.265";
        default: return "";
    }
}

float calc_peak_dbfs_pcm16(const int16_t* samples, size_t count) noexcept {
    int peak = 0;
    for (size_t i = 0; i < count; ++i) {
        const int v = std::abs(int(samples[i]));
        if (v > peak) peak = v;
    }
    return peak > 0 ? 20.0f * std::log10(float(peak) / 32768.0f) : -120.0f;
}

float calc_peak_dbfs_f32(const float* samples, size_t count) noexcept {
    float peak = 0.0f;
    for (size_t i = 0; i < count; ++i) {
        const float v = std::fabs(samples[i]);
        if (v > peak) peak = v;
    }
    return peak > 1e-6f ? 20.0f * std::log10(std::min(peak, 1.0f)) : -120.0f;
}

}  // namespace

DirectReceiverBackend::~DirectReceiverBackend() {
    stop();
}

LvmErrorCode DirectReceiverBackend::start(const LvmConfig& cfg, FrameMailbox* mailbox,
                                          FramePublishedCallback on_published) {
    stop();
    if (!mailbox) return LVM_ERR_INVALID_ARG;

    const uint32_t delay_ms = std::clamp<uint32_t>(
        cfg.playout_delay_ms ? cfg.playout_delay_ms : 33u,
        FramePlayoutQueue::kMinDelayMs, FramePlayoutQueue::kMaxDelayMs);
    const bool fixed_mode = (cfg.playout_fixed_mode != 0);
    const double base_audio_ms = (cfg.audio_target_ms > 0.0) ? cfg.audio_target_ms : 12.0;

    LV_ReceiverConfig rcfg{};
    lv_sdk_receiver_config_default(&rcfg);
    detail::copy_cstr(rcfg.bind_ip, cfg.bind_ip[0] ? cfg.bind_ip : "0.0.0.0");
    rcfg.bind_port = (cfg.video_port == 0 && !cfg.allow_ephemeral_port) ? 5000 : cfg.video_port;
    rcfg.output_format = (cfg.output_format == LVM_PIXEL_RGBA8888) ? LV_PIXEL_FORMAT_RGBA8888
                                                                   : LV_PIXEL_FORMAT_BGRA8888;
    rcfg.decode_threads = cfg.decode_threads;
    rcfg.conceal_mode = (cfg.conceal_mode == LVM_CONCEAL_GRAY) ? LV_CONCEALMENT_GRAY
                                                               : LV_CONCEALMENT_PREV_FRAME;
    // Generous assembler timeout (>= 120 ms) prevents mid-frame slice timeouts & horizontal striping
    // on high-resolution (1080p/1440p/4K portrait & landscape) DCT streams without adding latency
    // to complete frames (complete frames are emitted immediately upon final slice arrival).
    rcfg.frame_timeout_ms = std::clamp(std::max(120.0, double(delay_ms)), 120.0, 250.0);
    rcfg.audio_target_ms = std::clamp(fixed_mode ? double(delay_ms) : base_audio_ms, 5.0, 250.0);
    // Audio playback is handled natively by Monitor's cross-platform AudioOutput (macOS/Win/Linux).
    rcfg.enable_os_audio = 0;
    // Discovery is handled centrally by LanAdvertiser (:5023 + :5099) + MdnsAdvertiser.
    rcfg.enable_discovery = 0;
    detail::copy_cstr(rcfg.device_name, cfg.device_name[0] ? cfg.device_name : "LanVid Monitor");

    LvReceiverHandle* handle = lv_receiver_create();
    if (!handle) return LVM_ERR_INTERNAL;

    playout_.start(mailbox, std::move(on_published), delay_ms, fixed_mode);

    {
        std::lock_guard<std::mutex> lk(handle_mu_);
        integrity_.reset();
        dst_format_ = LvmPixelFormat(cfg.output_format);
        device_name_ = cfg.device_name[0] ? cfg.device_name : "Direct LanVid Stream";
        pinned_ip_ = cfg.pinned_sender_ip;
        base_audio_target_ms_ = base_audio_ms;
        last_frame_us_.store(0, std::memory_order_release);
        audio_peak_dbfs_.store(-120.0f, std::memory_order_release);
        rx_ = handle;
    }

    lv_receiver_set_volume(handle, std::clamp(cfg.audio_volume, 0.0f, 1.5f));
    lv_receiver_set_pipeline_profile(handle, pipeline_profile_.load(std::memory_order_relaxed));
    lv_receiver_set_video_callback(handle, &DirectReceiverBackend::video_cb_trampoline, this);
    lv_receiver_set_audio_callback(handle, &DirectReceiverBackend::audio_cb_trampoline, this);

    const int rc = lv_sdk_receiver_start(handle, &rcfg);
    if (rc != LV_OK) {
        lv_receiver_set_video_callback(handle, nullptr, nullptr);
        lv_receiver_set_audio_callback(handle, nullptr, nullptr);
        lv_receiver_destroy(handle);
        playout_.stop();
        std::lock_guard<std::mutex> lk(handle_mu_);
        rx_ = nullptr;
        return (rc == LV_ERR_SOCKET) ? LVM_ERR_SOCKET : LVM_ERR_INTERNAL;
    }

    const uint16_t port = lv_receiver_get_local_port(handle);
    {
        std::lock_guard<std::mutex> lk(handle_mu_);
        active_rcfg_ = rcfg;
        active_rcfg_.bind_port = port;
        source_id_ = "direct:" + std::to_string(port);
        silence_late_baseline_ = 0;
        last_restart_us_ = 0;
        tracking_silence_ = false;
    }
    bound_port_.store(port, std::memory_order_release);
    running_.store(true, std::memory_order_release);
    return LVM_OK;
}

void DirectReceiverBackend::stop() {
    running_.store(false, std::memory_order_release);
    LvReceiverHandle* dead = nullptr;
    {
        std::lock_guard<std::mutex> lk(handle_mu_);
        dead = rx_;
        rx_ = nullptr;
    }
    if (dead) {
        lv_receiver_set_video_callback(dead, nullptr, nullptr);
        lv_receiver_set_audio_callback(dead, nullptr, nullptr);
        lv_receiver_stop(dead);
        lv_receiver_destroy(dead);
    }
    playout_.stop();
    bound_port_.store(0, std::memory_order_release);
    last_frame_us_.store(0, std::memory_order_release);
}

void DirectReceiverBackend::video_cb_trampoline(const LV_VideoFrameView* frame, void* ud) {
    if (!frame || !ud) return;
    static_cast<DirectReceiverBackend*>(ud)->on_video_frame(*frame);
}

void DirectReceiverBackend::audio_cb_trampoline(const LV_AudioChunkView* audio, void* ud) {
    if (!audio || !ud) return;
    static_cast<DirectReceiverBackend*>(ud)->on_audio_chunk(*audio);
}

void DirectReceiverBackend::on_video_frame(const LV_VideoFrameView& frame) {
    if (!running_.load(std::memory_order_acquire) || !frame.data || frame.width <= 0 ||
        frame.height <= 0) {
        return;
    }

    const uint64_t now = detail::now_steady_us();
    last_frame_us_.store(now, std::memory_order_release);

    if (!integrity_.accept(frame.width, frame.height, frame.slices_ok, frame.slices_total, now)) {
        return;
    }

    FrameMeta meta{};
    meta.width = frame.width;
    meta.height = frame.height;
    meta.src_stride = frame.stride;
    meta.src_format = (frame.pixel_format == LV_PIXEL_FORMAT_RGBA8888) ? LVM_PIXEL_RGBA8888
                                                                       : LVM_PIXEL_BGRA8888;
    meta.dst_format = dst_format_;
    meta.protocol_frame_id = frame.frame_id;
    meta.timestamp_us = frame.timestamp_us;
    meta.slices_ok = frame.slices_ok;
    meta.slices_total = frame.slices_total;
    meta.codec = frame.codec;
    meta.is_keyframe = frame.is_keyframe;
    meta.quality = frame.quality;
    meta.captured_steady_us = now;

    playout_.push(source_id_, frame.data, meta, now);
}

void DirectReceiverBackend::on_audio_chunk(const LV_AudioChunkView& audio) {
    if (!audio.data || audio.num_frames <= 0 || audio.channels <= 0) return;
    const size_t total = size_t(audio.num_frames) * size_t(audio.channels);
    float peak = -120.0f;
    if (audio.audio_format == LV_AUDIO_FORMAT_F32) {
        peak = calc_peak_dbfs_f32(static_cast<const float*>(audio.data), total);
    } else {
        peak = calc_peak_dbfs_pcm16(static_cast<const int16_t*>(audio.data), total);
    }
    audio_peak_dbfs_.store(peak, std::memory_order_relaxed);
}

void DirectReceiverBackend::service(uint64_t now_us) {
    if (!running_.load(std::memory_order_acquire)) return;
    const uint64_t last = last_frame_us_.load(std::memory_order_acquire);
    if (last == 0 || now_us < last) return;

    // Detect sender restart where frame_id resets to 1: FrameAssembler drops packets <= last_finalized_id_
    // as late_packets. If video has been silent >= 250 ms and late_packets are actively climbing,
    // cleanly reset LvReceiverHandle on the exact same bound UDP port to accept the new epoch.
    const uint64_t silent_us = now_us - last;
    if (silent_us < 250'000ull) {
        tracking_silence_ = false;
        return;
    }

    std::lock_guard<std::mutex> lk(handle_mu_);
    if (!rx_) return;
    LV_StreamStats st{};
    lv_receiver_get_stream_stats(rx_, &st);
    if (!tracking_silence_) {
        tracking_silence_ = true;
        silence_late_baseline_ = st.late_packets;
        return;
    }
    if (st.late_packets > silence_late_baseline_ &&
        (last_restart_us_ == 0 || now_us >= last_restart_us_ + 500'000ull)) {
        last_restart_us_ = now_us;
        tracking_silence_ = false;
        silence_late_baseline_ = 0;
        integrity_.reset();
        playout_.reset();
        lv_sdk_receiver_start(rx_, &active_rcfg_);
    }
}

std::vector<LvmSourceInfo> DirectReceiverBackend::query_sources() {
    std::vector<LvmSourceInfo> out;
    if (!running_.load(std::memory_order_acquire)) return out;

    LV_StreamStats st{};
    std::string sid;
    std::string pinned;
    {
        std::lock_guard<std::mutex> lk(handle_mu_);
        if (!rx_) return out;
        lv_receiver_get_stream_stats(rx_, &st);
        sid = source_id_;
        pinned = pinned_ip_;
    }

    const uint64_t now = detail::now_steady_us();
    const uint64_t last = last_frame_us_.load(std::memory_order_acquire);
    const bool streaming = (last > 0 && now >= last && (now - last) < 1'500'000ull);
    if (!streaming && st.frames_total == 0) {
        return out;
    }

    LvmSourceInfo info{};
    detail::copy_cstr(info.source_id, sid);
    detail::copy_cstr(info.label, "Direct Stream");
    detail::copy_cstr(info.source_name, pinned.empty() ? "LanVid Direct" : pinned);
    detail::copy_cstr(info.sender_ip, pinned);
    info.listen_port = bound_port_.load(std::memory_order_acquire);
    info.slot_index = 0;
    info.online = 1;
    info.streaming = streaming ? 1 : 0;
    info.width = st.width;
    info.height = st.height;
    info.fps = st.fps;
    detail::copy_cstr(info.codec, codec_to_name(st.active_codec));
    info.bitrate_mbps = st.bitrate_mbps;
    info.latency_ms = st.latency_p50_ms;
    info.battery_pct = -1;
    info.temp_c = -100;
    info.audio_peak_dbfs = audio_peak_dbfs_.load(std::memory_order_relaxed);
    info.frames = st.frames_total;
    out.push_back(info);
    return out;
}

LvmErrorCode DirectReceiverBackend::select_source(const std::string& /*source_id*/) {
    return running_.load(std::memory_order_acquire) ? LVM_OK : LVM_ERR_NOT_RUNNING;
}

LvmErrorCode DirectReceiverBackend::pin_sender_ip(const std::string& sender_ip) {
    std::lock_guard<std::mutex> lk(handle_mu_);
    pinned_ip_ = sender_ip;
    return LVM_OK;
}

void DirectReceiverBackend::clear_selection() {
    playout_.reset();
}

LvmErrorCode DirectReceiverBackend::request_keyframe() {
    if (!running_.load(std::memory_order_acquire)) return LVM_ERR_NOT_RUNNING;
    std::lock_guard<std::mutex> lk(handle_mu_);
    if (rx_) lv_receiver_request_keyframe(rx_);
    return LVM_OK;
}

LvmErrorCode DirectReceiverBackend::set_playout_delay(uint32_t delay_ms, bool fixed_mode) {
    if (!running_.load(std::memory_order_acquire)) return LVM_ERR_NOT_RUNNING;
    const uint32_t clamped = std::clamp(delay_ms, FramePlayoutQueue::kMinDelayMs,
                                        FramePlayoutQueue::kMaxDelayMs);
    playout_.set_delay(clamped, fixed_mode);

    std::lock_guard<std::mutex> lk(handle_mu_);
    active_rcfg_.frame_timeout_ms = std::clamp(std::max(120.0, double(clamped)), 120.0, 250.0);
#if defined(LV_SDK_VERSION_MAJOR) && (LV_SDK_VERSION_MAJOR >= 3)
    if (rx_) {
        const double audio_ms = std::clamp(fixed_mode ? double(clamped) : base_audio_target_ms_,
                                           5.0, 250.0);
        lv_receiver_set_audio_target_ms(rx_, audio_ms);
    }
#endif
    return LVM_OK;
}

LvmErrorCode DirectReceiverBackend::set_concealment_mode(LvmConcealmentMode mode) {
    std::lock_guard<std::mutex> lk(handle_mu_);
    if (!rx_) return LVM_ERR_NOT_RUNNING;
    lv_receiver_set_concealment(rx_, (mode == LVM_CONCEAL_GRAY) ? LV_CONCEALMENT_GRAY
                                                                : LV_CONCEALMENT_PREV_FRAME);
    return LVM_OK;
}

LvmErrorCode DirectReceiverBackend::set_audio_target_ms(double target_ms) {
    std::lock_guard<std::mutex> lk(handle_mu_);
    base_audio_target_ms_ = std::clamp(target_ms, 5.0, 250.0);
    if (!rx_) return LVM_ERR_NOT_RUNNING;
#if defined(LV_SDK_VERSION_MAJOR) && (LV_SDK_VERSION_MAJOR >= 3)
    const int rc = lv_receiver_set_audio_target_ms(rx_, base_audio_target_ms_);
    return (rc == LV_OK) ? LVM_OK : LVM_ERR_INVALID_ARG;
#else
    return LVM_OK;
#endif
}

void DirectReceiverBackend::set_audio_volume(float volume) {
    std::lock_guard<std::mutex> lk(handle_mu_);
    if (rx_) lv_receiver_set_volume(rx_, std::clamp(volume, 0.0f, 1.5f));
}

LvmErrorCode DirectReceiverBackend::set_pipeline_profile(uint8_t profile) {
    const uint8_t p = (profile != 0u) ? 1u : 0u;
    pipeline_profile_.store(p, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lk(handle_mu_);
    if (rx_) {
        lv_receiver_set_pipeline_profile(rx_, p);
    }
    return LVM_OK;
}

int DirectReceiverBackend::pop_audio_pcm16(int16_t* stereo_out, int num_frames) {
    if (!stereo_out || num_frames <= 0 || !running_.load(std::memory_order_acquire)) return 0;
    std::lock_guard<std::mutex> lk(handle_mu_);
    if (!rx_) return 0;
    return lv_receiver_pop_audio_pcm16(rx_, stereo_out, num_frames);
}

BackendTelemetry DirectReceiverBackend::collect_telemetry() const {
    BackendTelemetry t{};
    LV_StreamStats st{};
    {
        std::lock_guard<std::mutex> lk(handle_mu_);
        if (!rx_) return t;
        lv_receiver_get_stream_stats(rx_, &st);
    }
    const PlayoutStats ps = playout_.stats();
    t.width = st.width;
    t.height = st.height;
    t.fps = st.fps;
    t.bitrate_mbps = st.bitrate_mbps;
    t.latency_p50_ms = st.latency_p50_ms;
    t.latency_p99_ms = st.latency_p99_ms;
    t.packet_loss_pct = st.packet_loss_pct;
    t.frames_total = st.frames_total;
    t.frames_concealed = st.frames_concealed;
    t.packets_total = st.packets_total;
    t.fec_recovered = st.fec_recovered;
    t.crc_errors = st.crc_errors;
    t.late_packets = st.late_packets;
    t.active_codec = st.active_codec;
    t.codec_is_hardware = st.codec_is_hardware;
    t.codec_name = codec_to_name(st.active_codec);
    t.codec_backend = st.codec_backend;
    t.audio_packets = st.audio_packets;
    t.audio_kbps = st.audio_kbps;
    t.audio_buffer_ms = st.audio_buffer_ms;
    t.source_audio_peak_dbfs = audio_peak_dbfs_.load(std::memory_order_relaxed);
    t.effective_playout_ms = ps.effective_delay_ms;
    t.playout_jitter_ms = ps.jitter_ms;
    t.playout_queued_frames = ps.queued_frames;
    return t;
}

}  // namespace lvm
