#include "stream/playout_queue.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

#include "common/util.hpp"

namespace lvm {

namespace {
constexpr double kAutoFloorMs = 10.0;
constexpr double kAutoMinCeilMs = 200.0;
}  // namespace

void FramePlayoutQueue::start(FrameMailbox* mailbox, FramePublishedCallback on_published,
                              uint32_t target_delay_ms, bool fixed_mode) {
    stop();
    {
        std::lock_guard<std::mutex> lk(mu_);
        mailbox_ = mailbox;
        on_published_ = std::move(on_published);
        target_delay_ms_ = std::clamp(target_delay_ms, kMinDelayMs, kMaxDelayMs);
        fixed_mode_ = fixed_mode;
        effective_delay_ms_ = fixed_mode_ ? double(target_delay_ms_) : kAutoFloorMs;
        clock_init_ = false;
        has_media_ts_ = false;
        last_raw_ts32_ = 0;
        unwrapped_media_us_ = 0;
        clock_offset_us_ = 0;
        last_arrival_us_ = 0;
        jitter_us_ = 0.0;
        last_spike_us_ = 0;
        last_decay_us_ = 0;
        queue_.clear();
        stop_ = false;
        running_ = true;
    }
    pacer_thread_ = std::thread(&FramePlayoutQueue::pacer_loop, this);
}

void FramePlayoutQueue::stop() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (!running_ && !pacer_thread_.joinable()) return;
        stop_ = true;
        running_ = false;
    }
    cv_.notify_all();
    if (pacer_thread_.joinable()) {
        pacer_thread_.join();
    }
    std::lock_guard<std::mutex> lk(mu_);
    queue_.clear();
    free_pool_.clear();
    mailbox_ = nullptr;
    on_published_ = nullptr;
}

void FramePlayoutQueue::reset() {
    std::lock_guard<std::mutex> lk(mu_);
    while (!queue_.empty()) {
        recycle_buffer_locked(std::move(queue_.front().pixels));
        queue_.pop_front();
    }
    clock_init_ = false;
    has_media_ts_ = false;
    last_raw_ts32_ = 0;
    unwrapped_media_us_ = 0;
    clock_offset_us_ = 0;
    last_arrival_us_ = 0;
    jitter_us_ = 0.0;
    last_spike_us_ = 0;
    last_decay_us_ = 0;
    effective_delay_ms_ = fixed_mode_ ? double(target_delay_ms_) : kAutoFloorMs;
    cv_.notify_all();
}

void FramePlayoutQueue::set_delay(uint32_t delay_ms, bool fixed_mode) {
    std::lock_guard<std::mutex> lk(mu_);
    target_delay_ms_ = std::clamp(delay_ms, kMinDelayMs, kMaxDelayMs);
    fixed_mode_ = fixed_mode;
    if (fixed_mode_) {
        effective_delay_ms_ = double(target_delay_ms_);
    } else {
        const double auto_ceil = std::max(double(target_delay_ms_), kAutoMinCeilMs);
        const double jitter_ms = jitter_us_ / 1000.0;
        effective_delay_ms_ = std::clamp(jitter_ms * 3.0 + kAutoFloorMs, kAutoFloorMs, auto_ceil);
    }

    // Reschedule already-queued frames immediately so live toggles take effect without lag!
    const double horizon_ms = chronosync_enabled_ ? (double(chronosync_horizon_ns_) / 1e6) : 0.0;
    const double eff_ms = std::max(effective_delay_ms_, horizon_ms);
    const int64_t delay_us = int64_t(std::llround(eff_ms * 1000.0));
    for (auto& qf : queue_) {
        qf.due_us = uint64_t(std::max<int64_t>(0, int64_t(qf.scheduled_base_us) + delay_us));
    }
    cv_.notify_all();
}

void FramePlayoutQueue::set_chronosync_horizon(uint64_t horizon_ns, bool enabled,
                                               int64_t minrtt_offset_ns) {
    std::lock_guard<std::mutex> lk(mu_);
    chronosync_enabled_ = enabled;
    chronosync_horizon_ns_ = std::min<uint64_t>(horizon_ns, 250'000'000ull);
    chronosync_minrtt_offset_ns_ = minrtt_offset_ns;
    const double horizon_ms = chronosync_enabled_ ? (double(chronosync_horizon_ns_) / 1e6) : 0.0;
    const double eff_ms = std::max(effective_delay_ms_, horizon_ms);
    const int64_t delay_us = int64_t(std::llround(eff_ms * 1000.0));
    for (auto& qf : queue_) {
        qf.due_us = uint64_t(std::max<int64_t>(0, int64_t(qf.scheduled_base_us) + delay_us));
    }
    cv_.notify_all();
}

std::vector<uint8_t> FramePlayoutQueue::acquire_buffer(size_t needed_bytes) {
    std::vector<uint8_t> buf;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (!free_pool_.empty()) {
            buf = std::move(free_pool_.back());
            free_pool_.pop_back();
        }
    }
    if (buf.size() != needed_bytes) {
        buf.resize(needed_bytes);
    }
    return buf;
}

