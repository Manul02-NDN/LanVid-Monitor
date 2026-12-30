#pragma once
// Dependency-free atomic JSON configuration store for macOS, Windows, and Linux (XDG).

#include <array>
#include <string>

#include "lanvid_monitor/monitor_types.h"

namespace lvm {

struct MonitorCameraPreset {
    LvmConfig config{};
    std::string view_mode = "solo"; // "solo", "grid2x2", "grid3x3"
    int solo_tile_index = 0;
    std::string snapshot_dir;
    std::array<std::string, 9> slot_pins{};
    std::array<bool, 9> vcam_enabled{};
};

class ConfigStore {
public:
    static std::string default_config_path();
    static bool load(const std::string& path, LvmConfig& out_cfg);
    static bool save(const std::string& path, const LvmConfig& cfg);

    static std::string serialize_json(const LvmConfig& cfg);
    static bool deserialize_json(const std::string& json, LvmConfig& out_cfg);

    static bool save_camera_preset(const std::string& utf8_path, const MonitorCameraPreset& preset);
    static bool load_camera_preset(const std::string& utf8_path, MonitorCameraPreset& out_preset);
};

}  // namespace lvm
