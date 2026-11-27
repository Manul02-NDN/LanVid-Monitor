#include "discovery/source_registry.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <unordered_set>

#include "common/util.hpp"

namespace lvm {

namespace {

std::string url_encode(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(char(c));
        } else {
            char buf[4];
            std::snprintf(buf, sizeof(buf), "%%%02X", unsigned(c));
            out += buf;
        }
    }
    return out;
}

bool source_structurally_equal(const LvmSourceInfo& a, const LvmSourceInfo& b) {
    return std::strcmp(a.label, b.label) == 0 && std::strcmp(a.source_name, b.source_name) == 0 &&
           std::strcmp(a.sender_ip, b.sender_ip) == 0 && a.slot_index == b.slot_index &&
           a.camera_id == b.camera_id && a.online == b.online && a.streaming == b.streaming &&
           a.width == b.width && a.height == b.height && std::strcmp(a.codec, b.codec) == 0;
}

}  // namespace

void SourceRegistry::clear() {
    std::lock_guard<std::mutex> lk(mu_);
    entries_.clear();
    selected_id_.clear();
    pinned_ip_.clear();
}

bool SourceRegistry::upsert(const LvmSourceInfo& info, uint64_t now_us) {
    if (info.source_id[0] == '\0') return false;
    std::lock_guard<std::mutex> lk(mu_);
    const std::string key(info.source_id);
    auto it = entries_.find(key);
    bool changed = false;
    if (it == entries_.end()) {
        Entry e{};
        e.info = info;
        e.info.is_selected = (selected_id_ == key) ? 1 : 0;
        e.first_seen_us = now_us;
        e.last_seen_us = now_us;
        entries_.emplace(key, e);
        changed = true;
    } else {
        if (!source_structurally_equal(it->second.info, info)) {
            changed = true;
        }
        it->second.info = info;
        it->second.info.is_selected = (selected_id_ == key) ? 1 : 0;
        it->second.last_seen_us = now_us;
    }
    return changed;
}

bool SourceRegistry::sync_observed(const std::vector<LvmSourceInfo>& observed, uint64_t now_us,
                                   uint64_t offline_ttl_us) {
    std::lock_guard<std::mutex> lk(mu_);
    bool changed = false;
    std::unordered_set<std::string> seen_now;
    seen_now.reserve(observed.size());

    for (const auto& info : observed) {
        if (info.source_id[0] == '\0') continue;
        const std::string key(info.source_id);
        seen_now.insert(key);

        auto it = entries_.find(key);
        if (it == entries_.end()) {
            Entry e{};
            e.info = info;
            e.info.online = 1;
            e.info.is_selected = (selected_id_ == key) ? 1 : 0;
            e.first_seen_us = now_us;
            e.last_seen_us = now_us;
            entries_.emplace(key, e);
            changed = true;
        } else {
            LvmSourceInfo updated = info;
            updated.online = 1;
            updated.is_selected = (selected_id_ == key) ? 1 : 0;
            if (!source_structurally_equal(it->second.info, updated)) {
                changed = true;
            }
            it->second.info = updated;
            it->second.last_seen_us = now_us;
        }
    }

    for (auto& [key, entry] : entries_) {
        if (seen_now.count(key) > 0) continue;
        const bool expired = (now_us >= entry.last_seen_us) &&
                             ((now_us - entry.last_seen_us) >= offline_ttl_us);
        if (expired && (entry.info.online != 0 || entry.info.streaming != 0)) {
            entry.info.online = 0;
            entry.info.streaming = 0;
            entry.info.fps = 0.0;
            entry.info.bitrate_mbps = 0.0;
            changed = true;
        }
    }
    return changed;
}

bool SourceRegistry::select(const std::string& source_id) {
    std::lock_guard<std::mutex> lk(mu_);
    const bool changed = (selected_id_ != source_id);
    selected_id_ = source_id;
    for (auto& [key, entry] : entries_) {
        entry.info.is_selected = (key == selected_id_) ? 1 : 0;
    }
    return changed;
}

bool SourceRegistry::select_by_ip(const std::string& sender_ip) {
    std::lock_guard<std::mutex> lk(mu_);
    pinned_ip_ = sender_ip;
    if (sender_ip.empty()) return false;
    for (const auto& [key, entry] : entries_) {
        if (sender_ip == entry.info.sender_ip) {
            const bool changed = (selected_id_ != key);
            selected_id_ = key;
            for (auto& [k2, e2] : entries_) {
                e2.info.is_selected = (k2 == selected_id_) ? 1 : 0;
            }
            return changed;
        }
    }
    return false;
}

