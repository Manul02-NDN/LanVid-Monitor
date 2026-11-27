#include "discovery/mdns_advertiser.hpp"

#include <atomic>
#include <dlfcn.h>

namespace lvm {

namespace {

// Minimal ABI-compatible Avahi C declarations loaded dynamically via dlopen so Linux builds
// have zero hard dev-package dependencies and degrade gracefully on headless/CI hosts.
struct AvahiPoll;
struct AvahiThreadedPoll;
struct AvahiClient;
struct AvahiEntryGroup;
struct AvahiStringList;

constexpr int kAvahiClientRunning = 2;
constexpr int kAvahiClientNoFail = 1 << 1;
constexpr int kAvahiIfUnspec = -1;
constexpr int kAvahiProtoUnspec = -1;

using FnAvahiThreadedPollNew = AvahiThreadedPoll* (*)();
using FnAvahiThreadedPollFree = void (*)(AvahiThreadedPoll*);
using FnAvahiThreadedPollGet = const AvahiPoll* (*)(AvahiThreadedPoll*);
using FnAvahiThreadedPollStart = int (*)(AvahiThreadedPoll*);
using FnAvahiThreadedPollStop = int (*)(AvahiThreadedPoll*);
using FnAvahiClientCallback = void (*)(AvahiClient*, int, void*);
using FnAvahiClientNew = AvahiClient* (*)(const AvahiPoll*, int, FnAvahiClientCallback, void*, int*);
using FnAvahiClientFree = void (*)(AvahiClient*);
using FnAvahiEntryGroupCallback = void (*)(AvahiEntryGroup*, int, void*);
using FnAvahiEntryGroupNew = AvahiEntryGroup* (*)(AvahiClient*, FnAvahiEntryGroupCallback, void*);
using FnAvahiEntryGroupFree = int (*)(AvahiEntryGroup*);
using FnAvahiEntryGroupIsEmpty = int (*)(AvahiEntryGroup*);
using FnAvahiEntryGroupAddServiceStrlst = int (*)(AvahiEntryGroup*, int, int, int, const char*,
                                                  const char*, const char*, const char*, uint16_t,
                                                  AvahiStringList*);
using FnAvahiEntryGroupCommit = int (*)(AvahiEntryGroup*);
using FnAvahiStringListAdd = AvahiStringList* (*)(AvahiStringList*, const char*);
using FnAvahiStringListFree = void (*)(AvahiStringList*);

struct AvahiApi {
    void* lib_common = nullptr;
    void* lib_client = nullptr;

    FnAvahiThreadedPollNew threaded_poll_new = nullptr;
    FnAvahiThreadedPollFree threaded_poll_free = nullptr;
    FnAvahiThreadedPollGet threaded_poll_get = nullptr;
    FnAvahiThreadedPollStart threaded_poll_start = nullptr;
    FnAvahiThreadedPollStop threaded_poll_stop = nullptr;
    FnAvahiClientNew client_new = nullptr;
    FnAvahiClientFree client_free = nullptr;
    FnAvahiEntryGroupNew group_new = nullptr;
    FnAvahiEntryGroupFree group_free = nullptr;
    FnAvahiEntryGroupIsEmpty group_is_empty = nullptr;
    FnAvahiEntryGroupAddServiceStrlst group_add_service = nullptr;
    FnAvahiEntryGroupCommit group_commit = nullptr;
    FnAvahiStringListAdd strlst_add = nullptr;
    FnAvahiStringListFree strlst_free = nullptr;

