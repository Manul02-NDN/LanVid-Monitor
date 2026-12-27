#pragma once
// FramePlayoutQueue: zero-realloc, thread-safe video playout clock & jitter buffer shared across
// both DirectReceiverBackend and MultiCamSelectorBackend.
//
// * Fixed Delay mode (5..500 ms): holds every frame on a strict monotonic studio clock so the
//   live output is delayed by the exact configured `target_delay_ms`, with instant live updates.
// * Auto Adaptive mode: runs at minimal low-latency floor (10 ms) on clean LAN and automatically
//   expands up to max(target_delay_ms, 200 ms) during Wi-Fi arrival jitter spikes, decaying smoothly.

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "stream/frame_mailbox.hpp"
#include "stream/stream_backend.hpp"

namespace lvm {

struct PlayoutStats {
    uint32_t target_delay_ms = 33;
    double effective_delay_ms = 33.0;
    double jitter_ms = 0.0;
    bool fixed_mode = true;
    uint32_t queued_frames = 0;
    uint64_t frames_pushed = 0;
    uint64_t frames_released = 0;
    uint64_t frames_dropped_late = 0;
};

class FramePlayoutQueue {
public:
    static constexpr uint32_t kMinDelayMs = 5;
    static constexpr uint32_t kMaxDelayMs = 500;
    static constexpr size_t kMaxQueueFrames = 64;

    FramePlayoutQueue() = default;
    ~FramePlayoutQueue() { stop(); }

    FramePlayoutQueue(const FramePlayoutQueue&) = delete;
    FramePlayoutQueue& operator=(const FramePlayoutQueue&) = delete;

    void start(FrameMailbox* mailbox, FramePublishedCallback on_published,
               uint32_t target_delay_ms, bool fixed_mode);
    void stop();

    // Clears queued frames and resets playout clock anchor (used on source switch / restart).
    void reset();

    // Live reconfiguration — immediately updates delay/mode and reschedules queued frames.
    void set_delay(uint32_t delay_ms, bool fixed_mode);

    // ARCH-02B V3-02/V3-05: ChronoSync group playout horizon + optional Min-RTT/2 clock offset.
    void set_chronosync_horizon(uint64_t horizon_ns, bool enabled, int64_t minrtt_offset_ns = 0);

    // Enqueues a frame (copies/swizzles pixels outside lock into recycled pool buffer).
    void push(const std::string& source_id, const uint8_t* pixels, const FrameMeta& meta,
              uint64_t arrival_us);

    PlayoutStats stats() const;
    int64_t clock_offset_us() const;

private:
    struct QueuedFrame {
        std::vector<uint8_t> pixels;
        FrameMeta meta{};
        std::string source_id;
        uint64_t scheduled_base_us = 0;
        uint64_t due_us = 0;
        uint64_t media_ts_us = 0;
    };

    uint64_t unwrap_media_ts_locked(uint32_t raw_ts_us32, uint64_t arrival_us, bool& reanchored);
    void pacer_loop();
    std::vector<uint8_t> acquire_buffer(size_t needed_bytes);
    void recycle_buffer_locked(std::vector<uint8_t>&& buf);

    mutable std::mutex mu_;
    std::condition_variable cv_;

    FrameMailbox* mailbox_ = nullptr;
    FramePublishedCallback on_published_;

    bool running_ = false;
    bool stop_ = false;
    std::thread pacer_thread_;

    uint32_t target_delay_ms_ = 33;
    bool fixed_mode_ = true;
    double effective_delay_ms_ = 33.0;
    bool chronosync_enabled_ = false;
    uint64_t chronosync_horizon_ns_ = 0;
    int64_t chronosync_minrtt_offset_ns_ = 0;

    bool clock_init_ = false;
    bool has_media_ts_ = false;
    uint32_t last_raw_ts32_ = 0;
    uint64_t unwrapped_media_us_ = 0;
    int64_t clock_offset_us_ = 0;
    uint64_t last_arrival_us_ = 0;
    double jitter_us_ = 0.0;
    uint64_t last_spike_us_ = 0;
    uint64_t last_decay_us_ = 0;

    std::deque<QueuedFrame> queue_;
    std::vector<std::vector<uint8_t>> free_pool_;

    uint64_t frames_pushed_ = 0;
    uint64_t frames_released_ = 0;
    uint64_t frames_dropped_late_ = 0;
};

}  // namespace lvm
