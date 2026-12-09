#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

#include "stream/frame_mailbox.hpp"

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                         \
    do {                                                                                    \
        if (!(cond)) {                                                                      \
            std::fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++g_failures;                                                                   \
        }                                                                                   \
    } while (0)

void test_basic_publish_and_swizzle() {
    lvm::FrameMailbox mb;
    LvmFrameView v{};
    LvmFrameLease lease = 0;
    CHECK(mb.acquire(0, v, lease) == 0);

    // 4x2 BGRA frame where each pixel is B=10, G=20, R=30, A=255
    std::vector<uint8_t> bgra(4 * 2 * 4);
    for (size_t i = 0; i < 8; ++i) {
        bgra[i * 4 + 0] = 10;
        bgra[i * 4 + 1] = 20;
        bgra[i * 4 + 2] = 30;
        bgra[i * 4 + 3] = 255;
    }

    lvm::FrameMeta meta{};
    meta.width = 4;
    meta.height = 2;
    meta.src_stride = 16;
    meta.src_format = LVM_PIXEL_BGRA8888;
    meta.dst_format = LVM_PIXEL_RGBA8888;
    meta.protocol_frame_id = 42;

    const uint64_t seq = mb.publish(bgra.data(), meta);
    CHECK(seq == 1);
    CHECK(mb.acquire(0, v, lease) == 1);
    CHECK(v.width == 4 && v.height == 2 && v.stride == 16);
    CHECK(v.pixel_format == LVM_PIXEL_RGBA8888);
    CHECK(v.protocol_frame_id == 42);
    CHECK(v.data[0] == 30 && v.data[1] == 20 && v.data[2] == 10 && v.data[3] == 255);
    CHECK(mb.active_leases() == 1);

    // Duplicate acquire with min_seq == current should return 0
    LvmFrameView v2{};
    LvmFrameLease lease2 = 0;
    CHECK(mb.acquire(seq, v2, lease2) == 0);

    // Clear while leased must NOT invalidate active lease memory
    mb.clear();
    CHECK(v.data[0] == 30 && v.data[2] == 10);

    // Publish new resolution while previous slot is still leased
    std::vector<uint8_t> big(32 * 16 * 4, 0xAA);
    meta.width = 32;
    meta.height = 16;
    meta.src_stride = 32 * 4;
    meta.dst_format = LVM_PIXEL_BGRA8888;
    const uint64_t seq2 = mb.publish(big.data(), meta);
    CHECK(seq2 == 2);
    CHECK(v.data[0] == 30 && v.data[2] == 10);  // old lease still intact!

    mb.release(lease);
    mb.release(lease);  // stale/double release must be safe
    CHECK(mb.active_leases() == 0);
}

void test_concurrent_zero_tear() {
    lvm::FrameMailbox mb;
    std::atomic<bool> done{false};
    std::atomic<int> torn_frames{0};
    std::atomic<int> frames_checked{0};

    std::thread writer([&]() {
        for (int f = 1; f <= 800; ++f) {
            const int w = (f % 2 == 0) ? 64 : 96;
            const int h = (f % 2 == 0) ? 36 : 54;
            const uint8_t tag = uint8_t((f % 250) + 1);
            std::vector<uint8_t> buf(size_t(w) * size_t(h) * 4u, tag);

            lvm::FrameMeta meta{};
            meta.width = w;
            meta.height = h;
            meta.src_stride = w * 4;
            meta.src_format = LVM_PIXEL_BGRA8888;
            meta.dst_format = LVM_PIXEL_BGRA8888;
            meta.protocol_frame_id = uint32_t(f);
            mb.publish(buf.data(), meta);
        }
        done.store(true, std::memory_order_release);
    });

    auto reader_fn = [&]() {
        uint64_t last_seq = 0;
        // One extra pass after `done`: on a loaded 3-vCPU CI VM the writer can publish all 800 frames before a
        // reader thread is first scheduled; the final pass still checks the latest frame (never 0 checks).
        for (bool fin = false; !fin;) {
            fin = done.load(std::memory_order_acquire);
            LvmFrameView v{};
            LvmFrameLease lease = 0;
            if (mb.acquire(last_seq, v, lease) == 1) {
                last_seq = v.frame_seq;
                const uint8_t expected = v.data[0];
                bool ok = (expected != 0);
                // Sample across start, middle, end to detect any tear/resize corruption
                const size_t n = v.size;
                if (v.data[n / 2] != expected || v.data[n - 1] != expected) ok = false;
                if (!ok) torn_frames.fetch_add(1, std::memory_order_relaxed);
                frames_checked.fetch_add(1, std::memory_order_relaxed);
                mb.release(lease);
            }
        }
    };

    std::thread r1(reader_fn);
    std::thread r2(reader_fn);
    writer.join();
    r1.join();
    r2.join();

    CHECK(torn_frames.load() == 0);
    CHECK(frames_checked.load() > 0);
    CHECK(mb.active_leases() == 0);
}

}  // namespace

int main() {
    test_basic_publish_and_swizzle();
    test_concurrent_zero_tear();
    if (g_failures == 0) {
        std::printf("[PASS] test_frame_mailbox\n");
        return 0;
    }
    std::fprintf(stderr, "[FAIL] test_frame_mailbox: %d failure(s)\n", g_failures);
    return 1;
}
