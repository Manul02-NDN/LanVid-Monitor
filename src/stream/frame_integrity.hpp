#pragma once
// FrameIntegrityGate: suppresses visually torn / striped incomplete DCT frames (especially on
// resolution transitions and transient Wi-Fi bursts) while guaranteeing playback never stalls.

#include <cstdint>

namespace lvm {

class FrameIntegrityGate {
public:
    void reset() noexcept {
        last_w_ = 0;
        last_h_ = 0;
        last_clean_us_ = 0;
        res_transition_us_ = 0;
        dropped_striped_ = 0;
    }

    // Returns true if the frame should be displayed, false if it should be suppressed to hold
    // the clean previous frame and prevent horizontal striping artifacts.
    bool accept(int32_t width, int32_t height, uint16_t slices_ok, uint16_t slices_total,
                uint64_t now_us) noexcept {
        if (width <= 0 || height <= 0) return false;

        // Inter-frame codecs (H.264/H.265) use slices_total <= 1 and already gate on IDR.
        const bool is_complete = (slices_total <= 1 || slices_ok >= slices_total);
        if (is_complete) {
            last_w_ = width;
            last_h_ = height;
            last_clean_us_ = now_us;
            res_transition_us_ = 0;
            return true;
        }

        // Resolution just changed (e.g. 720p -> 1080p -> 4K): never let a half-received first frame
        // paint solid gray horizontal strips into prev_output_ unless we waited > 350 ms.
        if (width != last_w_ || height != last_h_) {
            if (res_transition_us_ == 0) res_transition_us_ = now_us;
            if (now_us >= res_transition_us_ && (now_us - res_transition_us_) < 350'000ull) {
                ++dropped_striped_;
                return false;
            }
            last_w_ = width;
            last_h_ = height;
            res_transition_us_ = 0;
            return true;
        }

        // Same resolution: hold the previous clean frame across transient Wi-Fi slice losses so
        // horizontal stripes do not flash on screen, while guaranteeing playback never stalls.
        //  - Any missing slice(s): hold up to 150 ms (covers 4-5 frames at 30 fps)
        //  - Severe striping (> 5% slices lost): hold up to 350 ms
        const uint16_t lost = uint16_t(slices_total - slices_ok);
        const bool severe_striping = (uint32_t(lost) * 100u > uint32_t(slices_total) * 5u);
        const uint64_t hold_window_us = severe_striping ? 350'000ull : 150'000ull;
        const bool recent_clean =
            (last_clean_us_ != 0 && now_us >= last_clean_us_ && (now_us - last_clean_us_) < hold_window_us);
        if (recent_clean) {
            ++dropped_striped_;
            return false;
        }

        return true;
    }

    uint64_t dropped_striped() const noexcept { return dropped_striped_; }

private:
    int32_t last_w_ = 0;
    int32_t last_h_ = 0;
    uint64_t last_clean_us_ = 0;
    uint64_t res_transition_us_ = 0;
    uint64_t dropped_striped_ = 0;
};

}  // namespace lvm
