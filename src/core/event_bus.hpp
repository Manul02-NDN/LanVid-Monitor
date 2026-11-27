#pragma once
// Thread-safe event queue + optional push callback dispatcher for future frontend integration.

#include <cstddef>
#include <deque>
#include <mutex>
#include <string_view>

#include "lanvid_monitor/monitor_c_api.h"
#include "lanvid_monitor/monitor_types.h"

namespace lvm {

class EventBus {
public:
    static constexpr size_t kMaxQueuedEvents = 256;

    EventBus() = default;
    ~EventBus() = default;

    EventBus(const EventBus&) = delete;
    EventBus& operator=(const EventBus&) = delete;

    void set_callback(LvmEventCallback cb, void* user_data);
    void clear_callback();

    void emit(LvmEventType type, LvmState state, LvmErrorCode error_code,
              std::string_view source_id, std::string_view message);

    // Pops oldest queued event. Returns 1 if popped, 0 if empty.
    int poll(LvmEvent& out_event);

    void clear_queue();

private:
    std::mutex mu_;
    std::deque<LvmEvent> queue_;
    LvmEventCallback cb_ = nullptr;
    void* ud_ = nullptr;
};

}  // namespace lvm
