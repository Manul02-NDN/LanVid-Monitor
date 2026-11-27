#pragma once
// Monitor FSM & SignalWatchdog: tracks lifecycle state, signal timeout detection,
// source switching timeout, and rate-limited IDR keyframe recovery requests.

#include <cstdint>
#include <mutex>
#include <string>

#include "lanvid_monitor/monitor_types.h"

namespace lvm {

struct WatchdogConfig {
    uint32_t signal_timeout_ms = 1500;
    uint32_t switch_timeout_ms = 2000;
    uint32_t idr_retry_interval_ms = 500;
};

struct WatchdogOutcome {
    bool state_changed = false;
    LvmState previous_state = LVM_STATE_STOPPED;
    LvmState current_state = LVM_STATE_STOPPED;
    bool signal_lost = false;
    bool signal_restored = false;
    bool request_idr = false;
};

class SignalWatchdog {
public:
    SignalWatchdog() = default;
    explicit SignalWatchdog(const WatchdogConfig& cfg);

    void configure(const WatchdogConfig& cfg);
    void reset();

    WatchdogOutcome set_starting(uint64_t now_us);
    WatchdogOutcome set_listening(uint64_t now_us);
    WatchdogOutcome set_stopped(uint64_t now_us);
    WatchdogOutcome set_error(uint64_t now_us);

    WatchdogOutcome begin_source_switch(const std::string& source_id, uint64_t now_us);
    WatchdogOutcome on_frame_received(const std::string& source_id, uint64_t now_us);
    WatchdogOutcome tick(uint64_t now_us);

    LvmState state() const;
    uint64_t signal_uptime_ms(uint64_t now_us) const;
    uint64_t idr_requests_count() const;

private:
    WatchdogOutcome transition_locked(LvmState next, uint64_t now_us);

    mutable std::mutex mu_;
    WatchdogConfig cfg_{};
    LvmState state_ = LVM_STATE_STOPPED;
    std::string active_source_id_;
    uint64_t state_enter_us_ = 0;
    uint64_t last_frame_us_ = 0;
    uint64_t stream_start_us_ = 0;
    uint64_t last_idr_req_us_ = 0;
    uint64_t idr_requests_ = 0;
};

}  // namespace lvm
