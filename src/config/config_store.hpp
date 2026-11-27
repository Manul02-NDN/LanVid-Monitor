#pragma once
// Dependency-free atomic JSON configuration store for macOS, Windows, and Linux (XDG).

#include <string>

#include "lanvid_monitor/monitor_types.h"

namespace lvm {

class ConfigStore {
public:
    static std::string default_config_path();
    static bool load(const std::string& path, LvmConfig& out_cfg);
    static bool save(const std::string& path, const LvmConfig& cfg);

    static std::string serialize_json(const LvmConfig& cfg);
    static bool deserialize_json(const std::string& json, LvmConfig& out_cfg);
};

}  // namespace lvm
