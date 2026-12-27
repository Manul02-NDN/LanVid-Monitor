#pragma once
// LanVid Virtual Camera — GPU D3D11 Compute Shader (`cs_bgra_to_nv12`) + Triple-Buffered Async
// Staging Exporter (`D3D11_MAP_FLAG_DO_NOT_WAIT`) for up to 9 simultaneous Virtual Cameras.
// Demand-gated: zero GPU/PCIe/CPU work when a Virtual Camera has 0 active reader applications.

#include <array>
#include <cstdint>
#include <string>

#include "app/video_texture.hpp"
#include "vcam/vcam_registry.hpp"
#include "vcam/vcam_shm.hpp"

#if defined(_WIN32)
struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11ComputeShader;
struct ID3D11Buffer;
struct ID3D11UnorderedAccessView;
struct ID3D11SamplerState;
#endif

namespace lvm::ui {

struct VCamSlotStatus {
    bool        driver_available = false;
    bool        enabled          = false;
    bool        registered_in_os = false;
    uint32_t    active_readers   = 0;     // >0 when OBS / Zoom / Teams / Chrome is actively capturing
    uint64_t    exported_frames  = 0;
    std::string friendly_name;            // e.g. "LanVid Cam 1 (Pixel 8 Pro)"
};

class VCamExportManager {
public:
    static constexpr size_t kSlots = lvm::vcam::kMaxVirtualCameras;  // 9

    VCamExportManager() = default;
    ~VCamExportManager() { shutdown(); }

    VCamExportManager(const VCamExportManager&) = delete;
    VCamExportManager& operator=(const VCamExportManager&) = delete;

    void init();
    void shutdown();

#if defined(_WIN32)
    void set_d3d11_context(ID3D11Device* dev, ID3D11DeviceContext* ctx);
#endif

    bool driver_available() const noexcept { return driver_available_; }

    // Enables or disables Virtual Camera `slot_idx` (0..8 -> LanVid Cam 1..9) and updates OS DirectShow registry.
    bool set_slot_enabled(size_t slot_idx, bool enabled, const std::string& camera_name = "");
    bool is_slot_enabled(size_t slot_idx) const noexcept;

    // Updates metadata & heartbeats at ~4..10 Hz; refreshes OS FriendlyName if assigned camera name changed.
    void sync_slot_metadata(size_t slot_idx,
                            bool stream_active,
                            int width,
                            int height,
                            float fps,
                            const std::string& camera_name,
                            uint32_t bound_stream_id = 0u);

    // Evaluates `vcam_readers[0..3]` for CTRL_VCAM tally arbitration (0=STBY, 2=External PGM, 0x82=OBS-only).
    uint8_t slot_vcam_tally_byte(size_t slot_idx, uint64_t now_qpc_ns = 0ull) const noexcept;

    // Exports a newly arrived GPU texture frame (only executes GPU CS + async staging if enabled && active_readers > 0).
    // ARCH-02B V3-06: propagates horizon-aligned `capture_ts_ns` (`capture_qpc_ns`) into VCam SHM.
    void maybe_export_d3d11_frame(size_t slot_idx, const VideoTexture& tex, uint64_t capture_ts_ns = 0ull);

    // CPU fallback frame export for non-D3D11 renderers (or headless tests).
    void maybe_export_cpu_frame(size_t slot_idx,
                                const uint8_t* pixels,
                                int width,
                                int height,
                                int stride,
                                bool is_rgba,
                                uint64_t frame_seq,
                                uint64_t capture_ts_ns = 0ull);

    VCamSlotStatus slot_status(size_t slot_idx) const;

private:
#if defined(_WIN32)
    bool ensure_compute_pipeline();
    void release_d3d11_resources();
#endif

    struct SlotState {
        bool                     enabled             = false;
        bool                     registered_in_os    = false;
        std::string              registered_cam_name;
        std::string              friendly_name;
        uint32_t                 active_readers      = 0;
        uint64_t                 last_submitted_seq  = 0;
        uint64_t                 exported_frames     = 0;
        lvm::vcam::VCamSharedBus bus;

#if defined(_WIN32)
        static constexpr size_t kStagingRing = 3;
        struct StagingSlot {
            ID3D11Buffer* buf          = nullptr;
            bool          pending      = false;
            uint32_t      width        = 0;
            uint32_t      height       = 0;
            uint64_t      timestamp_ns = 0;
        };
        ID3D11Buffer*                       uav_buf  = nullptr;
        ID3D11UnorderedAccessView*          uav_view = nullptr;
        std::array<StagingSlot, kStagingRing> staging{};
        size_t                              write_idx = 0;
        size_t                              read_idx  = 0;
#endif
    };

    bool                           initialized_      = false;
    bool                           driver_available_ = false;
    std::array<SlotState, kSlots>  slots_{};

#if defined(_WIN32)
    ID3D11Device*        d3d_dev_    = nullptr;
    ID3D11DeviceContext* d3d_ctx_    = nullptr;
    ID3D11ComputeShader* cs_nv12_    = nullptr;
    ID3D11Buffer*        cb_params_  = nullptr;
    ID3D11SamplerState*  linear_smp_ = nullptr;
#endif
};

}  // namespace lvm::ui
