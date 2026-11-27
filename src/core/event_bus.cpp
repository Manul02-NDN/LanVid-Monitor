#include "core/event_bus.hpp"

#include "common/util.hpp"

namespace lvm {

void EventBus::set_callback(LvmEventCallback cb, void* user_data) {
    std::lock_guard<std::mutex> lk(mu_);
    cb_ = cb;
    ud_ = user_data;
}

void EventBus::clear_callback() {
    std::lock_guard<std::mutex> lk(mu_);
    cb_ = nullptr;
    ud_ = nullptr;
}

void EventBus::emit(LvmEventType type, LvmState state, LvmErrorCode error_code,
                    std::string_view source_id, std::string_view message) {
    LvmEvent ev{};
    ev.type = int32_t(type);
    ev.state = int32_t(state);
    ev.error_code = int32_t(error_code);
    ev.timestamp_us = detail::now_steady_us();
    detail::copy_cstr(ev.source_id, source_id);
    detail::copy_cstr(ev.message, message);

    LvmEventCallback cb = nullptr;
    void* ud = nullptr;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (queue_.size() >= kMaxQueuedEvents) {
            queue_.pop_front();
        }
        queue_.push_back(ev);
        cb = cb_;
        ud = ud_;
    }

    if (cb) {
        cb(&ev, ud);
    }
}

int EventBus::poll(LvmEvent& out_event) {
    std::lock_guard<std::mutex> lk(mu_);
    if (queue_.empty()) return 0;
    out_event = queue_.front();
    queue_.pop_front();
    return 1;
}

void EventBus::clear_queue() {
    std::lock_guard<std::mutex> lk(mu_);
    queue_.clear();
}

}  // namespace lvm
