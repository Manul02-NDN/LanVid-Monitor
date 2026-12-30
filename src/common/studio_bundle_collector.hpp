#pragma once
// Sovereign 1-Click Studio Diagnostics Bundle Collector (`studio_bundle.lvdiag`)
// Collects local Flight Recorder snapshot + LVSP 0x5F peer snapshots + ChronoOS :8080 HTTP
// diagnostics exports into a single privacy-sanitized JSON bundle (`LVDIAG_STUDIO_BUNDLE_V1`).

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <lanvid/fs_utf8.hpp>
#include <sstream>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <lanvid/lanvid_sdk.h>
#include "common/lv_diag_flight_recorder.h"

namespace lvm::diag {

struct StudioPeerTarget {
    std::string role;       // e.g. "camera", "chronoos", "peer"
    std::string label;      // Friendly node name (sanitized on output)
    std::string host;       // IPv4/host to query (never written raw to bundle)
    uint16_t    port = 0;   // LVSP TCP port (5029..5037) or ChronoOS HTTP port (8080)
    bool        is_http = false;
};

struct StudioBundleResult {
    bool        ok = false;
    std::string output_path;
    size_t      nodes_collected = 0;
    size_t      peers_queried   = 0;
};

namespace detail {

inline std::string sanitize_copy(const std::string& raw) {
    if (raw.empty()) return {};
    std::vector<char> buf(raw.size() * 2u + 64u, '\0');
    lv_diag_sanitize_text(raw.c_str(), buf.data(), buf.size());
    return std::string(buf.data());
}

inline std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8u);
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (c < 0x20u) {
                    char hex[8];
                    std::snprintf(hex, sizeof(hex), "\\u%04x", unsigned(c));
                    out += hex;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

inline std::string read_file_text(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) return {};
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

// Standalone pure-Winsock/POSIX HTTP GET with short connect/read timeout (zero third-party HTTP deps).
inline bool http_get_json_body(const std::string& host, uint16_t port, const char* path,
                               int timeout_ms, std::string& out_body) {
    out_body.clear();
    if (host.empty() || port == 0u || !path) return false;

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (::inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1) return false;

#if defined(_WIN32)
    SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return false;
    u_long nb = 1;
    (void)::ioctlsocket(s, FIONBIO, &nb);
    (void)::connect(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
    fd_set wfds;
    FD_ZERO(&wfds);
    FD_SET(s, &wfds);
    timeval tv{};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    const int sel = ::select(0, nullptr, &wfds, nullptr, &tv);
    if (sel <= 0) {
        ::closesocket(s);
        return false;
    }
    int so_err = 0;
    int so_len = sizeof(so_err);
    if (::getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&so_err), &so_len) != 0 || so_err != 0) {
        ::closesocket(s);
        return false;
    }
    nb = 0;
    (void)::ioctlsocket(s, FIONBIO, &nb);
    const DWORD to = static_cast<DWORD>(timeout_ms);
    (void)::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&to), sizeof(to));
    (void)::setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&to), sizeof(to));
#else
    const int s = ::socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return false;
    const int fl = ::fcntl(s, F_GETFL, 0);
    (void)::fcntl(s, F_SETFL, fl | O_NONBLOCK);
    (void)::connect(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
    fd_set wfds;
    FD_ZERO(&wfds);
    FD_SET(s, &wfds);
    timeval tv{};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    const int sel = ::select(s + 1, nullptr, &wfds, nullptr, &tv);
    if (sel <= 0) {
        (void)::close(s);
        return false;
    }
    int so_err = 0;
    socklen_t so_len = sizeof(so_err);
    if (::getsockopt(s, SOL_SOCKET, SO_ERROR, &so_err, &so_len) != 0 || so_err != 0) {
        (void)::close(s);
        return false;
    }
    (void)::fcntl(s, F_SETFL, fl);
    timeval rtv{};
    rtv.tv_sec = timeout_ms / 1000;
    rtv.tv_usec = (timeout_ms % 1000) * 1000;
    (void)::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &rtv, sizeof(rtv));
    (void)::setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &rtv, sizeof(rtv));
#endif

    std::string req = "GET ";
    req += path;
    req += " HTTP/1.1\r\nHost: ";
    req += host;
    req += "\r\nConnection: close\r\n\r\n";

    const int sent = static_cast<int>(::send(s, req.data(), static_cast<int>(req.size()), 0));
    std::string resp;
    if (sent > 0) {
        char buf[4096];
        while (resp.size() < 2u * 1024u * 1024u) {
            const int n = static_cast<int>(::recv(s, buf, sizeof(buf), 0));
            if (n <= 0) break;
            resp.append(buf, static_cast<size_t>(n));
        }
    }