void SourceRegistry::clear_selection() {
    std::lock_guard<std::mutex> lk(mu_);
    selected_id_.clear();
    pinned_ip_.clear();
    for (auto& [key, entry] : entries_) {
        entry.info.is_selected = 0;
    }
}

std::optional<std::string> SourceRegistry::maybe_auto_select(bool auto_select_enabled,
                                                             const std::string& preferred_id) {
    std::lock_guard<std::mutex> lk(mu_);

    // 1. If a pinned IP is set and appears online, prefer it.
    if (!pinned_ip_.empty()) {
        for (const auto& [key, entry] : entries_) {
            if (entry.info.online && pinned_ip_ == entry.info.sender_ip) {
                if (selected_id_ != key) {
                    selected_id_ = key;
                    for (auto& [k2, e2] : entries_) e2.info.is_selected = (k2 == selected_id_) ? 1 : 0;
                    return selected_id_;
                }
                return std::nullopt;
            }
        }
    }

    // 2. If already selected and exists (even if temporarily offline), preserve user choice.
    if (!selected_id_.empty()) {
        if (entries_.find(selected_id_) != entries_.end()) {
            return std::nullopt;
        }
    }

    // 3. Preferred source ID (e.g., loaded from config) takes priority once observed.
    if (!preferred_id.empty()) {
        auto it = entries_.find(preferred_id);
        if (it != entries_.end() && it->second.info.online) {
            selected_id_ = preferred_id;
            for (auto& [k2, e2] : entries_) e2.info.is_selected = (k2 == selected_id_) ? 1 : 0;
            return selected_id_;
        }
    }

    if (!auto_select_enabled) return std::nullopt;

    // 4. Auto-select first actively streaming source (ordered by slot_index, then first_seen_us),
    //    or first online source if none streaming yet.
    const Entry* best = nullptr;
    std::string best_key;
    for (const auto& [key, entry] : entries_) {
        if (!entry.info.online) continue;
        if (!best) {
            best = &entry;
            best_key = key;
            continue;
        }
        if (entry.info.streaming != best->info.streaming) {
            if (entry.info.streaming) {
                best = &entry;
                best_key = key;
            }
            continue;
        }
        if (entry.info.slot_index != best->info.slot_index) {
            if (entry.info.slot_index < best->info.slot_index) {
                best = &entry;
                best_key = key;
            }
            continue;
        }
        if (entry.first_seen_us < best->first_seen_us) {
            best = &entry;
            best_key = key;
        }
    }

    if (best && selected_id_ != best_key) {
        selected_id_ = best_key;
        for (auto& [k2, e2] : entries_) e2.info.is_selected = (k2 == selected_id_) ? 1 : 0;
        return selected_id_;
    }
    return std::nullopt;
}

std::vector<LvmSourceInfo> SourceRegistry::list() const {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<LvmSourceInfo> out;
    out.reserve(entries_.size());
    for (const auto& [key, entry] : entries_) {
        out.push_back(entry.info);
    }
    std::sort(out.begin(), out.end(), [](const LvmSourceInfo& a, const LvmSourceInfo& b) {
        if (a.slot_index != b.slot_index) return a.slot_index < b.slot_index;
        return std::strcmp(a.source_id, b.source_id) < 0;
    });
    return out;
}

std::optional<LvmSourceInfo> SourceRegistry::find(const std::string& source_id) const {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = entries_.find(source_id);
    if (it == entries_.end()) return std::nullopt;
    return it->second.info;
}

std::optional<LvmSourceInfo> SourceRegistry::selected() const {
    std::lock_guard<std::mutex> lk(mu_);
    if (selected_id_.empty()) return std::nullopt;
    auto it = entries_.find(selected_id_);
    if (it == entries_.end()) return std::nullopt;
    return it->second.info;
}

std::string SourceRegistry::selected_id() const {
    std::lock_guard<std::mutex> lk(mu_);
    return selected_id_;
}

uint32_t SourceRegistry::online_count() const {
    std::lock_guard<std::mutex> lk(mu_);
    uint32_t count = 0;
    for (const auto& [key, entry] : entries_) {
        if (entry.info.online) ++count;
    }
    return count;
}

std::string SourceRegistry::build_qr_uri(const std::string& host_ip, uint16_t video_port,
                                         uint16_t tally_port, const std::string& device_name) {
    std::ostringstream os;
    os << "lanvid://connect?host=" << url_encode(host_ip) << "&vport=" << video_port;
    if (tally_port != 0) {
        os << "&tport=" << tally_port;
    }
    if (!device_name.empty()) {
        os << "&name=" << url_encode(device_name);
    }
    return os.str();
}

}  // namespace lvm