void FramePlayoutQueue::recycle_buffer_locked(std::vector<uint8_t>&& buf) {
    // Keep pool bounded so switching down from 4K to 720p doesn't hoard gigabytes.
    constexpr size_t kMaxPoolBuffers = 24;
    if (buf.capacity() > 0 && free_pool_.size() < kMaxPoolBuffers) {
        free_pool_.push_back(std::move(buf));
    }
}

uint64_t FramePlayoutQueue::unwrap_media_ts_locked(uint32_t raw_ts_us32, uint64_t arrival_us,
                                                   bool& reanchored) {
    reanchored = false;
    if (!clock_init_) {
        clock_init_ = true;
        has_media_ts_ = (raw_ts_us32 != 0);
        last_raw_ts32_ = raw_ts_us32;
        unwrapped_media_us_ = has_media_ts_ ? uint64_t(raw_ts_us32) : arrival_us;
        clock_offset_us_ = int64_t(arrival_us) - int64_t(unwrapped_media_us_);
        last_arrival_us_ = arrival_us;
        last_decay_us_ = arrival_us;
        reanchored = true;
        return unwrapped_media_us_;
    }

    if (!has_media_ts_) {
        if (raw_ts_us32 != 0) {
            has_media_ts_ = true;
            last_raw_ts32_ = raw_ts_us32;
            unwrapped_media_us_ = uint64_t(raw_ts_us32);
            clock_offset_us_ = int64_t(arrival_us) - int64_t(unwrapped_media_us_);
            last_arrival_us_ = arrival_us;
            reanchored = true;
            return unwrapped_media_us_;
        }
        unwrapped_media_us_ = std::max(unwrapped_media_us_ + 1, arrival_us);
        return unwrapped_media_us_;
    }

    const int32_t delta = int32_t(raw_ts_us32 - last_raw_ts32_);
    if (delta < -2'000'000 || delta > 2'000'000) {
        // Sender restarted or discontinuous clock jump -> re-anchor cleanly.
        last_raw_ts32_ = raw_ts_us32;
        unwrapped_media_us_ += 16'667;
        clock_offset_us_ = int64_t(arrival_us) - int64_t(unwrapped_media_us_);
        jitter_us_ = 0.0;
        last_arrival_us_ = arrival_us;
        reanchored = true;
        return unwrapped_media_us_;
    }

    if (delta >= 0) {
        last_raw_ts32_ = raw_ts_us32;
        unwrapped_media_us_ += uint64_t(delta);
        return unwrapped_media_us_;
    }
    const uint64_t back = uint64_t(-int64_t(delta));
    return unwrapped_media_us_ >= back ? (unwrapped_media_us_ - back) : 0;
}

