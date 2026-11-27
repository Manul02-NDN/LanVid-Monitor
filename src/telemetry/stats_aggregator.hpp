#pragma once
// StatsAggregator: builds a unified LvmTelemetry snapshot from backend, watchdog, registry, and audio.

#include <cstdint>
#include <optional>
#include <string>

#include "lanvid_monitor/monitor_types.h"
#include "stream/stream_backend.hpp"

namespace lvm {

struct AudioTelemetryInput {
    bool output_active = false;
    bool muted = false;
    float volume = 1.0f;
    float peak_l_dbfs = -120.0f;
    float peak_r_dbfs = -120.0f;
};

class StatsAggregator {
public:
    static LvmTelemetry build(LvmState state, LvmMode mode, uint16_t video_port,
                              uint16_t tally_port, const std::optional<LvmSourceInfo>& selected,
                              const std::string& selected_id, const BackendTelemetry& bt,
                              const AudioTelemetryInput& audio, uint64_t delivered_frames,
                              uint32_t playout_delay_ms, bool playout_fixed,
                              uint32_t online_sources, uint64_t signal_uptime_ms,
                              uint64_t idr_requests);
};

}  // namespace lvm
