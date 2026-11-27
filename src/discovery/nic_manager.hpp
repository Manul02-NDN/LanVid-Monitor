#pragma once

#include <string>
#include <vector>

#include "lanvid_monitor/monitor_types.h"

namespace lvm {

class NicManager {
public:
    static std::vector<LvmNetInterface> list_interfaces(bool include_disconnected = false);
    static std::string resolve_advertised_ipv4(const std::string& bind_ip);
};

}  // namespace lvm
