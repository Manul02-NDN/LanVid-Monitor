#pragma once
// LanVid Virtual Camera — Lock-Free Cross-Process Shared Memory Ring (`Local\LanVidVCamShm_1..9`)
// Allocated on-demand strictly for enabled Virtual Cameras; demand-gated via crash-resilient reader heartbeats.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "vcam/vcam_color.hpp"

namespace lvm::vcam {

inline constexpr uint32_t kVCamMagic          = 0x4D43564Cu;  // "LVCM"
inline constexpr uint32_t kVCamVersion        = 2u;
inline constexpr size_t   kVCamRingSlots      = 3u;
inline constexpr size_t   kVCamMaxReaderPids  = 8u;
inline constexpr size_t   kVCamMaxVcamReaders = 4u;
inline constexpr uint64_t kVCamWriterStaleNs  = 1'500'000'000ULL;  // 1.5 s
inline constexpr uint64_t kVCamReaderStaleNs  = 1'500'000'000ULL;  // 1.5 s
inline constexpr uint64_t kVCamPullTimeoutNs  =   600'000'000ULL;  // 600 ms

inline constexpr uint8_t kVCamPinClosed          = 0u;
inline constexpr uint8_t kVCamPinPaused          = 1u;
inline constexpr uint8_t kVCamPinActivelyPulling = 2u;
inline constexpr uint8_t kVCamTallyObsOnlyFlag   = 0x80u;

struct VCamReaderEntry {
    std::atomic<uint32_t> pid{0u};
    std::atomic<uint8_t>  pin_state{0u};       // 0=Closed, 1=Paused, 2=ActivelyPulling
    std::atomic<uint8_t>  is_obs_process{0u};  // 1 if reader process is obs64.exe / obs32.exe
    uint16_t              reserved{0u};
    std::atomic<uint64_t> last_pull_qpc_ns{0ull};
};
static_assert(sizeof(VCamReaderEntry) == 16u, "VCamReaderEntry must be 16 bytes");

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4324)
#endif

struct alignas(64) VCamSlotMeta {
    std::atomic<uint64_t> frame_seq{0ull};  // Matches published_seq when slot write is complete
    uint64_t              timestamp_ns = 0ull;
    uint32_t              width        = 1920u;
    uint32_t              height       = 1080u;
    uint32_t              nv12_bytes   = 0u;
    uint32_t              flags        = 0u;
};

struct alignas(64) VCamShmLayout {
    std::atomic<uint32_t> magic{0u};
    uint32_t              version         = kVCamVersion;
    uint32_t              slot_index      = 0u;  // 0..8 -> LanVid Cam 1..9
    std::atomic<uint32_t> bound_stream_id{0u};   // Canonical camera stream_id routed to this VCam slot

    std::atomic<uint32_t> writer_pid{0u};
    std::atomic<uint32_t> vcam_enabled{0u};   // 1 = Virtual Camera toggled ON in LanVid Monitor
    std::atomic<uint32_t> stream_active{0u};  // 1 = Live video stream connected to this slot
    std::atomic<uint32_t> native_width{1920u};
    std::atomic<uint32_t> native_height{1080u};
    std::atomic<uint32_t> native_fps_num{60u};
    std::atomic<uint32_t> native_fps_den{1u};
    uint32_t              reserved_hdr1 = 0u;

    std::atomic<uint64_t> writer_heartbeat_ns{0ull};
    std::atomic<uint64_t> last_reader_heartbeat_ns{0ull};
    std::atomic<uint64_t> published_seq{0ull};
    std::atomic<uint32_t> latest_ring_idx{0u};

    std::array<std::atomic<uint32_t>, kVCamMaxReaderPids> reader_pids{};
    std::array<VCamReaderEntry, kVCamMaxVcamReaders>      vcam_readers{};

    std::atomic<uint64_t> name_seq{0ull};  // Even = stable, Odd = write in progress
    char                  camera_name[128]{};

    std::array<VCamSlotMeta, kVCamRingSlots> slots{};
    alignas(64) uint8_t pixel_data[kVCamRingSlots][kVCamMaxNv12Bytes]{};
};

#if defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace shm_detail {

