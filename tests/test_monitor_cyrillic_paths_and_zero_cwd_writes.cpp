#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include <lanvid/fs_utf8.hpp>

#include "common/util.hpp"
#include "config/config_store.hpp"
#include "lanvid_monitor/monitor_c_api.h"

static bool check(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "FAIL: " << msg << "\n";
        return false;
    }
    return true;
}

int main() {
    namespace fs = std::filesystem;
    std::error_code ec;

    // 1. Deep Cyrillic folder test: "Тест_Монітор_ЇЄҐ\Студія_Камери_Ґанок\"
    const fs::path base = fs::temp_directory_path(ec) / lanvid::fs::utf8_to_path("Тест_Монітор_ЇЄҐ") /
                          lanvid::fs::utf8_to_path("Студія_Камери_Ґанок");
    fs::remove_all(base.parent_path(), ec);
    fs::create_directories(base, ec);
    if (!check(!ec && fs::exists(base, ec), "Created deep Cyrillic folder")) return 1;

    // 1a. ConfigStore save & load in Cyrillic path
    const std::string cfg_utf8 = lanvid::fs::path_to_utf8(base / lanvid::fs::utf8_to_path("конфіг_монітора.json"));
    LvmConfig orig{};
    lvm_config_default(&orig);
    orig.video_port = 5199;
    orig.audio_volume = 0.65f;
    std::snprintf(orig.device_name, sizeof(orig.device_name), "%s", "Студія_ЇЄҐ_1");

    if (!check(lvm::ConfigStore::save(cfg_utf8, orig), "ConfigStore::save to Cyrillic UTF-8 path")) return 1;
    if (!check(fs::exists(lanvid::fs::utf8_to_path(cfg_utf8), ec), "Saved config file exists on disk")) return 1;

    LvmConfig loaded{};
    lvm_config_default(&loaded);
    if (!check(lvm::ConfigStore::load(cfg_utf8, loaded), "ConfigStore::load from Cyrillic UTF-8 path")) return 1;
    if (!check(loaded.video_port == 5199 && std::strcmp(loaded.device_name, "Студія_ЇЄҐ_1") == 0,
               "ConfigStore roundtrip preserved Cyrillic device_name and video_port")) return 1;

    // 1b. Camera Preset (.lvmon) Round-Trip in deep Cyrillic folder
    const std::string preset_utf8 = lanvid::fs::path_to_utf8(base / lanvid::fs::utf8_to_path("Ефір_Камери_ЇЄҐ.lvmon"));
    lvm::MonitorCameraPreset p_out{};
    p_out.config = orig;
    p_out.view_mode = "grid2x2";
    p_out.solo_tile_index = 2;
    p_out.snapshot_dir = lanvid::fs::path_to_utf8(base);
    p_out.slot_pins[0] = "cam_ведучий_01";
    p_out.slot_pins[1] = "cam_гість_02";
    p_out.vcam_enabled[0] = true;
    p_out.vcam_enabled[1] = true;

    if (!check(lvm::ConfigStore::save_camera_preset(preset_utf8, p_out), "save_camera_preset (.lvmon) in Cyrillic path")) return 1;
    lvm::MonitorCameraPreset p_in{};
    lvm_config_default(&p_in.config);
    if (!check(lvm::ConfigStore::load_camera_preset(preset_utf8, p_in), "load_camera_preset (.lvmon) from Cyrillic path")) return 1;
    if (!check(p_in.view_mode == "grid2x2" && p_in.solo_tile_index == 2 &&
                   p_in.slot_pins[0] == "cam_ведучий_01" && p_in.slot_pins[1] == "cam_гість_02" &&
                   p_in.vcam_enabled[0] && p_in.vcam_enabled[1] &&
                   p_in.snapshot_dir == lanvid::fs::path_to_utf8(base) &&
                   p_in.config.video_port == 5199,
               "Camera preset (.lvmon) roundtrip preserved slots, vcam, view_mode & Cyrillic snapshot_dir")) return 1;

    // 1c. Snapshot PPM write into deep Cyrillic folder
    const std::string snap_utf8 = lanvid::fs::path_to_utf8(base / lanvid::fs::utf8_to_path("Знімок_Камера_ЇЄҐ.ppm"));
    std::vector<uint8_t> pixels(64u * 32u * 4u, 0x80u);
    if (!check(lvm::detail::write_ppm_p6(snap_utf8, pixels.data(), 64, 32, 64 * 4, LVM_PIXEL_BGRA8888),
               "write_ppm_p6 into deep Cyrillic folder")) return 1;
    if (!check(fs::exists(lanvid::fs::utf8_to_path(snap_utf8), ec) &&
                   fs::file_size(lanvid::fs::utf8_to_path(snap_utf8), ec) > 64u * 32u * 3u,
               "Cyrillic PPM snapshot file exists and is non-empty")) return 1;

    // 2. Verify default_config_path() points to LocalAppData\LanVid\LanVidMonitor\ and NEVER writes to CWD!
    const fs::path ro_cwd = fs::temp_directory_path(ec) / "lanvid_monitor_ro_cwd_test";
    fs::remove_all(ro_cwd, ec);
    fs::create_directories(ro_cwd, ec);
    const fs::path prev_cwd = fs::current_path(ec);
    fs::current_path(ro_cwd, ec);

    const std::string def_cfg = lvm::ConfigStore::default_config_path();
    if (!check(def_cfg.find("LanVidMonitor") != std::string::npos, "default_config_path uses LanVidMonitor")) return 1;
    if (!check(def_cfg.find("lanvid_monitor_ro_cwd_test") == std::string::npos,
               "default_config_path does NOT point into CWD")) return 1;

    int cwd_files = 0;
    for (const auto& entry : fs::directory_iterator(ro_cwd, ec)) {
        (void)entry;
        ++cwd_files;
    }
    fs::current_path(prev_cwd, ec);
    fs::remove_all(ro_cwd, ec);
    fs::remove_all(base.parent_path(), ec);
    if (!check(cwd_files == 0, "Zero files created in read-only CWD")) return 1;

    std::cout << "PASS: test_monitor_cyrillic_paths_and_zero_cwd_writes (config + .lvmon preset + PPM + 0 CWD writes)\n";
    return 0;
}
