#include "stream/frame_mailbox.hpp"

#include "common/util.hpp"

namespace lvm {

namespace {
constexpr uint64_t kSlotShift = 56;
constexpr uint64_t kGenMask = (1ull << kSlotShift) - 1ull;

LvmFrameLease make_lease(size_t slot_idx, uint64_t generation) noexcept {
    return (uint64_t(slot_idx + 1) << kSlotShift) | (generation & kGenMask);
}

bool parse_lease(LvmFrameLease lease, size_t& out_slot, uint64_t& out_gen) noexcept {
    const uint64_t encoded = lease >> kSlotShift;
    if (encoded == 0 || encoded > FrameMailbox::kSlotCount) return false;
    out_slot = size_t(encoded - 1);
    out_gen = lease & kGenMask;
    return true;
}
}  // namespace

uint64_t FrameMailbox::publish(const uint8_t* pixels, const FrameMeta& meta) {
    if (!pixels || meta.width <= 0 || meta.height <= 0) return 0;

    int write_idx = -1;
    uint64_t next_gen = 0;
    {
        std::lock_guard<std::mutex> lk(mu_);
        // Prefer an idle slot that is NOT the current latest frame and has no readers/writers.
        for (int i = 0; i < int(kSlotCount); ++i) {
            if (i != latest_slot_ && !slots_[i].writing && slots_[i].ref_count == 0) {
                write_idx = i;
                break;
            }
        }
        // Fallback: if every non-latest slot is busy, check latest_slot only if unleased.
        if (write_idx < 0 && latest_slot_ >= 0 && !slots_[latest_slot_].writing &&
            slots_[latest_slot_].ref_count == 0) {
            write_idx = latest_slot_;
            latest_slot_ = -1;
        }
        if (write_idx < 0) return 0;

        slots_[write_idx].writing = true;
        next_gen = ++generation_counter_;
    }

    // Perform pixel allocation + copy/swizzle completely outside the lock.
    Slot& s = slots_[write_idx];
    const int32_t dst_stride = meta.width * 4;
    const size_t needed = size_t(dst_stride) * size_t(meta.height);
    if (s.pixels.size() != needed) {
        s.pixels.resize(needed);
    }

    detail::copy_or_swizzle_pixels(pixels, meta.src_stride, meta.src_format,
                                   s.pixels.data(), dst_stride, meta.dst_format,
                                   meta.width, meta.height);

    LvmFrameView view{};
    view.data = s.pixels.data();
    view.size = needed;
    view.width = meta.width;
    view.height = meta.height;
    view.stride = dst_stride;
    view.pixel_format = int32_t(meta.dst_format);
    view.protocol_frame_id = meta.protocol_frame_id;
    view.timestamp_us = meta.timestamp_us;
    view.slices_ok = meta.slices_ok;
    view.slices_total = meta.slices_total;
    view.codec = meta.codec;
    view.is_keyframe = meta.is_keyframe;
    view.quality = meta.quality;
    view.captured_steady_us = meta.captured_steady_us ? meta.captured_steady_us : detail::now_steady_us();

    uint64_t published_seq = 0;
    {
        std::lock_guard<std::mutex> lk(mu_);
        published_seq = ++seq_counter_;
        view.frame_seq = published_seq;
        s.view = view;
        s.generation = next_gen;
        s.writing = false;
        latest_slot_ = write_idx;
    }
    return published_seq;
}

int FrameMailbox::acquire(uint64_t min_seq, LvmFrameView& out_view, LvmFrameLease& out_lease) {
    std::lock_guard<std::mutex> lk(mu_);
    if (latest_slot_ < 0) return 0;

    Slot& s = slots_[latest_slot_];
    if (s.writing || s.view.frame_seq == 0 || s.view.frame_seq <= min_seq) {
        return 0;
    }

    ++s.ref_count;
    out_view = s.view;
    out_lease = make_lease(size_t(latest_slot_), s.generation);
    return 1;
}

void FrameMailbox::release(LvmFrameLease lease) {
    size_t idx = 0;
    uint64_t gen = 0;
    if (!parse_lease(lease, idx, gen)) return;

    std::lock_guard<std::mutex> lk(mu_);
    Slot& s = slots_[idx];
    if ((s.generation & kGenMask) != gen) return;
    if (s.ref_count > 0) --s.ref_count;
}

void FrameMailbox::clear() {
    std::lock_guard<std::mutex> lk(mu_);
    latest_slot_ = -1;
}

uint64_t FrameMailbox::latest_seq() const {
    std::lock_guard<std::mutex> lk(mu_);
    if (latest_slot_ < 0) return 0;
    return slots_[latest_slot_].view.frame_seq;
}

uint32_t FrameMailbox::active_leases() const {
    std::lock_guard<std::mutex> lk(mu_);
    uint32_t total = 0;
    for (const auto& s : slots_) total += s.ref_count;
    return total;
}

}  // namespace lvm