inline uint64_t steady_now_ns() noexcept {
#if defined(_WIN32)
    LARGE_INTEGER qpc{}, freq{};
    ::QueryPerformanceFrequency(&freq);
    ::QueryPerformanceCounter(&qpc);
    return (freq.QuadPart > 0)
               ? static_cast<uint64_t>((double(qpc.QuadPart) * 1e9) / double(freq.QuadPart))
               : 0ull;
#else
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
#endif
}

inline uint32_t self_pid() noexcept {
#if defined(_WIN32)
    return static_cast<uint32_t>(::GetCurrentProcessId());
#else
    return static_cast<uint32_t>(::getpid());
#endif
}

inline bool is_pid_alive(uint32_t pid) noexcept {
    if (pid == 0u) return false;
    if (pid == self_pid()) return true;
#if defined(_WIN32)
    HANDLE h = ::OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
    if (!h) return (::GetLastError() == ERROR_ACCESS_DENIED);
    const DWORD rc = ::WaitForSingleObject(h, 0);
    ::CloseHandle(h);
    return (rc == WAIT_TIMEOUT);
#else
    return (::kill(static_cast<pid_t>(pid), 0) == 0) || (errno == EPERM);
#endif
}

}  // namespace shm_detail

class VCamSharedBus {
public:
    VCamSharedBus() noexcept = default;
    VCamSharedBus(const VCamSharedBus&) = delete;
    VCamSharedBus& operator=(const VCamSharedBus&) = delete;
    ~VCamSharedBus() { close(); }

    // Opens or creates `Local\LanVidVCamShm_<1..9>` (+ optional `tag_suffix` for isolated unit tests).
    // When `create_if_missing == false`, opens read/write only if a writer already created the mapping.
    bool open(uint32_t slot_idx_zero_based,
              bool create_if_missing = true,
              const char* tag_suffix = "") noexcept {
        close();
        if (slot_idx_zero_based >= kMaxVirtualCameras) return false;
        slot_idx_ = slot_idx_zero_based;

        char shm_name[128]{};
        char evt_name[128]{};
        const unsigned cam_num = unsigned(slot_idx_zero_based + 1u);
        if (tag_suffix && tag_suffix[0] != '\0') {
            std::snprintf(shm_name, sizeof(shm_name), "LanVidVCamShm_%u_%s", cam_num, tag_suffix);
            std::snprintf(evt_name, sizeof(evt_name), "LanVidVCamEvt_%u_%s", cam_num, tag_suffix);
        } else {
            std::snprintf(shm_name, sizeof(shm_name), "LanVidVCamShm_%u", cam_num);
            std::snprintf(evt_name, sizeof(evt_name), "LanVidVCamEvt_%u", cam_num);
        }

        const size_t total_bytes = sizeof(VCamShmLayout);
        bool created = false;
#if defined(_WIN32)
        wchar_t wshm[160]{};
        wchar_t wevt[160]{};
        std::swprintf(wshm, 160, L"Local\\%hs", shm_name);
        std::swprintf(wevt, 160, L"Local\\%hs", evt_name);

        if (create_if_missing) {
            mapping_ = ::CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                                            static_cast<DWORD>((uint64_t(total_bytes) >> 32u) & 0xFFFFFFFFull),
                                            static_cast<DWORD>(total_bytes & 0xFFFFFFFFull),
                                            wshm);
            if (!mapping_) return false;
            created = (::GetLastError() != ERROR_ALREADY_EXISTS);
        } else {
            mapping_ = ::OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, wshm);
            if (!mapping_) return false;
        }
        view_ = ::MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS, 0, 0, total_bytes);
        if (!view_) {
            ::CloseHandle(mapping_);
            mapping_ = nullptr;
            return false;
        }
        frame_event_ = ::CreateEventW(nullptr, FALSE, FALSE, wevt);