    bool load() {
        if (lib_client && lib_common) return true;
        lib_common = dlopen("libavahi-common.so.3", RTLD_LAZY | RTLD_LOCAL);
        lib_client = dlopen("libavahi-client.so.3", RTLD_LAZY | RTLD_LOCAL);
        if (!lib_common || !lib_client) {
            unload();
            return false;
        }
        auto load_sym = [](void* lib, const char* name, auto& fn) -> bool {
            fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(dlsym(lib, name));
            return fn != nullptr;
        };
        const bool ok =
            load_sym(lib_common, "avahi_threaded_poll_new", threaded_poll_new) &&
            load_sym(lib_common, "avahi_threaded_poll_free", threaded_poll_free) &&
            load_sym(lib_common, "avahi_threaded_poll_get", threaded_poll_get) &&
            load_sym(lib_common, "avahi_threaded_poll_start", threaded_poll_start) &&
            load_sym(lib_common, "avahi_threaded_poll_stop", threaded_poll_stop) &&
            load_sym(lib_common, "avahi_string_list_add", strlst_add) &&
            load_sym(lib_common, "avahi_string_list_free", strlst_free) &&
            load_sym(lib_client, "avahi_client_new", client_new) &&
            load_sym(lib_client, "avahi_client_free", client_free) &&
            load_sym(lib_client, "avahi_entry_group_new", group_new) &&
            load_sym(lib_client, "avahi_entry_group_free", group_free) &&
            load_sym(lib_client, "avahi_entry_group_is_empty", group_is_empty) &&
            load_sym(lib_client, "avahi_entry_group_add_service_strlst", group_add_service) &&
            load_sym(lib_client, "avahi_entry_group_commit", group_commit);
        if (!ok) unload();
        return ok;
    }

    void unload() {
        if (lib_client) {
            dlclose(lib_client);
            lib_client = nullptr;
        }
        if (lib_common) {
            dlclose(lib_common);
            lib_common = nullptr;
        }
    }

    ~AvahiApi() { unload(); }
};

}  // namespace

struct MdnsAdvertiser::Impl {
    AvahiApi api;
    AvahiThreadedPoll* poll = nullptr;
    AvahiClient* client = nullptr;
    AvahiEntryGroup* group = nullptr;
    std::string instance_name;
    std::string service_type;
    uint16_t port = 0;
    std::vector<std::pair<std::string, std::string>> txt;
    std::atomic<bool> running{false};

    static void on_group(AvahiEntryGroup*, int, void*) {}

    static void on_client(AvahiClient* c, int state, void* ud) {
        auto* self = static_cast<Impl*>(ud);
        if (!self || !c) return;
        if (state == kAvahiClientRunning) {
            if (!self->group) {
                self->group = self->api.group_new(c, &Impl::on_group, self);
            }
            if (self->group && self->api.group_is_empty(self->group)) {
                AvahiStringList* list = nullptr;
                for (const auto& [k, v] : self->txt) {
                    const std::string pair = k + "=" + v;
                    list = self->api.strlst_add(list, pair.c_str());
                }
                const int rc = self->api.group_add_service(
                    self->group, kAvahiIfUnspec, kAvahiProtoUnspec, 0, self->instance_name.c_str(),
                    self->service_type.c_str(), nullptr, nullptr, self->port, list);
                if (list) self->api.strlst_free(list);
                if (rc >= 0 && self->api.group_commit(self->group) >= 0) {
                    self->running.store(true, std::memory_order_release);
                }
            }
        }
    }

    bool start(const std::string& name, uint16_t p,
               const std::vector<std::pair<std::string, std::string>>& records,
               const std::string& type) {
        stop_all();
        if (!api.load()) return false;

        instance_name = name.empty() ? "LanVid Monitor" : name;
        service_type = type;
        port = p;
        txt = records;

        poll = api.threaded_poll_new();
        if (!poll) return false;

        int err = 0;
        client = api.client_new(api.threaded_poll_get(poll), kAvahiClientNoFail, &Impl::on_client,
                                this, &err);
        if (!client) {
            api.threaded_poll_free(poll);
            poll = nullptr;
            return false;
        }
        if (api.threaded_poll_start(poll) < 0) {
            api.client_free(client);
            client = nullptr;
            api.threaded_poll_free(poll);
            poll = nullptr;
            return false;
        }
        return true;
    }

    void stop_all() {
        if (poll) {
            api.threaded_poll_stop(poll);
        }
        if (group) {
            api.group_free(group);
            group = nullptr;
        }
        if (client) {
            api.client_free(client);
            client = nullptr;
        }
        if (poll) {
            api.threaded_poll_free(poll);
            poll = nullptr;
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
