#include "discovery/mdns_advertiser.hpp"

#include <atomic>
#include <windows.h>
#include <windns.h>

namespace lvm {

namespace {
std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), out.data(), n);
    return out;
}
}  // namespace

struct MdnsAdvertiser::Impl {
    PDNS_SERVICE_INSTANCE inst = nullptr;
    DNS_SERVICE_REGISTER_REQUEST req{};
    HANDLE idle_evt = nullptr;
    std::atomic<int> inflight{0};
    std::atomic<bool> running{false};

    Impl() { idle_evt = CreateEventW(nullptr, TRUE, TRUE, nullptr); }
    ~Impl() {
        stop_all();
        if (idle_evt) CloseHandle(idle_evt);
    }

    void begin_req() {
        inflight.fetch_add(1, std::memory_order_acq_rel);
        if (idle_evt) ResetEvent(idle_evt);
    }
    void end_req() {
        if (inflight.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            if (idle_evt) SetEvent(idle_evt);
        }
    }

    static VOID WINAPI on_register(DWORD /*status*/, PVOID ctx, PDNS_SERVICE_INSTANCE pInst) {
        auto* self = static_cast<Impl*>(ctx);
        if (pInst) DnsServiceFreeInstance(pInst);
        if (self) self->end_req();
    }

    bool start(const std::string& name, uint16_t port,
               const std::vector<std::pair<std::string, std::string>>& txt,
               const std::string& type) {
        stop_all();

        wchar_t host[256] = {};
        DWORD hlen = 255;
        GetComputerNameW(host, &hlen);

        const std::wstring w_inst =
            utf8_to_wide(name.empty() ? "LanVid Monitor" : name) + L"." + utf8_to_wide(type) + L".local";
        const std::wstring w_host = std::wstring(host) + L".local";

        std::vector<std::wstring> keys, vals;
        keys.reserve(txt.size());
        vals.reserve(txt.size());
        for (const auto& [k, v] : txt) {
            keys.push_back(utf8_to_wide(k));
            vals.push_back(utf8_to_wide(v));
        }
        std::vector<PCWSTR> kp, vp;
        kp.reserve(keys.size());
        vp.reserve(vals.size());
        for (size_t i = 0; i < keys.size(); ++i) {
            kp.push_back(keys[i].c_str());
            vp.push_back(vals[i].c_str());
        }

        inst = DnsServiceConstructInstance(
            w_inst.c_str(), w_host.c_str(), nullptr, nullptr, port, 0, 0, DWORD(kp.size()),
            kp.empty() ? nullptr : kp.data(), vp.empty() ? nullptr : vp.data());
        if (!inst) return false;

        req = {};
        req.Version = DNS_QUERY_REQUEST_VERSION1;
        req.InterfaceIndex = 0;
        req.pServiceInstance = inst;
        req.pRegisterCompletionCallback = &Impl::on_register;
        req.pQueryContext = this;
        req.unicastEnabled = FALSE;

        begin_req();
        const DWORD rc = DnsServiceRegister(&req, nullptr);
        if (rc != DNS_REQUEST_PENDING) {
            end_req();
            DnsServiceFreeInstance(inst);
            inst = nullptr;
            return false;
        }
        running.store(true, std::memory_order_release);
        return true;
    }

    void stop_all() {
        if (inst) {
            begin_req();
            if (DnsServiceDeRegister(&req, nullptr) != DNS_REQUEST_PENDING) {
                end_req();
            }
            if (idle_evt) WaitForSingleObject(idle_evt, 3000);
            DnsServiceFreeInstance(inst);
            inst = nullptr;
        }
        running.store(false, std::memory_order_release);
    }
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
