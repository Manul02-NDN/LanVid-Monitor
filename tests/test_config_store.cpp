#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>

#include "common/util.hpp"
#include "config/config_store.hpp"
#include "lanvid_monitor/monitor_c_api.h"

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
    CHECK(!lvm::ConfigStore::default_config_path().empty());

    LvmConfig orig{};
    lvm_config_default(&orig);
    orig.mode = LVM_MODE_DIRECT_RECEIVER;
    lvm::detail::copy_cstr(orig.bind_ip, "192.168.50.109");
    orig.video_port = 5111;
    orig.tally_port = 5122;
    orig.discovery_port_video = 5123;
    orig.discovery_port_legacy = 5199;
    orig.enable_discovery = 0;
    orig.enable_mdns = 0;
    orig.enable_tally_indicator = 1;
    lvm::detail::copy_cstr(orig.device_name, "Studio \"A\" \\ Main");
    orig.output_format = LVM_PIXEL_RGBA8888;
    orig.max_slots = 8;
    orig.conceal_mode = LVM_CONCEAL_GRAY;
    orig.playout_delay_ms = 50;
    orig.playout_fixed_mode = 0;
    orig.signal_timeout_ms = 2200;
    orig.switch_timeout_ms = 3000;
    orig.auto_select_first_source = 0;
    lvm::detail::copy_cstr(orig.preferred_source_id, "slot:2");
    lvm::detail::copy_cstr(orig.pinned_sender_ip, "192.168.50.60");
    orig.enable_audio_output = 0;
    orig.audio_target_ms = 18.5;
    orig.audio_volume = 0.75f;
    orig.audio_muted = 1;
    lvm::detail::copy_cstr(orig.audio_device_id, "BuiltInSpeakerDevice");

    namespace fs = std::filesystem;
    const fs::path tmp_path = fs::temp_directory_path() / "lanvid_monitor_test_cfg.json";
    std::error_code ec;
    fs::remove(tmp_path, ec);

    CHECK(lvm::ConfigStore::save(tmp_path.string(), orig));
    CHECK(fs::exists(tmp_path));

    LvmConfig loaded{};
    lvm_config_default(&loaded);
    CHECK(lvm::ConfigStore::load(tmp_path.string(), loaded));

    CHECK(loaded.mode == orig.mode);
    CHECK(std::strcmp(loaded.bind_ip, orig.bind_ip) == 0);
    CHECK(loaded.video_port == orig.video_port);
    CHECK(loaded.tally_port == orig.tally_port);
    CHECK(loaded.discovery_port_video == orig.discovery_port_video);
    CHECK(loaded.discovery_port_legacy == orig.discovery_port_legacy);
    CHECK(loaded.enable_discovery == orig.enable_discovery);
    CHECK(loaded.enable_mdns == orig.enable_mdns);
    CHECK(loaded.enable_tally_indicator == orig.enable_tally_indicator);
    CHECK(std::strcmp(loaded.device_name, orig.device_name) == 0);
    CHECK(loaded.output_format == orig.output_format);
    CHECK(loaded.max_slots == orig.max_slots);
    CHECK(loaded.conceal_mode == orig.conceal_mode);
    CHECK(loaded.playout_delay_ms == orig.playout_delay_ms);
    CHECK(loaded.playout_fixed_mode == orig.playout_fixed_mode);
    CHECK(loaded.signal_timeout_ms == orig.signal_timeout_ms);
    CHECK(loaded.switch_timeout_ms == orig.switch_timeout_ms);
    CHECK(loaded.auto_select_first_source == orig.auto_select_first_source);
    CHECK(std::strcmp(loaded.preferred_source_id, orig.preferred_source_id) == 0);
    CHECK(std::strcmp(loaded.pinned_sender_ip, orig.pinned_sender_ip) == 0);
    CHECK(loaded.enable_audio_output == orig.enable_audio_output);
    CHECK(std::fabs(loaded.audio_target_ms - orig.audio_target_ms) < 0.01);
    CHECK(std::fabs(loaded.audio_volume - orig.audio_volume) < 0.001f);
    CHECK(loaded.audio_muted == orig.audio_muted);
    CHECK(std::strcmp(loaded.audio_device_id, orig.audio_device_id) == 0);

    fs::remove(tmp_path, ec);

    // Hand-edited / externally generated config with \uXXXX escapes (Cyrillic + surrogate-pair emoji)
    // must decode to UTF-8 instead of silently dropping every non-ASCII character.
    {
        const fs::path esc_path = fs::temp_directory_path() / "lanvid_monitor_test_cfg_esc.json";
        if (FILE* f = std::fopen(esc_path.string().c_str(), "wb")) {
            std::fputs("{\"device_name\": \"\\u041c\\u043e\\u043d\\u0456\\u0442\\u043e\\u0440 \\ud83c\\udfa5\"}", f);
            std::fclose(f);
        }
        LvmConfig esc{};
        lvm_config_default(&esc);
        CHECK(lvm::ConfigStore::load(esc_path.string(), esc));
        CHECK(std::strcmp(esc.device_name, "Монітор \xF0\x9F\x8E\xA5") == 0);
        fs::remove(esc_path, ec);
    }

    if (g_failures == 0) {
        std::printf("[PASS] test_config_store\n");
        return 0;
    }
    std::fprintf(stderr, "[FAIL] test_config_store: %d failure(s)\n", g_failures);
    return 1;
}
