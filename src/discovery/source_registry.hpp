#pragma once
// SourceRegistry: unified thread-safe registry of selectable LanVid video resources.

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "lanvid_monitor/monitor_types.h"

namespace lvm {

class SourceRegistry {
public:
    static constexpr uint64_t kDefaultOfflineTtlUs = 5'000'000ull;  // 5 seconds

    SourceRegistry() = default;
    ~SourceRegistry() = default;

    SourceRegistry(const SourceRegistry&) = delete;
    SourceRegistry& operator=(const SourceRegistry&) = delete;

    void clear();

    // Upserts a single observed source. Returns true if structural fields or online status changed.
    bool upsert(const LvmSourceInfo& info, uint64_t now_us);

    // Synchronizes a full batch of currently observed active sources and expires stale ones.
    // Returns true if the source list membership / online state / selection changed.
    bool sync_observed(const std::vector<LvmSourceInfo>& observed, uint64_t now_us,
                       uint64_t offline_ttl_us = kDefaultOfflineTtlUs);

    // Selects a source by ID (even if not yet observed — acts as preferred selection).
    // Returns true if the selected source_id changed.
    bool select(const std::string& source_id);

    // Pins and selects by sender IPv4 if present.
    bool select_by_ip(const std::string& sender_ip);

    void clear_selection();

    // Automatically selects preferred_id (if online) or first streaming/online source when
    // nothing is currently selected. Returns newly selected ID if selection changed.
    std::optional<std::string> maybe_auto_select(bool auto_select_enabled,
                                                 const std::string& preferred_id);

    std::vector<LvmSourceInfo> list() const;
    std::optional<LvmSourceInfo> find(const std::string& source_id) const;
    std::optional<LvmSourceInfo> selected() const;
    std::string selected_id() const;
    uint32_t online_count() const;

    static std::string build_qr_uri(const std::string& host_ip, uint16_t video_port,
                                    uint16_t tally_port, const std::string& device_name);

private:
    struct Entry {
        LvmSourceInfo info{};
        uint64_t last_seen_us = 0;
        uint64_t first_seen_us = 0;
    };

    mutable std::mutex mu_;
    std::unordered_map<std::string, Entry> entries_;
    std::string selected_id_;
    std::string pinned_ip_;
};

}  // namespace lvm
