#include "stream/multicam_selector_backend.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "common/lv_diag_flight_recorder.h"
#include "common/util.hpp"

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
using NativeSock = SOCKET;
static constexpr NativeSock kInvalidSock = INVALID_SOCKET;
static inline void close_native_sock(NativeSock s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
using NativeSock = int;
static constexpr NativeSock kInvalidSock = -1;
static inline void close_native_sock(NativeSock s) { ::close(s); }
#endif

namespace lvm {

namespace {

inline uint16_t rd_le16(const uint8_t* p) noexcept {
    return uint16_t(p[0]) | (uint16_t(p[1]) << 8);
}

inline uint32_t rd_le32(const uint8_t* p) noexcept {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

inline void wr_le16(uint8_t* p, uint16_t v) noexcept {
    p[0] = uint8_t(v & 0xFFu);
    p[1] = uint8_t((v >> 8) & 0xFFu);
}

inline void wr_le32(uint8_t* p, uint32_t v) noexcept {
    p[0] = uint8_t(v & 0xFFu);
    p[1] = uint8_t((v >> 8) & 0xFFu);
    p[2] = uint8_t((v >> 16) & 0xFFu);
    p[3] = uint8_t((v >> 24) & 0xFFu);
}

// Standard Castagnoli CRC-32C (polynomial 0x82F63B78) matching LVSP v1 packet verification.
uint32_t crc32c_update(uint32_t crc, const uint8_t* data, size_t len) noexcept {
    uint32_t c = ~crc;
    for (size_t i = 0; i < len; ++i) {
        c ^= data[i];
        for (int b = 0; b < 8; ++b) {
            c = (c >> 1) ^ (0x82F63B78u & (0u - (c & 1u)));
        }
    }
    return ~c;
}

std::string ipv4_be_to_string(uint32_t ip_be) {
    char buf[INET_ADDRSTRLEN]{};
    in_addr a{};
    a.s_addr = ip_be;
    ::inet_ntop(AF_INET, &a, buf, sizeof(buf));
    return buf;
}

const char* codec_to_name(int32_t codec) noexcept {
    switch (codec) {
        case LV_CODEC_LANVID_DCT: return "DCT";
        case LV_CODEC_H264: return "H.264";
        case LV_CODEC_H265: return "H.265";
        default: return "";
    }
}

void set_sockbuf_max(NativeSock s, int opt, int target_bytes) {
    // Step down smoothly (1 MB decrements in the 4..16 MB range) so macOS gets ~7 MB out of
    // its 8 MB kern.ipc.maxsockbuf limit instead of dropping straight to 4 MB.
    static constexpr int kCandidates[] = {
        32 * 1024 * 1024, 16 * 1024 * 1024, 12 * 1024 * 1024, 8 * 1024 * 1024,
        7 * 1024 * 1024,  6 * 1024 * 1024,  5 * 1024 * 1024,  4 * 1024 * 1024,
        2 * 1024 * 1024,  1 * 1024 * 1024,  512 * 1024,       256 * 1024,
    };
    for (int sz : kCandidates) {
        if (sz > target_bytes) continue;
        if (::setsockopt(s, SOL_SOCKET, opt, reinterpret_cast<const char*>(&sz), sizeof(sz)) == 0) {
            return;
        }
    }
}

void set_sock_nonblocking(NativeSock s) {
#if defined(_WIN32)
    u_long mode = 1;
    ioctlsocket(s, FIONBIO, &mode);
#else
    const int fl = ::fcntl(s, F_GETFL, 0);
    if (fl >= 0) ::fcntl(s, F_SETFL, fl | O_NONBLOCK);
#endif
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

MultiCamSelectorBackend::~MultiCamSelectorBackend() {
    stop();
}

int MultiCamSelectorBackend::compute_decode_threads(bool is_selected, bool multiview_active) noexcept {
    const int hw = std::max(1, int(std::thread::hardware_concurrency()));
    if (!is_selected) {
        return 1;  // Strictly 1 decode thread per auxiliary preview slot
    }
    if (multiview_active) {
        // Bound selected slot threads alongside 8 aux preview slots so 4-core CPUs never oversubscribe
        return (hw <= 4) ? 1 : std::clamp(hw / 2, 2, 4);
    }
    return std::clamp(hw, 1, 4);  // 2..4 threads for Solo/selected on multi-core CPUs
}

int MultiCamSelectorBackend::parse_slot_index(const std::string& source_id) {
    constexpr const char* kPrefix = "slot:";
    if (source_id.rfind(kPrefix, 0) != 0) return -1;
    const char* p = source_id.c_str() + std::strlen(kPrefix);
    if (!*p) return -1;
    char* end = nullptr;
    const long v = std::strtol(p, &end, 10);
    if (!end || *end != '\0' || v < 0 || v >= 16) return -1;
    return int(v);
}

LvmErrorCode MultiCamSelectorBackend::start(const LvmConfig& cfg, FrameMailbox* mailbox,
                                            FramePublishedCallback on_published) {
    stop();
    if (!mailbox) return LVM_ERR_INVALID_ARG;

#if defined(_WIN32)
    WSADATA wd{};
    WSAStartup(MAKEWORD(2, 2), &wd);
#endif

    const std::string bind_ip = cfg.bind_ip[0] ? cfg.bind_ip : "0.0.0.0";
    const uint16_t req_port = (cfg.video_port == 0 && !cfg.allow_ephemeral_port) ? 5006 : cfg.video_port;

    // 1. Open and bind main Demux UDP socket on bind_ip:video_port
    NativeSock ds = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (ds == kInvalidSock) return LVM_ERR_SOCKET;

    int reuse = 1;
    ::setsockopt(ds, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
    set_sockbuf_max(ds, SO_RCVBUF, 32 * 1024 * 1024);
    set_sockbuf_max(ds, SO_SNDBUF, 4 * 1024 * 1024);

    sockaddr_in daddr{};
    daddr.sin_family = AF_INET;
    daddr.sin_port = htons(req_port);
    daddr.sin_addr.s_addr = INADDR_ANY;
    if (!bind_ip.empty() && bind_ip != "0.0.0.0" && bind_ip != "auto") {
        if (::inet_pton(AF_INET, bind_ip.c_str(), &daddr.sin_addr) != 1) {
            close_native_sock(ds);
            return LVM_ERR_INVALID_ARG;
        }
    }
    if (::bind(ds, reinterpret_cast<const sockaddr*>(&daddr), sizeof(daddr)) != 0) {
        close_native_sock(ds);
        return LVM_ERR_SOCKET;
    }

    sockaddr_in actual_daddr{};
#if defined(_WIN32)
    int alen = sizeof(actual_daddr);
#else
    socklen_t alen = sizeof(actual_daddr);
#endif
    uint16_t actual_vport = req_port;
    if (::getsockname(ds, reinterpret_cast<sockaddr*>(&actual_daddr), &alen) == 0) {
        actual_vport = ntohs(actual_daddr.sin_port);
    }
    set_sock_nonblocking(ds);

    // 2. Open loopback relay socket (forwards ONLY selected source to internal LvReceiverHandle)
    NativeSock rs = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (rs == kInvalidSock) {
        close_native_sock(ds);
        return LVM_ERR_SOCKET;
    }
    set_sockbuf_max(rs, SO_SNDBUF, 16 * 1024 * 1024);
    set_sockbuf_max(rs, SO_RCVBUF, 4 * 1024 * 1024);
    sockaddr_in rbind{};
    rbind.sin_family = AF_INET;
    rbind.sin_port = 0;
    rbind.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::bind(rs, reinterpret_cast<const sockaddr*>(&rbind), sizeof(rbind)) != 0) {
        close_native_sock(rs);
        close_native_sock(ds);
        return LVM_ERR_SOCKET;
    }
    set_sock_nonblocking(rs);

    // 3. Prepare internal LvReceiverHandle config (full CPU decode + generous high-res timeout!)
    const uint32_t delay_ms = std::clamp<uint32_t>(
        cfg.playout_delay_ms ? cfg.playout_delay_ms : 33u,
        FramePlayoutQueue::kMinDelayMs, FramePlayoutQueue::kMaxDelayMs);
    const bool fixed_mode = (cfg.playout_fixed_mode != 0);
    const double base_audio_ms = (cfg.audio_target_ms > 0.0) ? cfg.audio_target_ms : 12.0;

    LV_ReceiverConfig rcfg{};
    lv_sdk_receiver_config_default(&rcfg);
    detail::copy_cstr(rcfg.bind_ip, "127.0.0.1");
    rcfg.bind_port = 0;  // ephemeral loopback port
    rcfg.output_format = (cfg.output_format == LVM_PIXEL_RGBA8888) ? LV_PIXEL_FORMAT_RGBA8888
                                                                   : LV_PIXEL_FORMAT_BGRA8888;
    rcfg.decode_threads = (cfg.decode_threads > 0)
                              ? cfg.decode_threads
                              : compute_decode_threads(true, multiview_enabled_.load(std::memory_order_acquire));
    rcfg.conceal_mode = (cfg.conceal_mode == LVM_CONCEAL_GRAY) ? LV_CONCEALMENT_GRAY
                                                               : LV_CONCEALMENT_PREV_FRAME;
    rcfg.frame_timeout_ms = std::clamp(std::max(120.0, double(delay_ms)), 120.0, 250.0);
    rcfg.audio_target_ms = std::clamp(fixed_mode ? double(delay_ms) : base_audio_ms, 5.0, 250.0);
    rcfg.enable_os_audio = 0;
    rcfg.enable_discovery = 0;
    detail::copy_cstr(rcfg.device_name, cfg.device_name[0] ? cfg.device_name : "LanVid Monitor");

    // 4. Optional Tally / Intercom / ConfigSync listener (:5022)
    LvTallyIntercomHandle* tally = nullptr;
    uint16_t actual_tally_port = 0;
    if (cfg.enable_tally) {
        const uint16_t req_tport =
            (cfg.tally_port == 0 && !cfg.allow_ephemeral_port) ? 5022 : cfg.tally_port;
        tally = lv_tally_intercom_create_studio(req_tport);
        if (tally) {
            actual_tally_port = lv_tally_intercom_port(tally);
            lv_tally_intercom_set_video_config_sync_callback(
                tally, &MultiCamSelectorBackend::config_sync_cb_trampoline, this);
        }
    }

    // 5. Initialize slots & playout scheduler
    const uint32_t mslots = std::clamp<uint32_t>(cfg.max_slots ? cfg.max_slots : 16u, 1u, 16u);
    {
        std::lock_guard<std::mutex> slk(slots_mu_);
        slots_.clear();
        slots_.resize(mslots);
        for (uint32_t i = 0; i < mslots; ++i) {
            slots_[i].label = "CAM " + std::to_string(i + 1);
        }
        if (cfg.pinned_sender_ip[0] != '\0') {
            slots_[0].pinned_ip = cfg.pinned_sender_ip;
        }
    }

    playout_.start(mailbox, std::move(on_published), delay_ms, fixed_mode);

    {
        std::lock_guard<std::mutex> rlk(rx_mu_);
        rx_cfg_ = rcfg;
        tally_ = tally;
        dst_format_ = LvmPixelFormat(cfg.output_format);
        max_slots_ = mslots;
        playout_delay_ms_ = delay_ms;
        playout_fixed_ = fixed_mode;
        base_audio_target_ms_ = base_audio_ms;
        audio_volume_ = std::clamp(cfg.audio_volume, 0.0f, 1.5f);
        enable_tally_indicator_ = (cfg.enable_tally_indicator != 0);
        integrity_.reset();
        silence_late_baseline_ = 0;
        last_epoch_reset_us_ = 0;
        tracking_silence_ = false;
    }

    demux_sock_.store(int64_t(ds), std::memory_order_release);
    relay_sock_.store(int64_t(rs), std::memory_order_release);
    rx_loopback_port_.store(0, std::memory_order_release);
    selected_slot_.store(-1, std::memory_order_release);
    selected_ep_key_.store(0, std::memory_order_release);
    selected_dst_ip_.store(0, std::memory_order_release);
    selected_dst_port_.store(0, std::memory_order_release);
    selected_gen_.store(0, std::memory_order_release);
    pending_rx_reset_.store(false, std::memory_order_release);
    last_decoded_frame_us_.store(0, std::memory_order_release);
    audio_peak_dbfs_.store(-120.0f, std::memory_order_release);

    selected_spsc_ = std::make_unique<SpscPacketRing>(4096u);
    for (size_t i = 0; i < kMaxDemuxSlots; ++i) {
        slot_mailboxes_[i].clear();
        slot_audio_peak_dbfs_[i].store(-120.0f, std::memory_order_relaxed);
        aux_ep_keys_[i].store(0, std::memory_order_relaxed);
        aux_dst_ips_[i].store(0, std::memory_order_relaxed);
        aux_dst_ports_[i].store(0, std::memory_order_relaxed);
        aux_loopback_ports_[i].store(0, std::memory_order_relaxed);
        spsc_rings_[i] = std::make_unique<SpscPacketRing>(512u);
    }

    chronosync_open_ = (lv_chronosync_open(&chronosync_, 1) != 0);
    if (chronosync_open_) {
        lv_diag_record(0u, LV_DIAG_DOM_CHRONOSYNC, LV_DIAG_EVT_SHM_ATTACH, 1, 0);
    }

    bound_video_port_.store(actual_vport, std::memory_order_release);
    bound_tally_port_.store(actual_tally_port, std::memory_order_release);
    stop_demux_.store(false, std::memory_order_release);
    dispatch_has_work_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);

    dispatch_thread_ = std::thread(&MultiCamSelectorBackend::dispatch_loop, this);
    demux_thread_ = std::thread(&MultiCamSelectorBackend::demux_loop, this);
    return LVM_OK;
}

void MultiCamSelectorBackend::stop() {
    stop_demux_.store(true, std::memory_order_release);
    running_.store(false, std::memory_order_release);
    dispatch_wake_cv_.notify_all();
    if (demux_thread_.joinable()) demux_thread_.join();
    if (dispatch_thread_.joinable()) dispatch_thread_.join();

    if (chronosync_open_) {
        lv_chronosync_close(&chronosync_);
        chronosync_open_ = false;
    }

    LvReceiverHandle* dead_rx = nullptr;
    LvTallyIntercomHandle* dead_tally = nullptr;
    {
        std::lock_guard<std::mutex> rlk(rx_mu_);
        stop_all_aux_decoders_locked();
        dead_rx = rx_;
        rx_ = nullptr;
        dead_tally = tally_;
        tally_ = nullptr;
    }
    if (dead_rx) {
        lv_receiver_set_video_callback(dead_rx, nullptr, nullptr);
        lv_receiver_set_audio_callback(dead_rx, nullptr, nullptr);
        lv_receiver_stop(dead_rx);
        lv_receiver_destroy(dead_rx);
    }
    if (dead_tally) {
        lv_tally_intercom_set_video_config_sync_callback(dead_tally, nullptr, nullptr);
        lv_tally_intercom_destroy(dead_tally);
    }

    playout_.stop();

    const int64_t ds = demux_sock_.exchange(-1, std::memory_order_acq_rel);
    if (ds >= 0) close_native_sock(NativeSock(ds));
    const int64_t rs = relay_sock_.exchange(-1, std::memory_order_acq_rel);
    if (rs >= 0) close_native_sock(NativeSock(rs));

    selected_spsc_.reset();
    for (auto& r : spsc_rings_) r.reset();
    for (auto& mb : slot_mailboxes_) mb.clear();
    selected_slot_.store(-1, std::memory_order_release);
    selected_ep_key_.store(0, std::memory_order_release);
    selected_dst_ip_.store(0, std::memory_order_release);
    selected_dst_port_.store(0, std::memory_order_release);
    rx_loopback_port_.store(0, std::memory_order_release);
    bound_video_port_.store(0, std::memory_order_release);
    bound_tally_port_.store(0, std::memory_order_release);
}

bool MultiCamSelectorBackend::restart_internal_receiver_locked() {
    // Caller holds rx_mu_.
    if (rx_) {
        lv_receiver_set_video_callback(rx_, nullptr, nullptr);
        lv_receiver_set_audio_callback(rx_, nullptr, nullptr);
        lv_receiver_stop(rx_);
        lv_receiver_destroy(rx_);
        rx_ = nullptr;
    }
    rx_loopback_port_.store(0, std::memory_order_release);
    integrity_.reset();
    last_decoded_frame_us_.store(0, std::memory_order_release);
    tracking_silence_ = false;
    silence_late_baseline_ = 0;

    LvReceiverHandle* h = lv_receiver_create();
    if (!h) return false;
    lv_receiver_set_volume(h, audio_volume_);
    lv_receiver_set_pipeline_profile(h, pipeline_profile_.load(std::memory_order_relaxed));
    lv_receiver_set_video_callback(h, &MultiCamSelectorBackend::video_cb_trampoline, this);
    lv_receiver_set_audio_callback(h, &MultiCamSelectorBackend::audio_cb_trampoline, this);

    LV_ReceiverConfig cfg = rx_cfg_;
    cfg.bind_port = 0;
    cfg.decode_threads = compute_decode_threads(true, multiview_enabled_.load(std::memory_order_acquire));
    if (lv_sdk_receiver_start(h, &cfg) != LV_OK) {
        lv_receiver_set_video_callback(h, nullptr, nullptr);
        lv_receiver_set_audio_callback(h, nullptr, nullptr);
        lv_receiver_destroy(h);
        return false;
    }

    const uint16_t lp = lv_receiver_get_local_port(h);
    rx_ = h;
    rx_loopback_port_.store(lp, std::memory_order_release);
    return lp != 0;
}

void MultiCamSelectorBackend::video_cb_trampoline(const LV_VideoFrameView* frame, void* ud) {
    if (!frame || !ud) return;
    static_cast<MultiCamSelectorBackend*>(ud)->on_video_frame(*frame);
}

void MultiCamSelectorBackend::audio_cb_trampoline(const LV_AudioChunkView* audio, void* ud) {
    if (!audio || !ud) return;
    static_cast<MultiCamSelectorBackend*>(ud)->on_audio_chunk(*audio);
}

void MultiCamSelectorBackend::aux_video_cb_trampoline(const LV_VideoFrameView* frame, void* ud) {
    if (!frame || !ud) return;
    auto* ctx = static_cast<AuxCallbackCtx*>(ud);
    if (ctx->self) ctx->self->on_aux_video_frame(ctx->slot, *frame);
}

void MultiCamSelectorBackend::aux_audio_cb_trampoline(const LV_AudioChunkView* audio, void* ud) {
    if (!audio || !ud) return;
    auto* ctx = static_cast<AuxCallbackCtx*>(ud);
    if (ctx->self) ctx->self->on_aux_audio_chunk(ctx->slot, *audio);
}

void MultiCamSelectorBackend::config_sync_cb_trampoline(const LV_VideoConfigSync* cfg, void* ud) {
    if (!cfg || !ud) return;
    static_cast<MultiCamSelectorBackend*>(ud)->on_remote_config_sync(*cfg);
}

void MultiCamSelectorBackend::on_remote_config_sync(const LV_VideoConfigSync& cfg) {
    if (cfg.camera_id == 0) return;
    std::lock_guard<std::mutex> slk(slots_mu_);
    // Attach camera_id & friendly badge tag to the matching or selected slot.
    int target = -1;
    for (size_t i = 0; i < slots_.size(); ++i) {
        if (slots_[i].camera_id == cfg.camera_id) {
            target = int(i);
            break;
        }
    }
    if (target < 0) {
        const int sel = selected_slot_.load(std::memory_order_acquire);
        if (sel >= 0 && size_t(sel) < slots_.size() && slots_[size_t(sel)].bound) {
            target = sel;
        } else {
            for (size_t i = 0; i < slots_.size(); ++i) {
                if (slots_[i].bound && slots_[i].camera_id == 0) {
                    target = int(i);
                    break;
                }
            }
        }
    }
    if (target >= 0) {
        auto& s = slots_[size_t(target)];
        s.camera_id = cfg.camera_id;
        if (cfg.assigned_cam_tag[0] != '\0') {
            s.label = cfg.assigned_cam_tag;
            if (s.source_name.empty() || s.source_name == s.sender_ip) {
                s.source_name = cfg.assigned_cam_tag;
            }
        }
    }
}

void MultiCamSelectorBackend::on_video_frame(const LV_VideoFrameView& frame) {
    if (!running_.load(std::memory_order_acquire) || !frame.data || frame.width <= 0 ||
        frame.height <= 0) {
        return;
    }
    const int slot = selected_slot_.load(std::memory_order_acquire);
    if (slot < 0) return;

    const uint64_t now = detail::now_steady_us();
    last_decoded_frame_us_.store(now, std::memory_order_release);

    if (!integrity_.accept(frame.width, frame.height, frame.slices_ok, frame.slices_total, now)) {
        return;
    }

    // Keep selected slot dimensions & codec up to date for UI source cards.
    {
        std::lock_guard<std::mutex> slk(slots_mu_);
        if (size_t(slot) < slots_.size()) {
            slots_[size_t(slot)].width = frame.width;
            slots_[size_t(slot)].height = frame.height;
            slots_[size_t(slot)].codec = frame.codec;
        }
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

    if (size_t(slot) < kMaxDemuxSlots && multiview_enabled_.load(std::memory_order_acquire)) {
        (void)slot_mailboxes_[size_t(slot)].publish(frame.data, meta);
    }
    playout_.push("slot:" + std::to_string(slot), frame.data, meta, now);
}

void MultiCamSelectorBackend::on_audio_chunk(const LV_AudioChunkView& audio) {
    if (!audio.data || audio.num_frames <= 0 || audio.channels <= 0) return;
    const size_t total = size_t(audio.num_frames) * size_t(audio.channels);
    float peak = -120.0f;
    if (audio.audio_format == LV_AUDIO_FORMAT_F32) {
        peak = calc_peak_dbfs_f32(static_cast<const float*>(audio.data), total);
    } else {
        peak = calc_peak_dbfs_pcm16(static_cast<const int16_t*>(audio.data), total);
    }
    audio_peak_dbfs_.store(peak, std::memory_order_relaxed);
    const int slot = selected_slot_.load(std::memory_order_acquire);
    if (slot >= 0 && size_t(slot) < kMaxDemuxSlots) {
        slot_audio_peak_dbfs_[size_t(slot)].store(peak, std::memory_order_relaxed);
    }
}

void MultiCamSelectorBackend::on_aux_video_frame(int slot_idx, const LV_VideoFrameView& frame) {
    if (!running_.load(std::memory_order_acquire) || slot_idx < 0 ||
        size_t(slot_idx) >= kMaxDemuxSlots || !frame.data || frame.width <= 0 || frame.height <= 0) {
        return;
    }
    const uint64_t now = detail::now_steady_us();
    if (auto* dec = aux_decoders_[size_t(slot_idx)].get()) {
        std::lock_guard<std::mutex> glk(dec->gate_mu);
        if (!dec->integrity.accept(frame.width, frame.height, frame.slices_ok, frame.slices_total, now)) {
            return;
        }
    }

    {
        std::lock_guard<std::mutex> slk(slots_mu_);
        if (size_t(slot_idx) < slots_.size()) {
            slots_[size_t(slot_idx)].width  = frame.width;
            slots_[size_t(slot_idx)].height = frame.height;
            slots_[size_t(slot_idx)].codec  = frame.codec;
        }
    }

    FrameMeta meta{};
    meta.width              = frame.width;
    meta.height             = frame.height;
    meta.src_stride         = frame.stride;
    meta.src_format         = (frame.pixel_format == LV_PIXEL_FORMAT_RGBA8888) ? LVM_PIXEL_RGBA8888
                                                                               : LVM_PIXEL_BGRA8888;
    meta.dst_format         = dst_format_;
    meta.protocol_frame_id  = frame.frame_id;
    meta.timestamp_us       = frame.timestamp_us;
    meta.slices_ok          = frame.slices_ok;
    meta.slices_total       = frame.slices_total;
    meta.codec              = frame.codec;
    meta.is_keyframe        = frame.is_keyframe;
    meta.quality            = frame.quality;
    meta.captured_steady_us = now;

    (void)slot_mailboxes_[size_t(slot_idx)].publish(frame.data, meta);
}

void MultiCamSelectorBackend::on_aux_audio_chunk(int slot_idx, const LV_AudioChunkView& audio) {
    if (slot_idx < 0 || size_t(slot_idx) >= kMaxDemuxSlots || !audio.data ||
        audio.num_frames <= 0 || audio.channels <= 0) {
        return;
    }
    const size_t total = size_t(audio.num_frames) * size_t(audio.channels);
    float peak = -120.0f;
    if (audio.audio_format == LV_AUDIO_FORMAT_F32) {
        peak = calc_peak_dbfs_f32(static_cast<const float*>(audio.data), total);
    } else {
        peak = calc_peak_dbfs_pcm16(static_cast<const int16_t*>(audio.data), total);
    }
    slot_audio_peak_dbfs_[size_t(slot_idx)].store(peak, std::memory_order_relaxed);
}

int MultiCamSelectorBackend::match_or_assign_slot_locked(uint32_t ip_be, uint16_t port,
                                                         uint16_t stream_id, uint64_t now_us,
                                                         bool& rebound_selected) {
    rebound_selected = false;

    // 1. Exact match: strictly key on (ip_be, stream_id) whenever stream_id != 0!
    if (stream_id != 0u) {
        for (size_t i = 0; i < slots_.size(); ++i) {
            if (slots_[i].bound && slots_[i].ip_be == ip_be && slots_[i].stream_id == stream_id) {
                if (slots_[i].port != port) {
                    slots_[i].port = port;
                    if (int(i) == selected_slot_.load(std::memory_order_acquire)) {
                        selected_dst_ip_.store(ip_be, std::memory_order_release);
                        selected_dst_port_.store(port, std::memory_order_release);
                    } else if (i < kMaxDemuxSlots) {
                        aux_dst_ips_[i].store(ip_be, std::memory_order_release);
                        aux_dst_ports_[i].store(port, std::memory_order_release);
                    }
                }
                return int(i);
            }
        }
    } else {
        for (size_t i = 0; i < slots_.size(); ++i) {
            if (slots_[i].bound && slots_[i].stream_id == 0u &&
                slots_[i].ip_be == ip_be && slots_[i].port == port) {
                return int(i);
            }
        }
    }

    const std::string ip_str = ipv4_be_to_string(ip_be);

    // 2. Pinned slot or legacy (stream_id == 0) same-IP sender that reconnected on a new ephemeral port (>120 ms silence).
    //    CRITICAL (ARCH-02B V2-03): When stream_id != 0, NEVER hijack or merge another slot from the same IP!
    for (size_t i = 0; i < slots_.size(); ++i) {
        auto& s = slots_[i];
        const bool silent_reconnect =
            (stream_id == 0u) && s.bound && s.stream_id == 0u && s.ip_be == ip_be &&
            now_us >= s.last_pkt_us && (now_us - s.last_pkt_us) > 120'000ull;
        const bool pinned_match = !s.bound && !s.pinned_ip.empty() && s.pinned_ip == ip_str;
        if (silent_reconnect || pinned_match) {
            s.bound = true;
            s.ip_be = ip_be;
            s.port = port;
            s.stream_id = stream_id;
            s.sender_ip = ip_str;
            if (s.source_name.empty()) {
                s.source_name = (stream_id != 0u) ? (ip_str + " #" + std::to_string(stream_id)) : ip_str;
            }
            s.has_frame_id = false;
            if (int(i) == selected_slot_.load(std::memory_order_acquire)) {
                selected_ep_key_.store(make_ep_key(ip_be, port, stream_id), std::memory_order_release);
                selected_dst_ip_.store(ip_be, std::memory_order_release);
                selected_dst_port_.store(port, std::memory_order_release);
                rebound_selected = true;
            }
            return int(i);
        }
    }

    // 3. Assign first free unpinned slot
    for (size_t i = 0; i < slots_.size(); ++i) {
        auto& s = slots_[i];
        if (!s.bound && s.pinned_ip.empty()) {
            s.bound = true;
            s.ip_be = ip_be;
            s.port = port;
            s.stream_id = stream_id;
            s.sender_ip = ip_str;
            if (s.source_name.empty()) {
                s.source_name = (stream_id != 0u) ? (ip_str + " #" + std::to_string(stream_id)) : ip_str;
            }
            s.br_t0_us = now_us;
            s.br_b0 = 0;
            s.fps_t0_us = now_us;
            s.fps_n = 0;
            s.has_frame_id = false;
            if (int(i) == selected_slot_.load(std::memory_order_acquire)) {
                selected_ep_key_.store(make_ep_key(ip_be, port, stream_id), std::memory_order_release);
                selected_dst_ip_.store(ip_be, std::memory_order_release);
                selected_dst_port_.store(port, std::memory_order_release);
                if (rx_loopback_port_.load(std::memory_order_acquire) == 0) {
                    rebound_selected = true;
                }
            }
            return int(i);
        }
    }
    return -1;
}

void MultiCamSelectorBackend::dispatch_loop() {
    const NativeSock rs = NativeSock(relay_sock_.load(std::memory_order_acquire));
    if (rs == kInvalidSock) return;

    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    SpscPacketSlot pkt{};
    while (!stop_demux_.load(std::memory_order_acquire)) {
        bool did_work = false;
        if (selected_spsc_) {
            for (int b = 0; b < 512 && selected_spsc_->pop(pkt); ++b) {
                did_work = true;
                if (pkt.dst_port != 0u) {
                    dst.sin_port = htons(pkt.dst_port);
                    ::sendto(rs, reinterpret_cast<const char*>(pkt.data),
#if defined(_WIN32)
                             int(pkt.len),
#else
                             size_t(pkt.len),
#endif
                             0, reinterpret_cast<const sockaddr*>(&dst), sizeof(dst));
                }
            }
        }
        for (size_t i = 0; i < kMaxDemuxSlots; ++i) {
            auto* ring = spsc_rings_[i].get();
            if (!ring) continue;
            for (int b = 0; b < 64 && ring->pop(pkt); ++b) {
                did_work = true;
                if (pkt.dst_port != 0u) {
                    dst.sin_port = htons(pkt.dst_port);
                    ::sendto(rs, reinterpret_cast<const char*>(pkt.data),
#if defined(_WIN32)
                             int(pkt.len),
#else
                             size_t(pkt.len),
#endif
                             0, reinterpret_cast<const sockaddr*>(&dst), sizeof(dst));
                }
            }
        }
        if (!did_work) {
            dispatch_has_work_.store(false, std::memory_order_release);
            std::unique_lock<std::mutex> lk(dispatch_wake_mu_);
            dispatch_wake_cv_.wait_for(lk, std::chrono::microseconds(500), [&]() {
                return stop_demux_.load(std::memory_order_acquire) ||
                       dispatch_has_work_.load(std::memory_order_acquire);
            });
        }
    }
}

void MultiCamSelectorBackend::demux_loop() {
    uint8_t buf[2048];
    const NativeSock ds = NativeSock(demux_sock_.load(std::memory_order_acquire));
    const NativeSock rs = NativeSock(relay_sock_.load(std::memory_order_acquire));
    if (ds == kInvalidSock || rs == kInvalidSock) return;

    while (!stop_demux_.load(std::memory_order_acquire)) {
        // Wait up to 2 ms for either external camera traffic OR internal receiver control traffic.
#if defined(_WIN32)
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(ds, &rfds);
        FD_SET(rs, &rfds);
        timeval tv{0, 2000};
        ::select(0, &rfds, nullptr, nullptr, &tv);
#else
        pollfd pfds[2]{};
        pfds[0].fd = ds;
        pfds[0].events = POLLIN;
        pfds[1].fd = rs;
        pfds[1].events = POLLIN;
        ::poll(pfds, 2, 2);
#endif

        const uint64_t now = detail::now_steady_us();
        const uint16_t rx_port = rx_loopback_port_.load(std::memory_order_acquire);
        const uint64_t sel_key_snap = selected_ep_key_.load(std::memory_order_acquire);
        const bool mv_active = multiview_enabled_.load(std::memory_order_acquire);

        struct AuxRoute {
            size_t   slot_idx;
            uint64_t ep_key;
            uint16_t port;
            uint32_t dst_ip;
            uint16_t dst_port;
        };
        AuxRoute aux_routes[kMaxConcurrentStreams]{};
        int aux_route_cnt = 0;
        if (mv_active) {
            for (size_t si = 0; si < kMaxDemuxSlots && aux_route_cnt < int(kMaxConcurrentStreams); ++si) {
                const uint16_t ap = aux_loopback_ports_[si].load(std::memory_order_acquire);
                const uint64_t ak = aux_ep_keys_[si].load(std::memory_order_acquire);
                if (ap != 0 && ak != 0 && ak != sel_key_snap) {
                    aux_routes[aux_route_cnt++] = AuxRoute{
                        si, ak, ap,
                        aux_dst_ips_[si].load(std::memory_order_acquire),
                        aux_dst_ports_[si].load(std::memory_order_acquire)};
                }
            }
        }

        // Batch per-source stats locally during the hot receive burst so we touch slots_mu_ ONCE
        // per burst instead of 2,000+ times per 4K frame!
        struct BatchAccum {
            uint32_t ip_be = 0;
            uint16_t port = 0;
            uint16_t stream_id = 0;
            uint64_t bytes = 0;
            uint32_t new_frames = 0;
            uint32_t last_fid = 0;
            bool has_fid = false;
            int32_t codec = -1;
            int32_t width = 0;
            int32_t height = 0;
        };
        BatchAccum accum[kMaxDemuxSlots]{};
        int accum_cnt = 0;
        bool pushed_any_spsc = false;

        // 1. Drain up to 1024 incoming datagrams from external LanVid senders
        for (int iter = 0; iter < 1024; ++iter) {
            sockaddr_in src{};
#if defined(_WIN32)
            int srclen = sizeof(src);
            const int n = ::recvfrom(ds, reinterpret_cast<char*>(buf), sizeof(buf), 0,
                                     reinterpret_cast<sockaddr*>(&src), &srclen);
#else
            socklen_t srclen = sizeof(src);
            const ssize_t n = ::recvfrom(ds, buf, sizeof(buf), 0,
                                         reinterpret_cast<sockaddr*>(&src), &srclen);
#endif
            if (n <= 0) break;

            // Validate LVSP v1 header ('L','V', version 1)
            if (n < 28 || buf[0] != 0x4Cu || buf[1] != 0x56u || ((buf[2] >> 4) & 0x0Fu) != 1u) {
                continue;
            }
            const uint8_t pkt_type = uint8_t(buf[2] & 0x0Fu);
            const uint8_t flags = buf[3];
            const uint32_t src_ip_be = src.sin_addr.s_addr;
            const uint16_t src_port = ntohs(src.sin_port);
            const uint16_t sid = extract_lvsp_stream_id(buf, size_t(n));
            const uint64_t key = make_ep_key(src_ip_be, src_port, sid);

            // Wait-free SPSC push: zero mutexes and zero sendto syscalls in demux_loop!
            if (rx_port != 0 && key == sel_key_snap && selected_spsc_) {
                if (selected_spsc_->push(buf, uint16_t(n), rx_port)) {
                    pushed_any_spsc = true;
                } else {
                    lv_diag_counter_inc(LV_DIAG_CTR_UDP_DROPS);
                }
            } else if (aux_route_cnt > 0) {
                for (int r = 0; r < aux_route_cnt; ++r) {
                    if (aux_routes[r].ep_key == key) {
                        auto* ring = spsc_rings_[aux_routes[r].slot_idx].get();
                        if (ring) {
                            if (ring->push(buf, uint16_t(n), aux_routes[r].port)) {
                                pushed_any_spsc = true;
                            } else {
                                lv_diag_counter_inc(LV_DIAG_CTR_UDP_DROPS);
                            }
                        }
                        break;
                    }
                }
            }

            if (pkt_type == 0x1u || pkt_type == 0x3u) {
                int ai = -1;
                for (int k = 0; k < accum_cnt; ++k) {
                    const bool match = (sid != 0u)
                                           ? (accum[k].ip_be == src_ip_be && accum[k].stream_id == sid)
                                           : (accum[k].ip_be == src_ip_be && accum[k].stream_id == 0u &&
                                              accum[k].port == src_port);
                    if (match) {
                        ai = k;
                        break;
                    }
                }
                if (ai < 0 && accum_cnt < int(kMaxDemuxSlots)) {
                    ai = accum_cnt++;
                    accum[ai].ip_be = src_ip_be;
                    accum[ai].port = src_port;
                    accum[ai].stream_id = sid;
                }
                if (ai >= 0) {
                    auto& a = accum[ai];
                    a.port = src_port;
                    a.bytes += uint64_t(n);
                    if (pkt_type == 0x1u) {
                        const uint8_t codec_raw = uint8_t((flags & 0xC0u) >> 6);
                        if (codec_raw <= 2u) a.codec = int32_t(codec_raw);
                        const uint32_t fid = rd_le32(buf + 4);
                        if (!a.has_fid || fid != a.last_fid) {
                            a.has_fid = true;
                            a.last_fid = fid;
                            ++a.new_frames;
                        }
                        if (codec_raw == 0u && !(flags & 0x08u) && rd_le16(buf + 12) == 0 &&
                            rd_le16(buf + 16) == 0 && n >= 28 + 16) {
                            const uint16_t sw = rd_le16(buf + 28 + 0);
                            const uint16_t sh = rd_le16(buf + 28 + 2);
                            if (sw >= 16 && sw <= 16384 && sh >= 16 && sh <= 16384) {
                                a.width = int32_t(sw);
                                a.height = int32_t(sh);
                            }
                        }
                    }
                }
            }
        }

        if (pushed_any_spsc) {
            if (!dispatch_has_work_.exchange(true, std::memory_order_acq_rel)) {
                dispatch_wake_cv_.notify_one();
            }
        }

        // Apply accumulated source stats under a single slots_mu_ acquisition
        if (accum_cnt > 0) {
            bool any_rebound = false;
            {
                std::lock_guard<std::mutex> slk(slots_mu_);
                for (int k = 0; k < accum_cnt; ++k) {
                    const auto& a = accum[k];
                    bool rebound_sel = false;
                    const int si = match_or_assign_slot_locked(a.ip_be, a.port, a.stream_id, now, rebound_sel);
                    if (rebound_sel) any_rebound = true;
                    if (si < 0) continue;
                    auto& s = slots_[size_t(si)];
                    s.last_pkt_us = now;
                    s.bytes_total += a.bytes;
                    if (now >= s.br_t0_us + 500'000ull) {
                        const double dt_s = double(now - s.br_t0_us) / 1e6;
                        if (dt_s > 0.05) {
                            s.bitrate_mbps =
                                double(s.bytes_total - std::min(s.bytes_total, s.br_b0)) * 8.0 /
                                (dt_s * 1e6);
                        }
                        s.br_t0_us = now;
                        s.br_b0 = s.bytes_total;
                    }
                    if (a.codec >= 0) s.codec = a.codec;
                    if (a.width > 0 && a.height > 0) {
                        s.width = a.width;
                        s.height = a.height;
                    }
                    if (a.has_fid) {
                        uint32_t inc = a.new_frames;
                        if (s.has_frame_id && a.last_fid == s.last_frame_id && inc > 0) --inc;
                        s.has_frame_id = true;
                        s.last_frame_id = a.last_fid;
                        s.frame_count += inc;
                        s.fps_n += inc;
                        if (s.fps_t0_us == 0) s.fps_t0_us = now;
                        else if (now >= s.fps_t0_us + 1'000'000ull) {
                            s.fps = double(s.fps_n) * 1e6 / double(now - s.fps_t0_us);
                            s.fps_t0_us = now;
                            s.fps_n = 0;
                        }
                    }
                }
            }
            if (any_rebound) {
                pending_rx_reset_.store(true, std::memory_order_release);
            }
        }

        // 2. Drain outgoing control packets (PING, AIMD Feedback, PLI) from internal LvReceiverHandles
        //    and forward them straight back out of demux_sock_ (:5006) to the matching remote sender!
        const uint32_t sel_ip = selected_dst_ip_.load(std::memory_order_acquire);
        const uint16_t sel_port = selected_dst_port_.load(std::memory_order_acquire);
        for (int iter = 0; iter < 64; ++iter) {
            sockaddr_in from{};
#if defined(_WIN32)
            int flen = sizeof(from);
            const int n = ::recvfrom(rs, reinterpret_cast<char*>(buf), sizeof(buf), 0,
                                     reinterpret_cast<sockaddr*>(&from), &flen);
#else
            socklen_t flen = sizeof(from);
            const ssize_t n = ::recvfrom(rs, buf, sizeof(buf), 0,
                                         reinterpret_cast<sockaddr*>(&from), &flen);
#endif
            if (n <= 0) break;
            const uint16_t from_port = ntohs(from.sin_port);
            uint32_t dst_ip = 0;
            uint16_t dst_port = 0;
            if (rx_port != 0 && from_port == rx_port) {
                dst_ip = sel_ip;
                dst_port = sel_port;
            } else {
                for (int r = 0; r < aux_route_cnt; ++r) {
                    if (aux_routes[r].port == from_port) {
                        dst_ip = aux_routes[r].dst_ip;
                        dst_port = aux_routes[r].dst_port;
                        break;
                    }
                }
                if (dst_ip == 0 && aux_route_cnt == 0) {
                    dst_ip = sel_ip;
                    dst_port = sel_port;
                }
            }
            if (dst_ip != 0 && dst_port != 0) {
                sockaddr_in target{};
                target.sin_family = AF_INET;
                target.sin_addr.s_addr = dst_ip;
                target.sin_port = htons(dst_port);
                ::sendto(ds, reinterpret_cast<const char*>(buf),
#if defined(_WIN32)
                         int(n),
#else
                         size_t(n),
#endif
                         0, reinterpret_cast<const sockaddr*>(&target), sizeof(target));
            }
        }
    }
}

void MultiCamSelectorBackend::send_pli_to_endpoint(uint32_t ip_be, uint16_t port) {
    const NativeSock ds = NativeSock(demux_sock_.load(std::memory_order_acquire));
    if (ds == kInvalidSock || ip_be == 0 || port == 0) return;

    // Build a valid 44-byte LVSP v1 Feedback packet with request_idr=true (bit 15 of loss_permille)
    uint8_t pkt[28 + 16]{};
    pkt[0] = 0x4Cu;  // 'L'
    pkt[1] = 0x56u;  // 'V'
    pkt[2] = uint8_t((1u << 4) | 0x4u);  // v1 | PacketType::kFeedback
    pkt[3] = 0x01u;  // kFlagHasCrc
    wr_le32(pkt + 8, uint32_t(detail::now_steady_us() & 0xFFFFFFFFull));
    wr_le16(pkt + 20, 16u);  // payload_size = kFeedbackSize
    // FeedbackPayload: request_idr bit (0x8000) at payload offset +4
    wr_le16(pkt + 28 + 4, 0x8000u);
    uint32_t crc = crc32c_update(0, pkt, 24);
    crc = crc32c_update(crc, pkt + 28, 16);
    wr_le32(pkt + 24, crc);

    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_addr.s_addr = ip_be;
    dst.sin_port = htons(port);
    ::sendto(ds, reinterpret_cast<const char*>(pkt), sizeof(pkt), 0,
             reinterpret_cast<const sockaddr*>(&dst), sizeof(dst));
}

void MultiCamSelectorBackend::send_playout_config_sync_locked() {
    // Caller holds rx_mu_.
    if (!tally_) return;
    const int sel = selected_slot_.load(std::memory_order_acquire);
    if (sel < 0) return;

    uint32_t cam_id = 0;
    std::string label;
    {
        std::lock_guard<std::mutex> slk(slots_mu_);
        if (size_t(sel) < slots_.size()) {
            cam_id = slots_[size_t(sel)].camera_id;
            label = slots_[size_t(sel)].label;
        }
    }
    if (cam_id == 0) return;

    LV_VideoConfigSync sync{};
    sync.config_revision = ++config_sync_rev_;
    sync.origin_id = 0x4C564D31u;  // "LVM1"
    sync.camera_id = cam_id;
    sync.assigned_cam_number = uint8_t(sel + 1);
    sync.video_delay_ms = uint16_t(std::clamp<uint32_t>(playout_delay_ms_, 5u, 250u));
    sync.fixed_delay_mode = playout_fixed_ ? 1 : 0;
    sync.flags = 0x08u;  // kVideoConfigFlagSyncAck
    detail::copy_cstr(sync.assigned_cam_tag, label);
    lv_tally_intercom_send_video_config_sync(tally_, &sync);
}

void MultiCamSelectorBackend::update_tally_locked(int new_slot, int old_slot) {
    // Caller holds rx_mu_.
    if (!enable_tally_indicator_ || !tally_) return;
    uint32_t old_cam = 0, new_cam = 0;
    std::string old_lbl, new_lbl;
    {
        std::lock_guard<std::mutex> slk(slots_mu_);
        if (old_slot >= 0 && old_slot != new_slot && size_t(old_slot) < slots_.size()) {
            old_cam = slots_[size_t(old_slot)].camera_id;
            old_lbl = slots_[size_t(old_slot)].label;
        }
        if (new_slot >= 0 && size_t(new_slot) < slots_.size()) {
            new_cam = slots_[size_t(new_slot)].camera_id;
            new_lbl = slots_[size_t(new_slot)].label;
        }
    }
    if (old_cam != 0) lv_tally_intercom_set_camera_tally(tally_, old_cam, 0, old_lbl.c_str(), 0);
    if (new_cam != 0) lv_tally_intercom_set_camera_tally(tally_, new_cam, 1, new_lbl.c_str(), 0);
}

void MultiCamSelectorBackend::stop_aux_decoder_locked(size_t slot_idx) {
    // Caller holds rx_mu_.
    if (slot_idx >= kMaxDemuxSlots) return;
    aux_loopback_ports_[slot_idx].store(0, std::memory_order_release);
    aux_ep_keys_[slot_idx].store(0, std::memory_order_release);
    aux_dst_ips_[slot_idx].store(0, std::memory_order_release);
    aux_dst_ports_[slot_idx].store(0, std::memory_order_release);
    auto& dec = aux_decoders_[slot_idx];
    if (dec) {
        if (dec->rx) {
            lv_receiver_set_video_callback(dec->rx, nullptr, nullptr);
            lv_receiver_set_audio_callback(dec->rx, nullptr, nullptr);
            lv_receiver_stop(dec->rx);
            lv_receiver_destroy(dec->rx);
            dec->rx = nullptr;
        }
        dec.reset();
    }
}

void MultiCamSelectorBackend::stop_all_aux_decoders_locked() {
    for (size_t i = 0; i < kMaxDemuxSlots; ++i) {
        stop_aux_decoder_locked(i);
    }
}

void MultiCamSelectorBackend::sync_aux_decoders(uint64_t now_us) {
    if (!multiview_enabled_.load(std::memory_order_acquire)) {
        std::lock_guard<std::mutex> rlk(rx_mu_);
        stop_all_aux_decoders_locked();
        return;
    }

    const int sel = selected_slot_.load(std::memory_order_acquire);
    struct Cand {
        size_t   slot_idx = 0;
        uint32_t ip_be    = 0;
        uint16_t port     = 0;
        uint64_t ep_key   = 0;
        bool     live     = false;
    };
    std::array<Cand, kMaxDemuxSlots> cands{};
    size_t slot_count = 0;
    {
        std::lock_guard<std::mutex> slk(slots_mu_);
        slot_count = std::min(slots_.size(), kMaxDemuxSlots);
        for (size_t i = 0; i < slot_count; ++i) {
            const auto& s = slots_[i];
            cands[i].slot_idx = i;
            if (!s.bound || s.ip_be == 0 || s.port == 0) continue;
            const bool has_video = (s.frame_count > 0 || s.width > 0);
            const bool recent = (s.last_pkt_us > 0 && now_us >= s.last_pkt_us &&
                                 (now_us - s.last_pkt_us) < 3'000'000ull);
            if (has_video && recent) {
                cands[i].ip_be  = s.ip_be;
                cands[i].port   = s.port;
                cands[i].ep_key = make_ep_key(s.ip_be, s.port, s.stream_id);
                cands[i].live   = true;
            }
        }
    }

    std::vector<std::pair<uint32_t, uint16_t>> pli_targets;
    {
        std::lock_guard<std::mutex> rlk(rx_mu_);
        // 1. Stop aux decoders for selected_slot_ or dead/rebound endpoints
        size_t active_streams = (sel >= 0 && rx_ != nullptr) ? 1u : 0u;
        for (size_t i = 0; i < kMaxDemuxSlots; ++i) {
            if (!aux_decoders_[i]) continue;
            if (int(i) == sel || i >= slot_count || !cands[i].live ||
                aux_decoders_[i]->ep_key != cands[i].ep_key) {
                stop_aux_decoder_locked(i);
                slot_mailboxes_[i].clear();
            } else {
                ++active_streams;
            }
        }

        // 2. Start aux decoders for newly active non-selected slots up to kMaxConcurrentStreams (9)
        for (size_t i = 0; i < slot_count && active_streams < kMaxConcurrentStreams; ++i) {
            if (int(i) == sel || !cands[i].live || aux_decoders_[i]) continue;

            auto dec          = std::make_unique<AuxDecoderSlot>();
            dec->ep_key       = cands[i].ep_key;
            dec->cb_ctx.self  = this;
            dec->cb_ctx.slot  = int(i);
            dec->rx           = lv_receiver_create();
            if (!dec->rx) continue;

            lv_receiver_set_volume(dec->rx, 0.0f);
            lv_receiver_set_video_callback(dec->rx, &MultiCamSelectorBackend::aux_video_cb_trampoline,
                                           &dec->cb_ctx);
            lv_receiver_set_audio_callback(dec->rx, &MultiCamSelectorBackend::aux_audio_cb_trampoline,
                                           &dec->cb_ctx);

            LV_ReceiverConfig acfg = rx_cfg_;
            acfg.bind_port      = 0;
            acfg.decode_threads = compute_decode_threads(false, true);  // Strictly 1 thread per aux preview slot
            if (lv_sdk_receiver_start(dec->rx, &acfg) != LV_OK) {
                lv_receiver_set_video_callback(dec->rx, nullptr, nullptr);
                lv_receiver_set_audio_callback(dec->rx, nullptr, nullptr);
                lv_receiver_destroy(dec->rx);
                continue;
            }

            dec->loopback_port = lv_receiver_get_local_port(dec->rx);
            if (dec->loopback_port == 0) {
                lv_receiver_set_video_callback(dec->rx, nullptr, nullptr);
                lv_receiver_set_audio_callback(dec->rx, nullptr, nullptr);
                lv_receiver_stop(dec->rx);
                lv_receiver_destroy(dec->rx);
                continue;
            }

            aux_dst_ips_[i].store(cands[i].ip_be, std::memory_order_release);
            aux_dst_ports_[i].store(cands[i].port, std::memory_order_release);
            aux_ep_keys_[i].store(dec->ep_key, std::memory_order_release);
            aux_loopback_ports_[i].store(dec->loopback_port, std::memory_order_release);
            aux_decoders_[i] = std::move(dec);
            ++active_streams;
            pli_targets.emplace_back(cands[i].ip_be, cands[i].port);
        }
    }

    for (const auto& ep : pli_targets) {
        send_pli_to_endpoint(ep.first, ep.second);
    }
}

void MultiCamSelectorBackend::set_multiview_enabled(bool enabled) {
    const bool prev = multiview_enabled_.exchange(enabled, std::memory_order_acq_rel);
    if (!enabled && prev) {
        std::lock_guard<std::mutex> rlk(rx_mu_);
        stop_all_aux_decoders_locked();
    } else if (enabled && running_.load(std::memory_order_acquire)) {
        sync_aux_decoders(detail::now_steady_us());
    }
}

int MultiCamSelectorBackend::acquire_source_frame(const std::string& source_id, uint64_t min_seq,
                                                  LvmFrameView& out_view, LvmFrameLease& out_lease) {
    const int idx = parse_slot_index(source_id);
    if (idx < 0 || size_t(idx) >= kMaxDemuxSlots) return 0;
    return slot_mailboxes_[size_t(idx)].acquire(min_seq, out_view, out_lease);
}

void MultiCamSelectorBackend::release_source_frame(const std::string& source_id, LvmFrameLease lease) {
    const int idx = parse_slot_index(source_id);
    if (idx < 0 || size_t(idx) >= kMaxDemuxSlots) return;
    slot_mailboxes_[size_t(idx)].release(lease);
}

void MultiCamSelectorBackend::service(uint64_t now_us) {
    if (!running_.load(std::memory_order_acquire)) return;

    sync_aux_decoders(now_us);

    // 0. Apply ChronoSync group playout horizon from LanVid_ChronoSync_v1 SHM
    if (chronosync_open_ && chronosync_.view) {
        LvChronoSyncShm snap{};
        if (lv_chronosync_read_snapshot(chronosync_.view, &snap)) {
            const uint64_t now_ns = now_us * 1000ull;
            const bool genlock = (snap.sync_mode == uint32_t(LV_CHRONOSYNC_MODE_GENLOCK));
            const uint64_t horizon_ns = lv_chronosync_effective_horizon_ns(&snap, now_ns);
            playout_.set_chronosync_horizon(horizon_ns, genlock, 0);
        }
    }

    // 1. Poll TallyIntercom
    {
        std::lock_guard<std::mutex> rlk(rx_mu_);
        if (tally_) lv_tally_intercom_poll(tally_);
    }

    // 2. Seamless same-IP resolution-switch migration (legacy stream_id == 0 ONLY!):
    //    ARCH-02B V2-03: NEVER merge or hijack another slot from the same IP when stream_id != 0!
    bool migrated = false;
    uint32_t migrated_ip = 0;
    uint16_t migrated_port = 0;
    {
        const int sel = selected_slot_.load(std::memory_order_acquire);
        if (sel >= 0) {
            std::lock_guard<std::mutex> slk(slots_mu_);
            if (size_t(sel) < slots_.size() && slots_[size_t(sel)].bound &&
                slots_[size_t(sel)].stream_id == 0u) {
                auto& cur = slots_[size_t(sel)];
                const bool cur_silent =
                    (cur.last_pkt_us > 0 && now_us >= cur.last_pkt_us && (now_us - cur.last_pkt_us) > 300'000ull);
                if (cur_silent) {
                    for (size_t j = 0; j < slots_.size(); ++j) {
                        if (int(j) == sel || !slots_[j].bound || slots_[j].stream_id != 0u) continue;
                        auto& cand = slots_[j];
                        const bool cand_live =
                            (cand.last_pkt_us > 0 && now_us >= cand.last_pkt_us &&
                             (now_us - cand.last_pkt_us) < 200'000ull);
                        if (cand_live && cand.ip_be == cur.ip_be) {
                            // Merge new ephemeral port back into the selected slot and release duplicate!
                            cur.port = cand.port;
                            cur.last_pkt_us = cand.last_pkt_us;
                            cur.codec = cand.codec;
                            cur.width = cand.width;
                            cur.height = cand.height;
                            cur.has_frame_id = false;
                            cand.bound = false;
                            cand.ip_be = 0;
                            cand.port = 0;
                            cand.stream_id = 0;
                            cand.last_pkt_us = 0;
                            cand.frame_count = 0;
                            migrated = true;
                            migrated_ip = cur.ip_be;
                            migrated_port = cur.port;
                            selected_ep_key_.store(make_ep_key(cur.ip_be, cur.port, cur.stream_id),
                                                   std::memory_order_release);
                            selected_dst_ip_.store(cur.ip_be, std::memory_order_release);
                            selected_dst_port_.store(cur.port, std::memory_order_release);
                            break;
                        }
                    }
                }
            }
        }
    }

    if (migrated || pending_rx_reset_.exchange(false, std::memory_order_acq_rel)) {
        playout_.reset();
        {
            std::lock_guard<std::mutex> rlk(rx_mu_);
            restart_internal_receiver_locked();
        }
        if (migrated) send_pli_to_endpoint(migrated_ip, migrated_port);
        return;
    }

    // 3. Sender-restart frame_id epoch reset recovery (same logic as DirectReceiverBackend)
    const uint64_t last_dec = last_decoded_frame_us_.load(std::memory_order_acquire);
    if (last_dec == 0 || now_us < last_dec || (now_us - last_dec) < 250'000ull) {
        tracking_silence_ = false;
        return;
    }

    std::lock_guard<std::mutex> rlk(rx_mu_);
    if (!rx_) return;
    LV_StreamStats st{};
    lv_receiver_get_stream_stats(rx_, &st);
    if (!tracking_silence_) {
        tracking_silence_ = true;
        silence_late_baseline_ = st.late_packets;
        return;
    }
    if (st.late_packets > silence_late_baseline_ &&
        (last_epoch_reset_us_ == 0 || now_us >= last_epoch_reset_us_ + 500'000ull)) {
        last_epoch_reset_us_ = now_us;
        tracking_silence_ = false;
        silence_late_baseline_ = 0;
        playout_.reset();
        restart_internal_receiver_locked();
    }
}

std::vector<LvmSourceInfo> MultiCamSelectorBackend::query_sources() {
    std::vector<LvmSourceInfo> out;
    if (!running_.load(std::memory_order_acquire)) return out;

    const uint64_t now = detail::now_steady_us();
    const int sel = selected_slot_.load(std::memory_order_acquire);
    const uint16_t vport = bound_video_port_.load(std::memory_order_acquire);

    LV_StreamStats sel_st{};
    bool has_sel_st = false;
    if (sel >= 0) {
        std::lock_guard<std::mutex> rlk(rx_mu_);
        if (rx_) {
            lv_receiver_get_stream_stats(rx_, &sel_st);
            has_sel_st = true;
        }
    }

    std::lock_guard<std::mutex> slk(slots_mu_);
    for (size_t i = 0; i < slots_.size(); ++i) {
        const auto& s = slots_[i];
        if (!s.bound) continue;

        const bool recent_pkt = (s.last_pkt_us > 0 && now >= s.last_pkt_us && (now - s.last_pkt_us) < 1'500'000ull);
        const bool online_pkt = (s.last_pkt_us > 0 && now >= s.last_pkt_us && (now - s.last_pkt_us) < 8'000'000ull);
        const bool is_sel = (int(i) == sel);

        LvmSourceInfo info{};
        detail::copy_cstr(info.source_id, "slot:" + std::to_string(i));
        detail::copy_cstr(info.label, s.label.empty() ? ("CAM " + std::to_string(i + 1)) : s.label);
        detail::copy_cstr(info.source_name, s.source_name.empty() ? s.sender_ip : s.source_name);
        detail::copy_cstr(info.sender_ip, s.sender_ip);
        info.sender_port = s.port;
        info.listen_port = vport;
        info.slot_index = int32_t(i);
        info.camera_id = s.camera_id;
        info.online = (online_pkt || is_sel) ? 1 : 0;
        info.streaming = recent_pkt ? 1 : 0;
        info.is_selected = is_sel ? 1 : 0;
        info.width = (is_sel && has_sel_st && sel_st.width > 0) ? sel_st.width : s.width;
        info.height = (is_sel && has_sel_st && sel_st.height > 0) ? sel_st.height : s.height;
        info.fps = recent_pkt ? ((is_sel && has_sel_st && sel_st.fps > 0.1) ? sel_st.fps : s.fps) : 0.0;
        const int32_t eff_codec = (is_sel && has_sel_st && sel_st.frames_total > 0) ? sel_st.active_codec : s.codec;
        detail::copy_cstr(info.codec, codec_to_name(eff_codec));
        info.bitrate_mbps = recent_pkt
                                ? ((is_sel && has_sel_st && sel_st.bitrate_mbps > 0.05) ? sel_st.bitrate_mbps
                                                                                        : s.bitrate_mbps)
                                : 0.0;
        info.latency_ms = (is_sel && has_sel_st) ? sel_st.latency_p50_ms : 0.0;
        info.battery_pct = -1;
        info.temp_c = -100;
        info.audio_peak_dbfs = is_sel ? audio_peak_dbfs_.load(std::memory_order_relaxed)
                                      : (i < kMaxDemuxSlots
                                             ? slot_audio_peak_dbfs_[i].load(std::memory_order_relaxed)
                                             : -120.0f);
        info.tally = s.tally;
        info.frames = (is_sel && has_sel_st && sel_st.frames_total > 0) ? sel_st.frames_total : s.frame_count;
        out.push_back(info);
    }
    return out;
}

LvmErrorCode MultiCamSelectorBackend::select_source(const std::string& source_id) {
    if (!running_.load(std::memory_order_acquire)) return LVM_ERR_NOT_RUNNING;
    const int idx = parse_slot_index(source_id);
    if (idx < 0) return LVM_ERR_INVALID_ARG;

    uint32_t ip_be = 0;
    uint16_t port = 0;
    uint16_t sid = 0;
    uint32_t cam_id = 0;
    {
        std::lock_guard<std::mutex> slk(slots_mu_);
        if (size_t(idx) >= slots_.size()) return LVM_ERR_NOT_FOUND;
        ip_be = slots_[size_t(idx)].ip_be;
        port = slots_[size_t(idx)].port;
        sid = slots_[size_t(idx)].stream_id;
        cam_id = slots_[size_t(idx)].camera_id;
    }

    const int prev = selected_slot_.exchange(idx, std::memory_order_acq_rel);
    selected_gen_.fetch_add(1, std::memory_order_acq_rel);
    selected_ep_key_.store((ip_be && (port || sid)) ? make_ep_key(ip_be, port, sid) : 0ull,
                           std::memory_order_release);
    selected_dst_ip_.store(ip_be, std::memory_order_release);
    selected_dst_port_.store(port, std::memory_order_release);

    // Flush queued playout frames and restart internal LvReceiverHandle cleanly so zero packets or
    // frames from the old source bleed across the switch!
    playout_.reset();
    {
        std::lock_guard<std::mutex> rlk(rx_mu_);
        if (size_t(idx) < kMaxDemuxSlots) stop_aux_decoder_locked(size_t(idx));
        restart_internal_receiver_locked();
        update_tally_locked(idx, prev);
        send_playout_config_sync_locked();
        if (tally_ && cam_id != 0) {
            lv_tally_intercom_request_keyframe(tally_, cam_id);
        }
    }

    if (ip_be && port) {
        send_pli_to_endpoint(ip_be, port);
    }
    return LVM_OK;
}

LvmErrorCode MultiCamSelectorBackend::pin_sender_ip(const std::string& sender_ip) {
    if (!running_.load(std::memory_order_acquire)) return LVM_ERR_NOT_RUNNING;
    std::lock_guard<std::mutex> slk(slots_mu_);
    int target = selected_slot_.load(std::memory_order_acquire);
    if (target < 0 || size_t(target) >= slots_.size()) target = 0;
    slots_[size_t(target)].pinned_ip = sender_ip;
    if (!sender_ip.empty() && slots_[size_t(target)].bound &&
        slots_[size_t(target)].sender_ip != sender_ip) {
        slots_[size_t(target)].bound = false;
        slots_[size_t(target)].ip_be = 0;
        slots_[size_t(target)].port = 0;
        if (target == selected_slot_.load(std::memory_order_acquire)) {
            selected_ep_key_.store(0, std::memory_order_release);
        }
    }
    return LVM_OK;
}

void MultiCamSelectorBackend::clear_selection() {
    const int prev = selected_slot_.exchange(-1, std::memory_order_acq_rel);
    selected_ep_key_.store(0, std::memory_order_release);
    playout_.reset();
    std::lock_guard<std::mutex> rlk(rx_mu_);
    update_tally_locked(-1, prev);
    if (rx_) {
        lv_receiver_set_video_callback(rx_, nullptr, nullptr);
        lv_receiver_set_audio_callback(rx_, nullptr, nullptr);
        lv_receiver_stop(rx_);
        lv_receiver_destroy(rx_);
        rx_ = nullptr;
    }
    rx_loopback_port_.store(0, std::memory_order_release);
}

LvmErrorCode MultiCamSelectorBackend::request_keyframe() {
    if (!running_.load(std::memory_order_acquire)) return LVM_ERR_NOT_RUNNING;
    const int slot = selected_slot_.load(std::memory_order_acquire);
    if (slot < 0) return LVM_OK;

    uint32_t ip_be = 0;
    uint16_t port = 0;
    uint32_t cam_id = 0;
    {
        std::lock_guard<std::mutex> slk(slots_mu_);
        if (size_t(slot) < slots_.size()) {
            ip_be = slots_[size_t(slot)].ip_be;
            port = slots_[size_t(slot)].port;
            cam_id = slots_[size_t(slot)].camera_id;
        }
    }
    if (ip_be && port) send_pli_to_endpoint(ip_be, port);
    {
        std::lock_guard<std::mutex> rlk(rx_mu_);
        if (tally_ && cam_id != 0) lv_tally_intercom_request_keyframe(tally_, cam_id);
    }
    return LVM_OK;
}

LvmErrorCode MultiCamSelectorBackend::set_playout_delay(uint32_t delay_ms, bool fixed_mode) {
    if (!running_.load(std::memory_order_acquire)) return LVM_ERR_NOT_RUNNING;
    const uint32_t clamped = std::clamp(delay_ms, FramePlayoutQueue::kMinDelayMs,
                                        FramePlayoutQueue::kMaxDelayMs);
    playout_.set_delay(clamped, fixed_mode);

    std::lock_guard<std::mutex> rlk(rx_mu_);
    playout_delay_ms_ = clamped;
    playout_fixed_ = fixed_mode;
    rx_cfg_.frame_timeout_ms = std::clamp(std::max(120.0, double(clamped)), 120.0, 250.0);
#if defined(LV_SDK_VERSION_MAJOR) && (LV_SDK_VERSION_MAJOR >= 3)
    if (rx_) {
        const double audio_ms = std::clamp(fixed_mode ? double(clamped) : base_audio_target_ms_,
                                           5.0, 250.0);
        lv_receiver_set_audio_target_ms(rx_, audio_ms);
    }
#endif
    send_playout_config_sync_locked();
    return LVM_OK;
}

LvmErrorCode MultiCamSelectorBackend::set_concealment_mode(LvmConcealmentMode mode) {
    if (!running_.load(std::memory_order_acquire)) return LVM_ERR_NOT_RUNNING;
    std::lock_guard<std::mutex> rlk(rx_mu_);
    rx_cfg_.conceal_mode = (mode == LVM_CONCEAL_GRAY) ? LV_CONCEALMENT_GRAY : LV_CONCEALMENT_PREV_FRAME;
    if (rx_) {
        lv_receiver_set_concealment(rx_, rx_cfg_.conceal_mode);
    }
    return LVM_OK;
}

LvmErrorCode MultiCamSelectorBackend::set_audio_target_ms(double target_ms) {
    if (!running_.load(std::memory_order_acquire)) return LVM_ERR_NOT_RUNNING;
    std::lock_guard<std::mutex> rlk(rx_mu_);
    base_audio_target_ms_ = std::clamp(target_ms, 5.0, 250.0);
#if defined(LV_SDK_VERSION_MAJOR) && (LV_SDK_VERSION_MAJOR >= 3)
    if (rx_) {
        const int rc = lv_receiver_set_audio_target_ms(rx_, base_audio_target_ms_);
        return (rc == LV_OK) ? LVM_OK : LVM_ERR_INVALID_ARG;
    }
#endif
    return LVM_OK;
}

void MultiCamSelectorBackend::set_audio_volume(float volume) {
    std::lock_guard<std::mutex> rlk(rx_mu_);
    audio_volume_ = std::clamp(volume, 0.0f, 1.5f);
    if (rx_) lv_receiver_set_volume(rx_, audio_volume_);
}

LvmErrorCode MultiCamSelectorBackend::set_pipeline_profile(uint8_t profile) {
    const uint8_t p = (profile != 0u) ? 1u : 0u;
    pipeline_profile_.store(p, std::memory_order_relaxed);
    std::lock_guard<std::mutex> rlk(rx_mu_);
    if (rx_) {
        lv_receiver_set_pipeline_profile(rx_, p);
    }
    return LVM_OK;
}

LvmErrorCode MultiCamSelectorBackend::set_source_tally(const std::string& source_id,
                                                       uint8_t tally_state,
                                                       uint32_t lease_epoch,
                                                       uint8_t flags) {
    if (!running_.load(std::memory_order_acquire)) return LVM_ERR_NOT_RUNNING;
    int idx = -1;
    if (source_id.rfind("slot:", 0) == 0) {
        idx = std::atoi(source_id.c_str() + 5);
    }
    if (idx < 0 || size_t(idx) >= kMaxDemuxSlots) return LVM_ERR_INVALID_ARG;

    uint32_t ip_be = 0;
    uint16_t port = 0;
    uint16_t sid = 0;
    uint32_t cam_id = 0;
    std::string label;
    {
        std::lock_guard<std::mutex> lk(slots_mu_);
        auto& s = slots_[size_t(idx)];
        if (!s.bound || s.ip_be == 0u || s.port == 0u) return LVM_ERR_NOT_FOUND;
        s.tally = (tally_state <= 2u) ? tally_state : 0u;
        ip_be = s.ip_be;
        port = s.port;
        sid = s.stream_id;
        cam_id = s.camera_id ? s.camera_id : uint32_t(sid ? sid : (idx + 1));
        label = s.label;
    }

    const int64_t raw_sock = demux_sock_.load(std::memory_order_acquire);
    if (raw_sock < 0) return LVM_ERR_NOT_RUNNING;

    // Build LVSP v1 PacketHeader (28 B) + TallyStatePayload v2 (40 B) = 68 B
    auto put_le16 = [](uint8_t* p, uint16_t v) {
        p[0] = uint8_t(v & 0xFFu);
        p[1] = uint8_t((v >> 8u) & 0xFFu);
    };
    auto put_le32 = [](uint8_t* p, uint32_t v) {
        p[0] = uint8_t(v & 0xFFu);
        p[1] = uint8_t((v >> 8u) & 0xFFu);
        p[2] = uint8_t((v >> 16u) & 0xFFu);
        p[3] = uint8_t((v >> 24u) & 0xFFu);
    };

    uint8_t dgram[28 + 40]{};
    // Header
    dgram[0] = 0x4Cu;  // 'L'
    dgram[1] = 0x56u;  // 'V'
    dgram[2] = uint8_t((1u << 4u) | 0x0Bu);  // version=1, type=kTallyState (0xB)
    dgram[3] = 0x01u;                        // kFlagHasCrc
    put_le32(dgram + 4, lease_epoch);
    put_le32(dgram + 8, static_cast<uint32_t>(lv_diag_mono_ns() / 1000ull));
    put_le16(dgram + 12, 0u);
    const uint16_t wire_ts = (sid > 0u && sid <= 127u)
                                 ? uint16_t(0x8000u | ((sid & 0x7Fu) << 8u))
                                 : 0u;
    put_le16(dgram + 14, wire_ts);
    put_le16(dgram + 16, 0u);
    put_le16(dgram + 18, 1u);
    put_le16(dgram + 20, 40u);
    put_le16(dgram + 22, uint16_t(lease_epoch & 0xFFFFu));

    // Payload (TallyStatePayload v2)
    uint8_t* pl = dgram + 28;
    put_le32(pl + 0, cam_id);
    pl[4] = (tally_state <= 2u) ? tally_state : 0u;
    pl[5] = flags;
    pl[6] = 255u;
    pl[7] = 0u;
    put_le32(pl + 8, lease_epoch);
    put_le16(pl + 12, sid);
    pl[14] = uint8_t(idx);
    pl[15] = 2u;  // v2_ver = 2
    if (!label.empty()) {
        std::snprintf(reinterpret_cast<char*>(pl + 16), 24, "%s", label.c_str());
    }

    uint32_t crc = crc32c_update(0u, dgram, 24u);
    crc = crc32c_update(crc, pl, 40u);
    put_le32(dgram + 24, crc);

    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_addr.s_addr = ip_be;
    dst.sin_port = htons(port);
    for (int r = 0; r < 3; ++r) {
        (void)::sendto(static_cast<NativeSock>(raw_sock),
                       reinterpret_cast<const char*>(dgram), int(sizeof(dgram)), 0,
                       reinterpret_cast<const sockaddr*>(&dst), sizeof(dst));
    }
    return LVM_OK;
}

int MultiCamSelectorBackend::pop_audio_pcm16(int16_t* stereo_out, int num_frames) {
    if (!stereo_out || num_frames <= 0 || !running_.load(std::memory_order_acquire)) return 0;
    std::lock_guard<std::mutex> rlk(rx_mu_);
    if (!rx_) return 0;
    return lv_receiver_pop_audio_pcm16(rx_, stereo_out, num_frames);
}

BackendTelemetry MultiCamSelectorBackend::collect_telemetry() const {
    BackendTelemetry t{};
    const PlayoutStats ps = playout_.stats();
    t.effective_playout_ms = ps.effective_delay_ms;
    t.playout_jitter_ms = ps.jitter_ms;
    t.playout_queued_frames = ps.queued_frames;

    LV_StreamStats st{};
    bool has_rx = false;
    {
        std::lock_guard<std::mutex> rlk(rx_mu_);
        if (rx_) {
            lv_receiver_get_stream_stats(rx_, &st);
            has_rx = true;
        }
    }
    if (!has_rx) return t;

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
    return t;
}

}  // namespace lvm
