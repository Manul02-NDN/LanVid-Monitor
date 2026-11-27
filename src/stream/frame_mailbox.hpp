#pragma once
// FrameMailbox: Zero-tear multi-slot frame handoff between decode threads and future GPU/UI readers.
// Uses a 4-slot reference-counted pool where pixel copies happen completely outside the mutex.

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

#include "lanvid_monitor/monitor_c_api.h"
#include "lanvid_monitor/monitor_types.h"

namespace lvm {

struct FrameMeta {
    int32_t width = 0;
    int32_t height = 0;
    int32_t src_stride = 0;
    LvmPixelFormat src_format = LVM_PIXEL_BGRA8888;
    LvmPixelFormat dst_format = LVM_PIXEL_BGRA8888;
    uint32_t protocol_frame_id = 0;
    uint32_t timestamp_us = 0;
    uint16_t slices_ok = 0;
    uint16_t slices_total = 0;
    uint8_t codec = LVM_CODEC_UNKNOWN;
    uint8_t is_keyframe = 0;
    uint8_t quality = 0;
    uint64_t captured_steady_us = 0;
};

class FrameMailbox {
public:
    static constexpr size_t kSlotCount = 4;

    FrameMailbox() = default;
    ~FrameMailbox() = default;

    FrameMailbox(const FrameMailbox&) = delete;
    FrameMailbox& operator=(const FrameMailbox&) = delete;

    // Copies/swizzles pixels into an unleased free slot without blocking active readers.
    // Returns the newly assigned monotonic frame_seq (>= 1), or 0 if invalid / all slots leased.
    uint64_t publish(const uint8_t* pixels, const FrameMeta& meta);

    // Acquires the latest frame if frame_seq > min_seq.
    // Returns 1 if acquired (caller must call release(lease)), 0 if no newer frame exists.
    int acquire(uint64_t min_seq, LvmFrameView& out_view, LvmFrameLease& out_lease);

    // Releases a previously acquired lease token. Safe on 0 / unknown / stale tokens.
    void release(LvmFrameLease lease);

    // Marks the mailbox empty for future acquires without invalidating active reader leases.
    void clear();

    uint64_t latest_seq() const;
    uint32_t active_leases() const;

private:
    struct Slot {
        std::vector<uint8_t> pixels;
        LvmFrameView view{};
        uint64_t generation = 0;
        uint32_t ref_count = 0;
        bool writing = false;
    };

    mutable std::mutex mu_;
    Slot slots_[kSlotCount]{};
    int latest_slot_ = -1;
    uint64_t seq_counter_ = 0;
    uint64_t generation_counter_ = 0;
};

}  // namespace lvm
