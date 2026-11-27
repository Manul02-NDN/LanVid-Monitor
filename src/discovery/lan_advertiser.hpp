#pragma once
// Dual-port LanVid UDP discovery responder (:5023 role=video + :5099 legacy) and LAN scanner.

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

#include "lanvid_monitor/monitor_types.h"

namespace lvm {

class LanAdvertiser {
public:
    LanAdvertiser() = default;
    ~LanAdvertiser();

    LanAdvertiser(const LanAdvertiser&) = delete;
    LanAdvertiser& operator=(const LanAdvertiser&) = delete;

    // Responds to LanVid LVDS_PRB probes on `video_discovery_port` (e.g. 5023) and
    // `legacy_discovery_port` (e.g. 5099), advertising `video_stream_port` with ROLE=video.
    bool start(uint16_t video_stream_port, const std::string& device_name,
               uint16_t video_discovery_port = 5023, uint16_t legacy_discovery_port = 5099,
               const std::string& bind_ip = "0.0.0.0");
    void stop();
    bool is_running() const noexcept { return running_.load(std::memory_order_acquire); }

    static std::vector<LvmLanPeer> scan_peers(int timeout_ms = 350, uint16_t discovery_port = 0);

private:
    std::atomic<bool> stop_{false};
    std::atomic<bool> running_{false};
    std::thread thread_;
};

}  // namespace lvm
