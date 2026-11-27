#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "common/util.hpp"
#include "discovery/source_registry.hpp"

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                         \
    do {                                                                                    \
        if (!(cond)) {                                                                      \
            std::fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            ++g_failures;                                                                   \
        }                                                                                   \
    } while (0)

LvmSourceInfo make_source(const char* id, const char* ip, int slot, bool streaming) {
    LvmSourceInfo s{};
    lvm::detail::copy_cstr(s.source_id, id);
    lvm::detail::copy_cstr(s.label, id);
    lvm::detail::copy_cstr(s.sender_ip, ip);
    s.slot_index = slot;
    s.online = 1;
    s.streaming = streaming ? 1 : 0;
    s.width = 1920;
    s.height = 1080;
    return s;
}

}  // namespace

int main() {
    lvm::SourceRegistry reg;
    const uint64_t t0 = 1'000'000ull;

    std::vector<LvmSourceInfo> obs = {
        make_source("slot:1", "192.168.50.61", 1, true),
        make_source("slot:0", "192.168.50.60", 0, true),
    };
    CHECK(reg.sync_observed(obs, t0));
    CHECK(reg.online_count() == 2);

    // List should be sorted by slot_index (slot:0 before slot:1)
    auto list = reg.list();
    CHECK(list.size() == 2);
    CHECK(std::strcmp(list[0].source_id, "slot:0") == 0);
    CHECK(std::strcmp(list[1].source_id, "slot:1") == 0);

    // Auto-select picks preferred if present
    auto auto_sel = reg.maybe_auto_select(true, "slot:1");
    CHECK(auto_sel.has_value() && *auto_sel == "slot:1");
    CHECK(reg.selected_id() == "slot:1");

    // Switching manually updates is_selected flags cleanly
    CHECK(reg.select("slot:0"));
    auto sel = reg.selected();
    CHECK(sel.has_value() && std::strcmp(sel->source_id, "slot:0") == 0 && sel->is_selected == 1);

    // Expire slot:1 after TTL when no longer observed
    std::vector<LvmSourceInfo> only_zero = {make_source("slot:0", "192.168.50.60", 0, true)};
    CHECK(!reg.sync_observed(only_zero, t0 + 1'000'000ull, 5'000'000ull));  // still within TTL
    CHECK(reg.online_count() == 2);
    CHECK(reg.sync_observed(only_zero, t0 + 6'000'000ull, 5'000'000ull));   // expired
    CHECK(reg.online_count() == 1);

    auto s1 = reg.find("slot:1");
    CHECK(s1.has_value() && s1->online == 0 && s1->streaming == 0);

    // Pin by IP selects matching source
    reg.clear_selection();
    CHECK(reg.select_by_ip("192.168.50.60"));
    CHECK(reg.selected_id() == "slot:0");

    // QR URI encoding
    const std::string uri = lvm::SourceRegistry::build_qr_uri("192.168.50.109", 5006, 5022, "Studio Mac");
    CHECK(uri == "lanvid://connect?host=192.168.50.109&vport=5006&tport=5022&name=Studio%20Mac");

    if (g_failures == 0) {
        std::printf("[PASS] test_source_registry\n");
        return 0;
    }
    std::fprintf(stderr, "[FAIL] test_source_registry: %d failure(s)\n", g_failures);
    return 1;
}
