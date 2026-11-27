#include "discovery/lan_advertiser.hpp"

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

#include <lanvid/lanvid_sdk.h>

#include "common/util.hpp"

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace lvm {

namespace {

#if defined(_WIN32)
using RawSock = SOCKET;
constexpr RawSock kInvalidSock = INVALID_SOCKET;
void ensure_wsa() {
    static struct Once {
        Once() {
            WSADATA wd{};
            WSAStartup(MAKEWORD(2, 2), &wd);
        }
    } once;
    (void)once;
}
void close_sock(RawSock s) {
    if (s != INVALID_SOCKET) closesocket(s);
}
#else
using RawSock = int;
constexpr RawSock kInvalidSock = -1;
void ensure_wsa() {}
void close_sock(RawSock s) {
    if (s >= 0) ::close(s);
}
#endif

constexpr const char* kProbePrefix = "LVDS_PRB|";
constexpr const char* kRespPrefix = "LVDS_RSP|";

std::string sanitize_field(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        out.push_back((c == '|' || c == '\r' || c == '\n') ? '_' : c);
    }
    return out;
}

RawSock bind_discovery_socket(uint16_t port, const std::string& bind_ip) {
    if (port == 0) return kInvalidSock;
    RawSock s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == kInvalidSock) return kInvalidSock;

    int reuse = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
#if !defined(_WIN32) && defined(SO_REUSEPORT)
    setsockopt(s, SOL_SOCKET, SO_REUSEPORT, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
#endif

    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = INADDR_ANY;
    if (!bind_ip.empty() && bind_ip != "0.0.0.0" && bind_ip != "auto") {
        in_addr mif{};
        if (inet_pton(AF_INET, bind_ip.c_str(), &mif) == 1) {
            (void)setsockopt(s, IPPROTO_IP, IP_MULTICAST_IF, reinterpret_cast<const char*>(&mif),
                             sizeof(mif));
        }
    }
    sa.sin_port = htons(port);
    if (::bind(s, reinterpret_cast<const sockaddr*>(&sa), sizeof(sa)) != 0) {
        close_sock(s);
        return kInvalidSock;
    }
    return s;
}

}  // namespace

LanAdvertiser::~LanAdvertiser() {
    stop();
}

bool LanAdvertiser::start(uint16_t video_stream_port, const std::string& device_name,
                          uint16_t video_discovery_port, uint16_t legacy_discovery_port,
                          const std::string& bind_ip) {
    stop();
    ensure_wsa();

    std::vector<RawSock> sockets;
    if (video_discovery_port != 0) {
        RawSock s = bind_discovery_socket(video_discovery_port, bind_ip);
        if (s != kInvalidSock) sockets.push_back(s);
    }
    if (legacy_discovery_port != 0 && legacy_discovery_port != video_discovery_port) {
        RawSock s = bind_discovery_socket(legacy_discovery_port, bind_ip);
        if (s != kInvalidSock) sockets.push_back(s);
    }
    if (sockets.empty()) return false;

    const std::string clean_name =
        sanitize_field(device_name.empty() ? "LanVid Monitor" : device_name);
    const char* simd_raw = lv_get_cpu_simd_info();
    const std::string simd = sanitize_field((simd_raw && *simd_raw) ? simd_raw : "Scalar");
    const std::string resp_base = std::string(kRespPrefix) + std::to_string(video_stream_port) +
                                  "|" + detail::current_platform_os() + "|" + simd + "|" +
                                  clean_name + "|ROLE=video";

    stop_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);

    thread_ = std::thread([this, sockets = std::move(sockets), resp_base]() {
        char buf[512];
        while (!stop_.load(std::memory_order_acquire)) {
#if defined(_WIN32)
            fd_set readfds;
            FD_ZERO(&readfds);
            for (RawSock s : sockets) FD_SET(s, &readfds);
            timeval tv{};
            tv.tv_sec = 0;
            tv.tv_usec = 80000;
            const int ready = ::select(0, &readfds, nullptr, nullptr, &tv);
            if (ready <= 0) continue;
            for (RawSock s : sockets) {
                if (!FD_ISSET(s, &readfds)) continue;
                sockaddr_in peer{};
                int plen = sizeof(peer);
                const int n = int(::recvfrom(s, buf, int(sizeof(buf) - 1), 0,
                                             reinterpret_cast<sockaddr*>(&peer), &plen));
                if (n <= 0) continue;
                buf[n] = '\0';
                if (std::strncmp(buf, kProbePrefix, std::strlen(kProbePrefix)) != 0) continue;
                const std::string nonce = sanitize_field(buf + std::strlen(kProbePrefix));
                const std::string reply = resp_base + "|" + nonce;
                ::sendto(s, reply.data(), int(reply.size()), 0,
                         reinterpret_cast<const sockaddr*>(&peer), sizeof(peer));
            }
#else
            std::vector<pollfd> pfds;
            pfds.reserve(sockets.size());
            for (RawSock s : sockets) pfds.push_back({s, POLLIN, 0});
            const int ready = ::poll(pfds.data(), nfds_t(pfds.size()), 80);
            if (ready <= 0) continue;
            for (size_t i = 0; i < pfds.size(); ++i) {
                if (!(pfds[i].revents & POLLIN)) continue;
                sockaddr_in peer{};
                socklen_t plen = sizeof(peer);
                const int n = int(::recvfrom(sockets[i], buf, sizeof(buf) - 1, 0,
                                             reinterpret_cast<sockaddr*>(&peer), &plen));
                if (n <= 0) continue;
                buf[n] = '\0';
                if (std::strncmp(buf, kProbePrefix, std::strlen(kProbePrefix)) != 0) continue;
                const std::string nonce = sanitize_field(buf + std::strlen(kProbePrefix));
                const std::string reply = resp_base + "|" + nonce;
                ::sendto(sockets[i], reply.data(), reply.size(), 0,
                         reinterpret_cast<const sockaddr*>(&peer), sizeof(peer));
            }
#endif
        }
        for (RawSock s : sockets) close_sock(s);
        running_.store(false, std::memory_order_release);
    });

    return true;
}

void LanAdvertiser::stop() {
    stop_.store(true, std::memory_order_release);
    if (thread_.joinable()) thread_.join();
    running_.store(false, std::memory_order_release);
}

std::vector<LvmLanPeer> LanAdvertiser::scan_peers(int timeout_ms, uint16_t discovery_port) {
    LV_DiscoveredPeer raw[64]{};
    const int n = lv_discovery_scan_peers(timeout_ms, discovery_port, raw, 64);
    std::vector<LvmLanPeer> out;
    if (n <= 0) return out;
    const int count = std::min(n, 64);
    out.reserve(size_t(count));
    for (int i = 0; i < count; ++i) {
        LvmLanPeer p{};
        detail::copy_cstr(p.ip, raw[i].ip);
        p.port = raw[i].port;
        p.rtt_ms = raw[i].rtt_ms;
        detail::copy_cstr(p.name, raw[i].name);
        detail::copy_cstr(p.os, raw[i].os);
        detail::copy_cstr(p.simd, raw[i].simd);
        out.push_back(p);
    }
    return out;
}

}  // namespace lvm
