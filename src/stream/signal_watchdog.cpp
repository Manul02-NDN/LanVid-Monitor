#include "stream/signal_watchdog.hpp"

#include <algorithm>

namespace lvm {

SignalWatchdog::SignalWatchdog(const WatchdogConfig& cfg) {
    configure(cfg);
}

void SignalWatchdog::configure(const WatchdogConfig& cfg) {
    std::lock_guard<std::mutex> lk(mu_);
    cfg_.signal_timeout_ms = std::clamp<uint32_t>(cfg.signal_timeout_ms, 200, 30000);
    cfg_.switch_timeout_ms = std::clamp<uint32_t>(cfg.switch_timeout_ms, 200, 30000);
    cfg_.idr_retry_interval_ms = std::clamp<uint32_t>(cfg.idr_retry_interval_ms, 100, 10000);
}

void SignalWatchdog::reset() {
    std::lock_guard<std::mutex> lk(mu_);
    state_ = LVM_STATE_STOPPED;
    active_source_id_.clear();
    state_enter_us_ = 0;
    last_frame_us_ = 0;
    stream_start_us_ = 0;
    last_idr_req_us_ = 0;
    idr_requests_ = 0;
}

WatchdogOutcome SignalWatchdog::transition_locked(LvmState next, uint64_t now_us) {
    WatchdogOutcome out{};
    out.previous_state = state_;
    out.current_state = next;
    if (state_ != next) {
        out.state_changed = true;
        state_ = next;
        state_enter_us_ = now_us;
    }
    return out;
}

WatchdogOutcome SignalWatchdog::set_starting(uint64_t now_us) {
    std::lock_guard<std::mutex> lk(mu_);
    last_frame_us_ = 0;
    stream_start_us_ = 0;
    return transition_locked(LVM_STATE_STARTING, now_us);
}

WatchdogOutcome SignalWatchdog::set_listening(uint64_t now_us) {
    std::lock_guard<std::mutex> lk(mu_);
    last_frame_us_ = 0;
    stream_start_us_ = 0;
    return transition_locked(LVM_STATE_LISTENING, now_us);
}

WatchdogOutcome SignalWatchdog::set_stopped(uint64_t now_us) {
    std::lock_guard<std::mutex> lk(mu_);
    active_source_id_.clear();
    last_frame_us_ = 0;
    stream_start_us_ = 0;
    return transition_locked(LVM_STATE_STOPPED, now_us);
}

WatchdogOutcome SignalWatchdog::set_error(uint64_t now_us) {
    std::lock_guard<std::mutex> lk(mu_);
    stream_start_us_ = 0;
    return transition_locked(LVM_STATE_ERROR, now_us);
}

WatchdogOutcome SignalWatchdog::begin_source_switch(const std::string& source_id, uint64_t now_us) {
    std::lock_guard<std::mutex> lk(mu_);
    active_source_id_ = source_id;
    last_frame_us_ = 0;
    stream_start_us_ = 0;
    if (state_ == LVM_STATE_STOPPED || state_ == LVM_STATE_ERROR) {
        return {false, state_, state_, false, false, false};
    }
    auto out = transition_locked(LVM_STATE_SWITCHING, now_us);
    state_enter_us_ = now_us;  // always refresh switch deadline even if already Switching
    last_idr_req_us_ = now_us;
    ++idr_requests_;
    out.request_idr = true;
    return out;
}

WatchdogOutcome SignalWatchdog::on_frame_received(const std::string& source_id, uint64_t now_us) {
    std::lock_guard<std::mutex> lk(mu_);
    if (state_ == LVM_STATE_STOPPED || state_ == LVM_STATE_ERROR) {
        return {false, state_, state_, false, false, false};
    }
    if (!active_source_id_.empty() && !source_id.empty() && active_source_id_ != source_id) {
        return {false, state_, state_, false, false, false};
    }

    if (active_source_id_.empty() && !source_id.empty()) {
        active_source_id_ = source_id;
    }

    const LvmState prev = state_;
    last_frame_us_ = now_us;
    auto out = transition_locked(LVM_STATE_STREAMING, now_us);
    if (prev != LVM_STATE_STREAMING) {
        stream_start_us_ = now_us;
    }
    if (prev == LVM_STATE_SIGNAL_LOST) {
        out.signal_restored = true;
    }
    return out;
}

WatchdogOutcome SignalWatchdog::tick(uint64_t now_us) {
    std::lock_guard<std::mutex> lk(mu_);
    WatchdogOutcome out{};
    out.previous_state = state_;
    out.current_state = state_;

    const uint64_t sig_timeout_us = uint64_t(cfg_.signal_timeout_ms) * 1000ull;
    const uint64_t sw_timeout_us = uint64_t(cfg_.switch_timeout_ms) * 1000ull;
    const uint64_t idr_interval_us = uint64_t(cfg_.idr_retry_interval_ms) * 1000ull;

    if (state_ == LVM_STATE_STREAMING) {
        if (last_frame_us_ > 0 && now_us >= last_frame_us_ &&
            (now_us - last_frame_us_) >= sig_timeout_us) {
            out = transition_locked(LVM_STATE_SIGNAL_LOST, now_us);
            stream_start_us_ = 0;
            out.signal_lost = true;
            if (now_us >= last_idr_req_us_ && (now_us - last_idr_req_us_) >= idr_interval_us) {
                last_idr_req_us_ = now_us;
                ++idr_requests_;
                out.request_idr = true;
            }
        }
    } else if (state_ == LVM_STATE_SWITCHING) {
        if (now_us >= state_enter_us_ && (now_us - state_enter_us_) >= sw_timeout_us) {
            out = transition_locked(LVM_STATE_SIGNAL_LOST, now_us);
            out.signal_lost = true;
        }
        if (now_us >= last_idr_req_us_ && (now_us - last_idr_req_us_) >= idr_interval_us) {
            last_idr_req_us_ = now_us;
            ++idr_requests_;
            out.request_idr = true;
        }
    } else if (state_ == LVM_STATE_SIGNAL_LOST) {
        const uint64_t recovery_interval_us = std::max<uint64_t>(idr_interval_us * 2, 1000000ull);
        if (now_us >= last_idr_req_us_ && (now_us - last_idr_req_us_) >= recovery_interval_us) {
            last_idr_req_us_ = now_us;
            ++idr_requests_;
            out.request_idr = true;
        }
    }
    return out;
}

LvmState SignalWatchdog::state() const {
    std::lock_guard<std::mutex> lk(mu_);
    return state_;
}

uint64_t SignalWatchdog::signal_uptime_ms(uint64_t now_us) const {
    std::lock_guard<std::mutex> lk(mu_);
    if (state_ != LVM_STATE_STREAMING || stream_start_us_ == 0 || now_us < stream_start_us_) {
        return 0;
    }
    return (now_us - stream_start_us_) / 1000ull;
}

uint64_t SignalWatchdog::idr_requests_count() const {
    std::lock_guard<std::mutex> lk(mu_);
    return idr_requests_;
}

}  // namespace lvm
