#include <cstdio>

#include "stream/signal_watchdog.hpp"

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                         \
    do {                                                                                    \
        if (!(cond)) {                                                                      \
            std::fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++g_failures;                                                                   \
        }                                                                                   \
    } while (0)

}  // namespace

int main() {
    lvm::SignalWatchdog wd({1000, 1500, 400});
    CHECK(wd.state() == LVM_STATE_STOPPED);

    uint64_t t = 1'000'000ull;
    auto r = wd.set_starting(t);
    CHECK(r.state_changed && r.current_state == LVM_STATE_STARTING);

    r = wd.set_listening(t += 100'000ull);
    CHECK(r.state_changed && r.current_state == LVM_STATE_LISTENING);

    // First frame moves Listening -> Streaming
    r = wd.on_frame_received("slot:0", t += 100'000ull);
    CHECK(r.state_changed && r.current_state == LVM_STATE_STREAMING && !r.signal_restored);
    CHECK(wd.signal_uptime_ms(t + 500'000ull) == 500);

    // Frame from non-selected source must be ignored
    r = wd.on_frame_received("slot:1", t + 200'000ull);
    CHECK(!r.state_changed);

    // Timeout after 1000 ms moves Streaming -> SignalLost + requests IDR
    r = wd.tick(t + 1'050'000ull);
    CHECK(r.state_changed && r.current_state == LVM_STATE_SIGNAL_LOST && r.signal_lost);
    CHECK(r.request_idr);
    CHECK(wd.signal_uptime_ms(t + 1'100'000ull) == 0);

    // Resumed frame moves SignalLost -> Streaming + signal_restored
    t += 1'200'000ull;
    r = wd.on_frame_received("slot:0", t);
    CHECK(r.state_changed && r.current_state == LVM_STATE_STREAMING && r.signal_restored);

    // Source switch moves Streaming -> Switching + immediate IDR request
    t += 100'000ull;
    r = wd.begin_source_switch("slot:1", t);
    CHECK(r.state_changed && r.current_state == LVM_STATE_SWITCHING && r.request_idr);

    // Mid-switch retry IDR after 450 ms, still Switching
    r = wd.tick(t + 450'000ull);
    CHECK(!r.state_changed && r.request_idr && wd.state() == LVM_STATE_SWITCHING);

    // Switch timeout after 1500 ms -> SignalLost
    r = wd.tick(t + 1'600'000ull);
    CHECK(r.state_changed && r.current_state == LVM_STATE_SIGNAL_LOST && r.signal_lost);

    // Clean stop
    r = wd.set_stopped(t + 1'700'000ull);
    CHECK(r.state_changed && r.current_state == LVM_STATE_STOPPED);
    CHECK(wd.idr_requests_count() >= 3);

    if (g_failures == 0) {
        std::printf("[PASS] test_watchdog_fsm\n");
        return 0;
    }
    std::fprintf(stderr, "[FAIL] test_watchdog_fsm: %d failure(s)\n", g_failures);
    return 1;
}