#else
        std::snprintf(posix_path_, sizeof(posix_path_), "/tmp/%s.shm", shm_name);
        const int oflags = create_if_missing ? (O_CREAT | O_RDWR) : O_RDWR;
        fd_ = ::open(posix_path_, oflags, 0666);
        if (fd_ < 0) return false;
        struct stat st{};
        if (::fstat(fd_, &st) != 0) {
            close();
            return false;
        }
        if (static_cast<size_t>(st.st_size) < total_bytes) {
            if (!create_if_missing || ::ftruncate(fd_, static_cast<off_t>(total_bytes)) != 0) {
                close();
                return false;
            }
            created = true;
        }
        view_ = ::mmap(nullptr, total_bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
        if (view_ == MAP_FAILED) {
            view_ = nullptr;
            close();
            return false;
        }
        created_posix_file_ = created;
#endif
        hdr_ = static_cast<VCamShmLayout*>(view_);
        if (created || hdr_->magic.load(std::memory_order_acquire) != kVCamMagic ||
            hdr_->version != kVCamVersion) {
            if (!create_if_missing) {
                close();
                return false;
            }
            // Initialize header fields ONLY (never touch 9.3 MB pixel_data pages until a frame is written!)
            std::memset(static_cast<void*>(hdr_), 0, offsetof(VCamShmLayout, pixel_data));
            hdr_->version    = kVCamVersion;
            hdr_->slot_index = slot_idx_zero_based;
            hdr_->native_width.store(1920u, std::memory_order_relaxed);
            hdr_->native_height.store(1080u, std::memory_order_relaxed);
            hdr_->native_fps_num.store(60u, std::memory_order_relaxed);
            hdr_->native_fps_den.store(1u, std::memory_order_relaxed);
            hdr_->magic.store(kVCamMagic, std::memory_order_release);
        }
        return true;
    }

    void close(bool unlink_posix = false) noexcept {
        hdr_ = nullptr;
#if defined(_WIN32)
        (void)unlink_posix;
        if (frame_event_) {
            ::CloseHandle(frame_event_);
            frame_event_ = nullptr;
        }
        if (view_) {
            ::UnmapViewOfFile(view_);
            view_ = nullptr;
        }
        if (mapping_) {
            ::CloseHandle(mapping_);
            mapping_ = nullptr;
        }
#else
        if (view_) {
            (void)::munmap(view_, sizeof(VCamShmLayout));
            view_ = nullptr;
        }
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
        if (unlink_posix && posix_path_[0] != '\0') {
            (void)::unlink(posix_path_);
        }
        posix_path_[0] = '\0';
        created_posix_file_ = false;
#endif
    }

    bool is_open() const noexcept {
        return hdr_ != nullptr && hdr_->magic.load(std::memory_order_acquire) == kVCamMagic;
    }

    uint32_t slot_index() const noexcept { return slot_idx_; }
    VCamShmLayout* raw_header() const noexcept { return hdr_; }

    void set_bound_stream_id(uint32_t stream_id) noexcept {
        if (!is_open()) return;
        hdr_->bound_stream_id.store(stream_id, std::memory_order_release);
    }

    uint32_t bound_stream_id() const noexcept {
        if (!is_open()) return 0u;
        return hdr_->bound_stream_id.load(std::memory_order_acquire);
    }

    // Updates this reader process's entry in `vcam_readers[0..3]` (called by LanVidVirtualCam.dll).
    void update_vcam_reader_state(uint8_t pin_state,
                                  uint8_t is_obs_process,
                                  uint64_t now_qpc_ns = 0ull,
                                  uint32_t override_pid = 0u) noexcept {
        if (!is_open()) return;
        const uint32_t pid = (override_pid != 0u) ? override_pid : shm_detail::self_pid();
        const uint64_t ts  = (now_qpc_ns != 0ull) ? now_qpc_ns : shm_detail::steady_now_ns();

        if (pin_state == kVCamPinClosed) {
            for (auto& e : hdr_->vcam_readers) {
                if (e.pid.load(std::memory_order_acquire) == pid) {
                    e.pin_state.store(kVCamPinClosed, std::memory_order_release);
                    e.last_pull_qpc_ns.store(0ull, std::memory_order_release);
                    e.is_obs_process.store(0u, std::memory_order_release);
                    uint32_t expected = pid;
                    (void)e.pid.compare_exchange_strong(expected, 0u, std::memory_order_acq_rel);
                }
            }
            return;
        }

        // Update existing entry for this PID
        for (auto& e : hdr_->vcam_readers) {
            if (e.pid.load(std::memory_order_acquire) == pid) {
                e.is_obs_process.store(is_obs_process ? 1u : 0u, std::memory_order_relaxed);
                if (pin_state == kVCamPinActivelyPulling) {
                    e.last_pull_qpc_ns.store(ts, std::memory_order_release);
                }
                e.pin_state.store(pin_state, std::memory_order_release);
                return;
            }
        }
        // Claim a free (or dead/stale) slot
        for (auto& e : hdr_->vcam_readers) {
            uint32_t cur = e.pid.load(std::memory_order_acquire);
            const bool reusable = (cur == 0u) ||
                                  (override_pid == 0u && !shm_detail::is_pid_alive(cur));
            if (reusable && e.pid.compare_exchange_strong(cur, pid, std::memory_order_acq_rel)) {
                e.is_obs_process.store(is_obs_process ? 1u : 0u, std::memory_order_relaxed);
                e.last_pull_qpc_ns.store((pin_state == kVCamPinActivelyPulling) ? ts : 0ull,
                                         std::memory_order_release);
                e.pin_state.store(pin_state, std::memory_order_release);
                return;
            }
        }
    }

    // Evaluates `vcam_readers[0..3]` for CTRL_VCAM tally arbitration:
    //   - External non-OBS reader actively pulling (<= 600 ms) -> 2 (LV_TALLY_PROGRAM)
    //   - Only obs64.exe/obs32.exe actively pulling (<= 600 ms) -> 0x82 (LV_TALLY_PROGRAM | LV_TALLY_VCAM_FLAG_OBS_ONLY)
    //   - No active reader within 600 ms -> 0 (LV_TALLY_STANDBY)
    uint8_t evaluate_vcam_tally_byte(uint64_t now_qpc_ns = 0ull, bool check_pid_alive = true) const noexcept {
        if (!is_open()) return 0u;
        const uint64_t now = (now_qpc_ns != 0ull) ? now_qpc_ns : shm_detail::steady_now_ns();
        bool any_external = false;
        bool any_obs = false;
        for (const auto& e : hdr_->vcam_readers) {
            const uint32_t pid = e.pid.load(std::memory_order_acquire);
            if (pid == 0u) continue;
            if (e.pin_state.load(std::memory_order_acquire) != kVCamPinActivelyPulling) continue;
            const uint64_t last_pull = e.last_pull_qpc_ns.load(std::memory_order_acquire);
            if (last_pull == 0ull) continue;
            if (now > last_pull && (now - last_pull) > kVCamPullTimeoutNs) continue;
            if (check_pid_alive && !shm_detail::is_pid_alive(pid)) continue;
            if (e.is_obs_process.load(std::memory_order_acquire) != 0u) {
                any_obs = true;
            } else {
                any_external = true;
            }
        }
        if (any_external) return 2u;
        if (any_obs) return static_cast<uint8_t>(2u | kVCamTallyObsOnlyFlag);
        return 0u;
    }

    // ---- Writer API (`LanVidMonitor.exe`) ----
    void update_writer_status(bool enabled,
                              bool stream_active,
                              uint32_t width,
                              uint32_t height,
                              uint32_t fps_num,
                              uint32_t fps_den,
                              const char* camera_name) noexcept {
        if (!is_open()) return;
        const uint64_t now_ns = shm_detail::steady_now_ns();
        hdr_->writer_pid.store(shm_detail::self_pid(), std::memory_order_relaxed);
        hdr_->vcam_enabled.store(enabled ? 1u : 0u, std::memory_order_relaxed);
        hdr_->stream_active.store(stream_active ? 1u : 0u, std::memory_order_relaxed);
        if (width >= 16u && width <= kVCamMaxWidth && height >= 16u && height <= kVCamMaxHeight) {
            hdr_->native_width.store(width & ~1u, std::memory_order_relaxed);
            hdr_->native_height.store(height & ~1u, std::memory_order_relaxed);
        }
        if (fps_num > 0u && fps_den > 0u) {
            hdr_->native_fps_num.store(fps_num, std::memory_order_relaxed);
            hdr_->native_fps_den.store(fps_den, std::memory_order_relaxed);
        }
        if (camera_name) {
            if (std::strncmp(hdr_->camera_name, camera_name, sizeof(hdr_->camera_name) - 1) != 0) {
                const uint64_t s0 = hdr_->name_seq.load(std::memory_order_relaxed);
                hdr_->name_seq.store(s0 + 1ull, std::memory_order_release);
                std::snprintf(hdr_->camera_name, sizeof(hdr_->camera_name), "%s", camera_name);
                hdr_->name_seq.store(s0 + 2ull, std::memory_order_release);
            }
        }
        hdr_->writer_heartbeat_ns.store(now_ns, std::memory_order_release);
    }

    void mark_writer_stopped() noexcept {
        if (!is_open()) return;
        hdr_->stream_active.store(0u, std::memory_order_relaxed);
        hdr_->writer_heartbeat_ns.store(0ull, std::memory_order_release);
    }

    // Returns number of live consumer processes (OBS, Zoom, Chrome, etc.) currently capturing this Virtual Camera.
    // Prunes dead PIDs and expires stale heartbeats (> 1.5 s) so crashed apps never leak active reader state.
    uint32_t active_reader_count() noexcept {
        if (!is_open()) return 0u;
        const uint64_t now_ns = shm_detail::steady_now_ns();
        const uint64_t hb     = hdr_->last_reader_heartbeat_ns.load(std::memory_order_acquire);
        if (hb != 0ull && now_ns > hb && (now_ns - hb) > kVCamReaderStaleNs) {
            for (auto& rp : hdr_->reader_pids) {
                rp.store(0u, std::memory_order_relaxed);
            }
            return 0u;
        }
        uint32_t count = 0u;
        for (auto& rp : hdr_->reader_pids) {
            const uint32_t p = rp.load(std::memory_order_acquire);
            if (p == 0u) continue;
            if (!shm_detail::is_pid_alive(p)) {
                uint32_t expected = p;
                (void)rp.compare_exchange_strong(expected, 0u, std::memory_order_acq_rel);
            } else {
                ++count;
            }
        }
        return count;
    }

    // Zero-lock direct write callback: writes straight into the next NV12 ring buffer slot without an intermediate copy!
    template <typename FillFn>
    bool publish_nv12_inplace(uint32_t width, uint32_t height, uint64_t timestamp_ns, FillFn&& fill_fn) noexcept {
        if (!is_open()) return false;
        width &= ~1u;
        height &= ~1u;
        if (width < 16u || width > kVCamMaxWidth || height < 16u || height > kVCamMaxHeight) return false;
        const size_t nv12_bytes = size_t(width) * size_t(height) * 3u / 2u;
        if (nv12_bytes > kVCamMaxNv12Bytes) return false;

        const uint64_t next_seq = hdr_->published_seq.load(std::memory_order_relaxed) + 1ull;
        const uint32_t ring_idx = static_cast<uint32_t>(next_seq % kVCamRingSlots);
        auto& slot              = hdr_->slots[ring_idx];

        // Mark slot in-progress (`frame_seq = 0`) before writing pixel bytes
        slot.frame_seq.store(0ull, std::memory_order_release);
        fill_fn(hdr_->pixel_data[ring_idx], nv12_bytes);

        slot.timestamp_ns = (timestamp_ns != 0ull) ? timestamp_ns : shm_detail::steady_now_ns();
        slot.width        = width;
        slot.height       = height;
        slot.nv12_bytes   = static_cast<uint32_t>(nv12_bytes);
        slot.flags        = 0u;
        slot.frame_seq.store(next_seq, std::memory_order_release);

        hdr_->writer_pid.store(shm_detail::self_pid(), std::memory_order_relaxed);
        hdr_->stream_active.store(1u, std::memory_order_relaxed);
        hdr_->native_width.store(width, std::memory_order_relaxed);
        hdr_->native_height.store(height, std::memory_order_relaxed);
        hdr_->writer_heartbeat_ns.store(shm_detail::steady_now_ns(), std::memory_order_relaxed);
        hdr_->latest_ring_idx.store(ring_idx, std::memory_order_release);
        hdr_->published_seq.store(next_seq, std::memory_order_release);

#if defined(_WIN32)
        if (frame_event_) ::SetEvent(frame_event_);
#endif
        return true;
    }

    bool publish_nv12_frame(const uint8_t* nv12_data,
                            uint32_t width,
                            uint32_t height,
                            uint64_t timestamp_ns = 0ull) noexcept {
        if (!nv12_data) return false;
        return publish_nv12_inplace(width, height, timestamp_ns, [&](uint8_t* dst, size_t nbytes) {
            std::memcpy(dst, nv12_data, nbytes);
        });
    }

    // ---- Reader API (`LanVidVirtualCam.dll` inside OBS / Zoom / Teams / Chrome) ----
    void register_reader() noexcept {
        if (!is_open()) return;
        const uint32_t pid = shm_detail::self_pid();
        hdr_->last_reader_heartbeat_ns.store(shm_detail::steady_now_ns(), std::memory_order_release);
        for (auto& rp : hdr_->reader_pids) {
            if (rp.load(std::memory_order_acquire) == pid) return;
        }
        for (auto& rp : hdr_->reader_pids) {
            uint32_t expected = 0u;
            if (rp.compare_exchange_strong(expected, pid, std::memory_order_acq_rel)) return;
        }
    }

    void heartbeat_reader() noexcept {
        if (!is_open()) return;
        register_reader();
    }

    void unregister_reader() noexcept {
        if (!is_open()) return;
        const uint32_t pid = shm_detail::self_pid();
        for (auto& rp : hdr_->reader_pids) {
            uint32_t expected = pid;
            (void)rp.compare_exchange_strong(expected, 0u, std::memory_order_acq_rel);
        }
    }

    bool is_writer_live() const noexcept {
        if (!is_open()) return false;
        if (hdr_->vcam_enabled.load(std::memory_order_acquire) == 0u) return false;
        if (hdr_->stream_active.load(std::memory_order_acquire) == 0u) return false;
        const uint64_t hb = hdr_->writer_heartbeat_ns.load(std::memory_order_acquire);
        if (hb == 0ull) return false;
        const uint64_t now_ns = shm_detail::steady_now_ns();
        return (now_ns <= hb) || ((now_ns - hb) <= kVCamWriterStaleNs);
    }

    // Copies out the newest clean NV12 frame into `out_nv12` (capacity >= kVCamMaxNv12Bytes).
    // Returns true if a valid live frame was read (even if same sequence as previous frame when pacing 60fps over 30fps source).
    bool read_latest_nv12(uint8_t* out_nv12,
                          uint32_t& out_width,
                          uint32_t& out_height,
                          uint64_t& out_seq,
                          uint64_t& out_ts_ns) const noexcept {
        if (!out_nv12 || !is_writer_live()) return false;
        for (int attempt = 0; attempt < 3; ++attempt) {
            const uint64_t seq = hdr_->published_seq.load(std::memory_order_acquire);
            if (seq == 0ull) return false;
            const uint32_t ridx = hdr_->latest_ring_idx.load(std::memory_order_acquire) % kVCamRingSlots;
            const auto& slot    = hdr_->slots[ridx];
            if (slot.frame_seq.load(std::memory_order_acquire) != seq) continue;

            const uint32_t w = slot.width;
            const uint32_t h = slot.height;
            const size_t nbytes = size_t(w) * size_t(h) * 3u / 2u;
            if (w < 16u || w > kVCamMaxWidth || h < 16u || h > kVCamMaxHeight || nbytes != slot.nv12_bytes) {
                return false;
            }
            const uint64_t ts = slot.timestamp_ns;
            std::memcpy(out_nv12, hdr_->pixel_data[ridx], nbytes);

            // Seqlock verification: ensure the writer did not wrap 3 slots and overwrite `ridx` during memcpy
            const uint64_t seq_after = hdr_->published_seq.load(std::memory_order_acquire);
            if (slot.frame_seq.load(std::memory_order_acquire) == seq &&
                (seq_after - seq) < kVCamRingSlots) {
                out_width  = w;
                out_height = h;
                out_seq    = seq;
                out_ts_ns  = ts;
                return true;
            }
        }
        return false;
    }

    void wait_for_frame(uint32_t timeout_ms) const noexcept {
#if defined(_WIN32)
        if (frame_event_) {
            (void)::WaitForSingleObject(frame_event_, timeout_ms);
        } else {
            ::Sleep(std::min<uint32_t>(timeout_ms, 4u));
        }
#else
        (void)timeout_ms;
#endif
    }

private:
    uint32_t       slot_idx_ = 0u;
    void*          view_     = nullptr;
    VCamShmLayout* hdr_      = nullptr;
#if defined(_WIN32)
    HANDLE mapping_     = nullptr;
    HANDLE frame_event_ = nullptr;
#else
    int  fd_                 = -1;
    bool created_posix_file_ = false;
    char posix_path_[192]{};
#endif
};

}  // namespace lvm::vcam
