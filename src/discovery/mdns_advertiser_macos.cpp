#include "discovery/mdns_advertiser.hpp"

#include <atomic>
#include <dns_sd.h>
#include <poll.h>
#include <thread>

namespace lvm {

struct MdnsAdvertiser::Impl {
    DNSServiceRef ref = nullptr;
    std::atomic<bool> stop_flag{false};
    std::atomic<bool> running{false};
    std::thread thread;

    bool start(const std::string& name, uint16_t port,
               const std::vector<std::pair<std::string, std::string>>& txt,
               const std::string& type) {
        stop_all();

        TXTRecordRef txt_rec;
        TXTRecordCreate(&txt_rec, 0, nullptr);
        for (const auto& [k, v] : txt) {
            if (k.empty() || v.size() > 255) continue;
            TXTRecordSetValue(&txt_rec, k.c_str(), uint8_t(v.size()), v.data());
        }

        const DNSServiceErrorType err = DNSServiceRegister(
            &ref, 0, 0, name.empty() ? "LanVid Monitor" : name.c_str(), type.c_str(), nullptr,
            nullptr, htons(port), TXTRecordGetLength(&txt_rec), TXTRecordGetBytesPtr(&txt_rec),
            nullptr, nullptr);
        TXTRecordDeallocate(&txt_rec);
        if (err != kDNSServiceErr_NoError || !ref) {
            ref = nullptr;
            return false;
        }

        stop_flag.store(false, std::memory_order_release);
        running.store(true, std::memory_order_release);
        const int fd = DNSServiceRefSockFD(ref);
        thread = std::thread([this, fd]() {
            while (!stop_flag.load(std::memory_order_acquire)) {
                if (fd < 0) break;
                pollfd pfd{fd, POLLIN, 0};
                const int r = ::poll(&pfd, 1, 100);
                if (r > 0 && (pfd.revents & POLLIN)) {
                    if (DNSServiceProcessResult(ref) != kDNSServiceErr_NoError) {
                        break;
                    }
                }
            }
            running.store(false, std::memory_order_release);
        });
        return true;
    }

    void stop_all() {
        stop_flag.store(true, std::memory_order_release);
        if (thread.joinable()) thread.join();
        if (ref) {
            DNSServiceRefDeallocate(ref);
            ref = nullptr;
        }
        running.store(false, std::memory_order_release);
    }

    ~Impl() { stop_all(); }
};

MdnsAdvertiser::MdnsAdvertiser() : impl_(std::make_unique<Impl>()) {}
MdnsAdvertiser::~MdnsAdvertiser() = default;

bool MdnsAdvertiser::start(const std::string& instance_name, uint16_t port,
                           const std::vector<std::pair<std::string, std::string>>& txt_records,
                           const std::string& service_type) {
    return impl_->start(instance_name, port, txt_records, service_type);
}

void MdnsAdvertiser::stop() {
    impl_->stop_all();
}

bool MdnsAdvertiser::is_running() const noexcept {
    return impl_->running.load(std::memory_order_acquire);
}

}  // namespace lvm