void FramePlayoutQueue::push(const std::string& source_id, const uint8_t* pixels,
                             const FrameMeta& meta, uint64_t arrival_us) {
    if (!pixels || meta.width <= 0 || meta.height <= 0) return;

    const int32_t packed_stride = meta.width * 4;
    const size_t needed = size_t(packed_stride) * size_t(meta.height);
    std::vector<uint8_t> buf = acquire_buffer(needed);

    // Copy & swizzle into packed dst_format completely OUTSIDE the mutex!
    detail::copy_or_swizzle_pixels(pixels, meta.src_stride, meta.src_format,
                                   buf.data(), packed_stride, meta.dst_format,
                                   meta.width, meta.height);

    FrameMeta packed_meta = meta;
    packed_meta.src_stride = packed_stride;
    packed_meta.src_format = meta.dst_format;

    {
        std::lock_guard<std::mutex> lk(mu_);
        if (!running_) {
            recycle_buffer_locked(std::move(buf));
            return;
        }
        ++frames_pushed_;

        bool reanchored = false;
        const uint64_t media_ts = unwrap_media_ts_locked(meta.timestamp_us, arrival_us, reanchored);
        if (!reanchored) {
            // ARCH-02B V3-05: Smooth symmetric slew tracking (<= 1500 ppm) — NO instant `excess < 0` sawtooth snap!
            const int64_t sample_offset = (chronosync_enabled_ && chronosync_minrtt_offset_ns_ != 0)
                                              ? (chronosync_minrtt_offset_ns_ / 1000)
                                              : (int64_t(arrival_us) - int64_t(media_ts));
            const int64_t excess = sample_offset - clock_offset_us_;
            const uint64_t dt_us =
                arrival_us > last_arrival_us_ ? (arrival_us - last_arrival_us_) : 0;
            // Slew clamp <= 1500 ppm (overflow-safe integer split)
            const uint64_t max_u = (dt_us / 1'000'000ull) * 1500ull +
                                   ((dt_us % 1'000'000ull) * 1500ull) / 1'000'000ull;
            const int64_t max_drift = std::max<int64_t>(1, int64_t(max_u));
            if (excess < 0) {
                clock_offset_us_ += std::max<int64_t>(excess, -max_drift);
            } else {
                clock_offset_us_ += std::min<int64_t>(excess, max_drift);
                jitter_us_ = jitter_us_ * 0.875 + double(excess) * 0.125;
            }
        }
        last_arrival_us_ = arrival_us;

        if (fixed_mode_) {
            effective_delay_ms_ = double(target_delay_ms_);
        } else {
            const double auto_ceil = std::max(double(target_delay_ms_), kAutoMinCeilMs);
            const double jitter_ms = jitter_us_ / 1000.0;
            const double desired = std::clamp(jitter_ms * 3.0 + kAutoFloorMs, kAutoFloorMs, auto_ceil);
            if (desired > effective_delay_ms_) {
                effective_delay_ms_ = desired;
                last_spike_us_ = arrival_us;
            } else if (arrival_us > last_spike_us_ + 1'500'000ull && arrival_us > last_decay_us_) {
                const double dt_s = double(arrival_us - last_decay_us_) / 1e6;
                effective_delay_ms_ = std::max(desired, effective_delay_ms_ - dt_s * 6.0);
            }
            last_decay_us_ = arrival_us;
        }

        const double horizon_ms = chronosync_enabled_ ? (double(chronosync_horizon_ns_) / 1e6) : 0.0;
        const double active_delay_ms = std::max(effective_delay_ms_, horizon_ms);

        const uint64_t scheduled_base =
            uint64_t(std::max<int64_t>(0, int64_t(media_ts) + clock_offset_us_));
        const int64_t delay_us = int64_t(std::llround(active_delay_ms * 1000.0));
        const uint64_t due_us = uint64_t(std::max<int64_t>(0, int64_t(scheduled_base) + delay_us));

        QueuedFrame qf;
        qf.pixels = std::move(buf);
        qf.meta = packed_meta;
        qf.source_id = source_id;
        qf.scheduled_base_us = scheduled_base;
        qf.due_us = due_us;
        qf.media_ts_us = media_ts;

        auto it = queue_.end();
        while (it != queue_.begin()) {
            auto prev = std::prev(it);
            if (prev->media_ts_us <= qf.media_ts_us) break;
            it = prev;
        }
        queue_.insert(it, std::move(qf));

        while (queue_.size() > kMaxQueueFrames) {
            recycle_buffer_locked(std::move(queue_.front().pixels));
            queue_.pop_front();
            ++frames_dropped_late_;
        }
    }
    cv_.notify_one();
}

void FramePlayoutQueue::pacer_loop() {
    for (;;) {
        QueuedFrame ready;
        bool has_ready = false;
        FrameMailbox* mb = nullptr;
        FramePublishedCallback cb;

        {
            std::unique_lock<std::mutex> lk(mu_);
            if (stop_) break;
            if (queue_.empty()) {
                cv_.wait(lk, [&] { return stop_ || !queue_.empty(); });
                if (stop_) break;
            }

            const uint64_t now = detail::now_steady_us();
            if (!queue_.empty() && queue_.front().due_us > now) {
                const uint64_t wait_us = std::min<uint64_t>(queue_.front().due_us - now, 5'000ull);
                cv_.wait_for(lk, std::chrono::microseconds(wait_us));
                continue;
            }

            // Pop all frames whose playout deadline has arrived; display the latest due one.
            int released = 0;
            while (!queue_.empty() && queue_.front().due_us <= now) {
                if (released > 0) {
                    recycle_buffer_locked(std::move(ready.pixels));
                    ++frames_dropped_late_;
                }
                ready = std::move(queue_.front());
                queue_.pop_front();
                ++released;
            }
            if (released > 0) {
                ++frames_released_;
                has_ready = true;
                mb = mailbox_;
                cb = on_published_;
            }
        }

        if (has_ready && mb) {
            const uint64_t pub_now = detail::now_steady_us();
            ready.meta.captured_steady_us = pub_now;
            const uint64_t seq = mb->publish(ready.pixels.data(), ready.meta);
            if (seq > 0 && cb) {
                cb(ready.source_id, seq, ready.meta.width, ready.meta.height, pub_now);
            }
            std::lock_guard<std::mutex> lk(mu_);
            recycle_buffer_locked(std::move(ready.pixels));
        }
    }
}

PlayoutStats FramePlayoutQueue::stats() const {
    std::lock_guard<std::mutex> lk(mu_);
    PlayoutStats s{};
    s.target_delay_ms = target_delay_ms_;
    s.effective_delay_ms = effective_delay_ms_;
    s.jitter_ms = jitter_us_ / 1000.0;
    s.fixed_mode = fixed_mode_;
    s.queued_frames = uint32_t(queue_.size());
    s.frames_pushed = frames_pushed_;
    s.frames_released = frames_released_;
    s.frames_dropped_late = frames_dropped_late_;
    return s;
}

int64_t FramePlayoutQueue::clock_offset_us() const {
    std::lock_guard<std::mutex> lk(mu_);
    return clock_offset_us_;
}

}  // namespace lvm