#if defined(_WIN32)
    ::closesocket(s);
#else
    (void)::close(s);
#endif
    const size_t sep = resp.find("\r\n\r\n");
    if (sep == std::string::npos) return false;
    if (resp.find("200") == std::string::npos || resp.find("200") > resp.find("\r\n")) return false;
    out_body = resp.substr(sep + 4u);
    return !out_body.empty();
}

}  // namespace detail

inline StudioBundleResult collect_studio_bundle(const std::string& output_path,
                                                const std::string& local_role,
                                                const std::vector<StudioPeerTarget>& peers) {
    StudioBundleResult res{};
    res.output_path = output_path;

    struct NodeSnapshot {
        std::string role;
        std::string label;
        std::string transport;
        std::string raw_json;
    };
    std::vector<NodeSnapshot> nodes;

    // 1. Export local Flight Recorder snapshot via temporary path
    {
        std::error_code ec;
        const std::filesystem::path out_p = lanvid::fs::utf8_to_path(output_path);
        const std::filesystem::path tmp = out_p.parent_path() / L"_lvdiag_local_tmp.lvdiag";
        if (lv_diag_export_report(lanvid::fs::path_to_utf8(tmp).c_str(), nullptr) != 0) {
            std::string local_json = detail::read_file_text(tmp);
            (void)std::filesystem::remove(tmp, ec);
            if (!local_json.empty()) {
                nodes.push_back({local_role, local_role, "local", std::move(local_json)});
            }
        }
    }

    // 2. Query remote peers (LVSP 0x5F TCP + ChronoOS HTTP :8080)
    for (const auto& p : peers) {
        if (p.host.empty() || p.port == 0u) continue;
        ++res.peers_queried;
        if (p.is_http) {
            std::string body;
            if (detail::http_get_json_body(p.host, p.port, "/api/v1/system/diagnostics/export", 350, body)) {
                nodes.push_back({p.role, p.label, "http_8080", std::move(body)});
            }
        } else {
            char* peer_json = nullptr;
            if (lv_diag_pull_peer_snapshot(p.host.c_str(), p.port, &peer_json) == LV_OK && peer_json) {
                std::string s(peer_json);
                lv_free_string(peer_json);
                if (!s.empty()) {
                    nodes.push_back({p.role, p.label, "lvsp_0x5f", std::move(s)});
                }
            }
        }
    }

    // 3. Assemble sanitized studio_bundle.lvdiag JSON
    std::ostringstream oss;
    oss << "{\n";
    oss << "  \"format\": \"LVDIAG_STUDIO_BUNDLE_V1\",\n";
    oss << "  \"collector\": \"" << detail::json_escape(detail::sanitize_copy(local_role)) << "\",\n";
    oss << "  \"node_count\": " << nodes.size() << ",\n";
    oss << "  \"nodes\": [\n";
    for (size_t i = 0; i < nodes.size(); ++i) {
        const auto& n = nodes[i];
        const std::string clean_payload = detail::sanitize_copy(n.raw_json);
        const bool looks_json_obj = (!clean_payload.empty() && clean_payload.front() == '{');
        oss << "    {\n";
        oss << "      \"role\": \"" << detail::json_escape(detail::sanitize_copy(n.role)) << "\",\n";
        oss << "      \"label\": \"" << detail::json_escape(detail::sanitize_copy(n.label)) << "\",\n";
        oss << "      \"transport\": \"" << detail::json_escape(n.transport) << "\",\n";
        if (looks_json_obj) {
            oss << "      \"snapshot\": " << clean_payload << "\n";
        } else {
            oss << "      \"snapshot_text\": \"" << detail::json_escape(clean_payload) << "\"\n";
        }
        oss << "    }" << ((i + 1u < nodes.size()) ? "," : "") << "\n";
    }
    oss << "  ]\n";
    oss << "}\n";

    // Final defense-in-depth sanitization pass over the entire bundle before writing to disk
    const std::string final_clean = detail::sanitize_copy(oss.str());
    std::ofstream ofs = lanvid::fs::open_ofstream_utf8(output_path, std::ios::binary | std::ios::trunc);
    if (!ofs) return res;
    ofs.write(final_clean.data(), static_cast<std::streamsize>(final_clean.size()));
    ofs.close();

    res.ok = true;
    res.nodes_collected = nodes.size();
    return res;
}

}  // namespace lvm::diag
