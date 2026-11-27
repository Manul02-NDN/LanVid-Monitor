#include "discovery/nic_manager.hpp"

#include <lanvid/lanvid_sdk.h>

#include "common/util.hpp"

namespace lvm {

std::vector<LvmNetInterface> NicManager::list_interfaces(bool include_disconnected) {
    LvNetInterfaceInfo raw[64]{};
    const int n = lv_net_list_interfaces_ex(raw, 64, include_disconnected ? 1 : 0, 0);
    std::vector<LvmNetInterface> out;
    if (n <= 0) return out;
    const int count = (n > 64) ? 64 : n;
    out.reserve(size_t(count));
    for (int i = 0; i < count; ++i) {
        LvmNetInterface dst{};
        detail::copy_cstr(dst.id, raw[i].id);
        detail::copy_cstr(dst.system_name, raw[i].system_name);
        detail::copy_cstr(dst.friendly_name, raw[i].friendly_name);
        detail::copy_cstr(dst.ipv4, raw[i].ipv4_address);
        detail::copy_cstr(dst.subnet_mask, raw[i].subnet_mask);
        detail::copy_cstr(dst.mac, raw[i].mac_address);
        dst.type = raw[i].type;
        dst.is_up = raw[i].is_up;
        dst.link_speed_mbps = raw[i].link_speed_mbps;
        dst.if_index = raw[i].if_index;
        out.push_back(dst);
    }
    return out;
}

std::string NicManager::resolve_advertised_ipv4(const std::string& bind_ip) {
    if (!bind_ip.empty() && bind_ip != "0.0.0.0" && bind_ip != "auto") {
        return bind_ip;
    }
    const auto ifaces = list_interfaces(false);
    // Prefer wired Ethernet / USB-Ethernet, then Wi-Fi, then any up non-virtual IPv4.
    for (uint8_t pref : {uint8_t(LVM_NET_IFACE_ETHERNET), uint8_t(LVM_NET_IFACE_USB_ETHERNET),
                         uint8_t(LVM_NET_IFACE_WIFI), uint8_t(LVM_NET_IFACE_OTHER)}) {
        for (const auto& iface : ifaces) {
            if (iface.is_up && iface.type == pref && iface.ipv4[0] != '\0') {
                return iface.ipv4;
            }
        }
    }
    for (const auto& iface : ifaces) {
        if (iface.is_up && iface.ipv4[0] != '\0') return iface.ipv4;
    }
    return "127.0.0.1";
}

}  // namespace lvm
