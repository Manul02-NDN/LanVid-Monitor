#include "config/config_store.hpp"

#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_map>

#include "common/util.hpp"
#include "lanvid_monitor/monitor_c_api.h"

namespace lvm {

namespace {

std::string json_escape(std::string_view in) {
    std::string out;
    out.reserve(in.size() + 8);
    for (unsigned char c : in) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", unsigned(c));
                    out += buf;
                } else {
                    out.push_back(char(c));
                }
        }
    }
    return out;
}

struct JsonValue {
    enum class Kind { String, Number, Bool, Null } kind = Kind::Null;
    std::string str;
    double num = 0.0;
    bool boolean = false;
};

void skip_ws(const std::string& s, size_t& i) {
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
}

// Appends code point `cp` as UTF-8.
void append_utf8(std::string& out, unsigned cp) {
    if (cp < 0x80) {
        out.push_back(char(cp));
    } else if (cp < 0x800) {
        out.push_back(char(0xC0 | (cp >> 6)));
        out.push_back(char(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(char(0xE0 | (cp >> 12)));
        out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(char(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(char(0xF0 | (cp >> 18)));
        out.push_back(char(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(char(0x80 | (cp & 0x3F)));
    }
}

// Reads 4 hex digits at s[i..i+4); returns false on malformed input.
bool read_hex4(const std::string& s, size_t i, unsigned& v) {
    if (i + 4 > s.size()) return false;
    v = 0;
    for (size_t k = 0; k < 4; ++k) {
        const char h = s[i + k];
        v <<= 4;
        if (h >= '0' && h <= '9') v |= unsigned(h - '0');
        else if (h >= 'a' && h <= 'f') v |= unsigned(h - 'a' + 10);
        else if (h >= 'A' && h <= 'F') v |= unsigned(h - 'A' + 10);
        else return false;
    }
    return true;
}

bool parse_json_string(const std::string& s, size_t& i, std::string& out) {
    if (i >= s.size() || s[i] != '"') return false;
    ++i;
    out.clear();
    while (i < s.size()) {
        const char c = s[i++];
        if (c == '"') return true;
        if (c == '\\') {
            if (i >= s.size()) return false;
            const char esc = s[i++];
            switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    // Previously every non-ASCII \uXXXX (Cyrillic names, emoji) was silently dropped.
                    unsigned v = 0;
                    if (!read_hex4(s, i, v)) return false;
                    i += 4;
                    if (v >= 0xD800 && v <= 0xDBFF && i + 6 <= s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                        unsigned lo = 0;
                        if (read_hex4(s, i + 2, lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                            v = 0x10000 + ((v - 0xD800) << 10) + (lo - 0xDC00);
                            i += 6;
                        }
                    }
                    append_utf8(out, v);
                    break;
                }
                default: out.push_back(esc); break;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

bool parse_flat_object(const std::string& json, std::unordered_map<std::string, JsonValue>& kv) {
    size_t i = 0;
    skip_ws(json, i);
    if (i >= json.size() || json[i] != '{') return false;
    ++i;
    for (;;) {
        skip_ws(json, i);
        if (i >= json.size()) return false;
        if (json[i] == '}') return true;

        std::string key;
        if (!parse_json_string(json, i, key)) return false;
        skip_ws(json, i);
        if (i >= json.size() || json[i] != ':') return false;
        ++i;
        skip_ws(json, i);
        if (i >= json.size()) return false;

        JsonValue val;
        if (json[i] == '"') {
            val.kind = JsonValue::Kind::String;
            if (!parse_json_string(json, i, val.str)) return false;
        } else if (json.compare(i, 4, "true") == 0) {
            val.kind = JsonValue::Kind::Bool;
            val.boolean = true;
            i += 4;
        } else if (json.compare(i, 5, "false") == 0) {
            val.kind = JsonValue::Kind::Bool;
            val.boolean = false;
            i += 5;
        } else if (json.compare(i, 4, "null") == 0) {
            val.kind = JsonValue::Kind::Null;
            i += 4;
        } else {
            const char* start = json.c_str() + i;
            char* end = nullptr;
            const double d = std::strtod(start, &end);
            if (end == start) return false;
            val.kind = JsonValue::Kind::Number;
            val.num = d;
            i = size_t(end - json.c_str());
        }
        kv[std::move(key)] = std::move(val);

        skip_ws(json, i);
        if (i >= json.size()) return false;
        if (json[i] == ',') {
            ++i;
            continue;
        }
        if (json[i] == '}') return true;
        return false;
    }
}

}  // namespace

std::string ConfigStore::default_config_path() {
    namespace fs = std::filesystem;
#if defined(_WIN32)
    if (const char* appdata = std::getenv("APPDATA"); appdata && *appdata) {
        return (fs::path(appdata) / "LanVid Monitor" / "config.json").string();
    }
    if (const char* home = std::getenv("USERPROFILE"); home && *home) {
        return (fs::path(home) / "AppData" / "Roaming" / "LanVid Monitor" / "config.json").string();
    }
    return "lanvid_monitor_config.json";
#elif defined(__APPLE__)
    if (const char* home = std::getenv("HOME"); home && *home) {
        return (fs::path(home) / "Library" / "Application Support" / "LanVid Monitor" / "config.json").string();
    }
    return "lanvid_monitor_config.json";
#else
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) {
        return (fs::path(xdg) / "lanvid-monitor" / "config.json").string();
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        return (fs::path(home) / ".config" / "lanvid-monitor" / "config.json").string();
    }
    return "lanvid_monitor_config.json";
#endif
}

std::string ConfigStore::serialize_json(const LvmConfig& cfg) {
    std::ostringstream os;
    os << "{\n";
    os << "  \"schema_version\": 1,\n";
    os << "  \"mode\": " << cfg.mode << ",\n";
    os << "  \"bind_ip\": \"" << json_escape(cfg.bind_ip) << "\",\n";
    os << "  \"video_port\": " << cfg.video_port << ",\n";
    os << "  \"tally_port\": " << cfg.tally_port << ",\n";
    os << "  \"discovery_port_video\": " << cfg.discovery_port_video << ",\n";
    os << "  \"discovery_port_legacy\": " << cfg.discovery_port_legacy << ",\n";
    os << "  \"enable_discovery\": " << (cfg.enable_discovery ? "true" : "false") << ",\n";
    os << "  \"enable_mdns\": " << (cfg.enable_mdns ? "true" : "false") << ",\n";
    os << "  \"enable_tally\": " << (cfg.enable_tally ? "true" : "false") << ",\n";
    os << "  \"enable_tally_indicator\": " << (cfg.enable_tally_indicator ? "true" : "false") << ",\n";
    os << "  \"device_name\": \"" << json_escape(cfg.device_name) << "\",\n";
    os << "  \"output_format\": " << cfg.output_format << ",\n";
    os << "  \"max_slots\": " << cfg.max_slots << ",\n";
    os << "  \"decode_threads\": " << cfg.decode_threads << ",\n";
    os << "  \"conceal_mode\": " << cfg.conceal_mode << ",\n";
    os << "  \"playout_delay_ms\": " << cfg.playout_delay_ms << ",\n";
    os << "  \"playout_fixed_mode\": " << (cfg.playout_fixed_mode ? "true" : "false") << ",\n";
    os << "  \"signal_timeout_ms\": " << cfg.signal_timeout_ms << ",\n";
    os << "  \"switch_timeout_ms\": " << cfg.switch_timeout_ms << ",\n";
    os << "  \"auto_select_first_source\": " << (cfg.auto_select_first_source ? "true" : "false") << ",\n";
    os << "  \"preferred_source_id\": \"" << json_escape(cfg.preferred_source_id) << "\",\n";
    os << "  \"pinned_sender_ip\": \"" << json_escape(cfg.pinned_sender_ip) << "\",\n";
    os << "  \"enable_audio_output\": " << (cfg.enable_audio_output ? "true" : "false") << ",\n";
    os << "  \"audio_target_ms\": " << cfg.audio_target_ms << ",\n";
    os << "  \"audio_volume\": " << cfg.audio_volume << ",\n";
    os << "  \"audio_muted\": " << (cfg.audio_muted ? "true" : "false") << ",\n";
    os << "  \"audio_device_id\": \"" << json_escape(cfg.audio_device_id) << "\"\n";
    os << "}\n";
    return os.str();
}

bool ConfigStore::deserialize_json(const std::string& json, LvmConfig& out_cfg) {
    std::unordered_map<std::string, JsonValue> kv;
    if (!parse_flat_object(json, kv)) return false;

    auto get_int = [&](const char* k, int32_t& dst) {
        auto it = kv.find(k);
        if (it != kv.end() && it->second.kind == JsonValue::Kind::Number) dst = int32_t(it->second.num);
    };
    auto get_u16 = [&](const char* k, uint16_t& dst) {
        auto it = kv.find(k);
        if (it != kv.end() && it->second.kind == JsonValue::Kind::Number) {
            dst = uint16_t(std::clamp(it->second.num, 0.0, 65535.0));
        }
    };
    auto get_u32 = [&](const char* k, uint32_t& dst) {
        auto it = kv.find(k);
        if (it != kv.end() && it->second.kind == JsonValue::Kind::Number && it->second.num >= 0.0) {
            dst = uint32_t(it->second.num);
        }
    };
    auto get_bool = [&](const char* k, int32_t& dst) {
        auto it = kv.find(k);
        if (it == kv.end()) return;
        if (it->second.kind == JsonValue::Kind::Bool) dst = it->second.boolean ? 1 : 0;
        else if (it->second.kind == JsonValue::Kind::Number) dst = (it->second.num != 0.0) ? 1 : 0;
    };
    auto get_double = [&](const char* k, double& dst) {
        auto it = kv.find(k);
        if (it != kv.end() && it->second.kind == JsonValue::Kind::Number) dst = it->second.num;
    };
    auto get_float = [&](const char* k, float& dst) {
        auto it = kv.find(k);
        if (it != kv.end() && it->second.kind == JsonValue::Kind::Number) dst = float(it->second.num);
    };

    get_int("mode", out_cfg.mode);
    if (auto it = kv.find("bind_ip"); it != kv.end() && it->second.kind == JsonValue::Kind::String) {
        detail::copy_cstr(out_cfg.bind_ip, it->second.str);
    }
    get_u16("video_port", out_cfg.video_port);
    get_u16("tally_port", out_cfg.tally_port);
    get_u16("discovery_port_video", out_cfg.discovery_port_video);
    get_u16("discovery_port_legacy", out_cfg.discovery_port_legacy);
    get_bool("enable_discovery", out_cfg.enable_discovery);
    get_bool("enable_mdns", out_cfg.enable_mdns);
    get_bool("enable_tally", out_cfg.enable_tally);
    get_bool("enable_tally_indicator", out_cfg.enable_tally_indicator);
    if (auto it = kv.find("device_name"); it != kv.end() && it->second.kind == JsonValue::Kind::String) {
        detail::copy_cstr(out_cfg.device_name, it->second.str);
    }
    get_int("output_format", out_cfg.output_format);
    get_u32("max_slots", out_cfg.max_slots);
    get_int("decode_threads", out_cfg.decode_threads);
    get_int("conceal_mode", out_cfg.conceal_mode);
    get_u32("playout_delay_ms", out_cfg.playout_delay_ms);
    get_bool("playout_fixed_mode", out_cfg.playout_fixed_mode);
    get_u32("signal_timeout_ms", out_cfg.signal_timeout_ms);
    get_u32("switch_timeout_ms", out_cfg.switch_timeout_ms);
    get_bool("auto_select_first_source", out_cfg.auto_select_first_source);
    if (auto it = kv.find("preferred_source_id"); it != kv.end() && it->second.kind == JsonValue::Kind::String) {
        detail::copy_cstr(out_cfg.preferred_source_id, it->second.str);
    }
    if (auto it = kv.find("pinned_sender_ip"); it != kv.end() && it->second.kind == JsonValue::Kind::String) {
        detail::copy_cstr(out_cfg.pinned_sender_ip, it->second.str);
    }
    get_bool("enable_audio_output", out_cfg.enable_audio_output);
    get_double("audio_target_ms", out_cfg.audio_target_ms);
    get_float("audio_volume", out_cfg.audio_volume);
    get_bool("audio_muted", out_cfg.audio_muted);
    if (auto it = kv.find("audio_device_id"); it != kv.end() && it->second.kind == JsonValue::Kind::String) {
        detail::copy_cstr(out_cfg.audio_device_id, it->second.str);
    }
    return true;
}

bool ConfigStore::load(const std::string& path, LvmConfig& out_cfg) {
    const std::string target = path.empty() ? default_config_path() : path;
    if (target == "none") return false;
    std::ifstream in(target, std::ios::binary);
    if (!in.is_open()) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    return deserialize_json(ss.str(), out_cfg);
}

bool ConfigStore::save(const std::string& path, const LvmConfig& cfg) {
    const std::string target_str = path.empty() ? default_config_path() : path;
    if (target_str == "none") return true;

    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path target(target_str);
    if (target.has_parent_path()) {
        fs::create_directories(target.parent_path(), ec);
    }

    const fs::path tmp = target.string() + ".tmp";
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) return false;
    const std::string payload = serialize_json(cfg);
    out.write(payload.data(), std::streamsize(payload.size()));
    out.flush();
    if (!out.good()) {
        out.close();
        fs::remove(tmp, ec);
        return false;
    }
    out.close();

    fs::remove(target, ec);
    ec.clear();
    fs::rename(tmp, target, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

}  // namespace lvm
