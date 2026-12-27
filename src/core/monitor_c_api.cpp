#include "lanvid_monitor/monitor_c_api.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <new>
#include <string>

#include "audio/audio_output.hpp"
#include "config/config_store.hpp"
#include "core/monitor_engine.hpp"
#include "discovery/lan_advertiser.hpp"
#include "discovery/nic_manager.hpp"

struct LvmMonitorHandle {
    std::unique_ptr<lvm::MonitorEngine> engine;
};

extern "C" {

const char* lvm_get_version_string(void) {
    return LVM_VERSION_STRING;
}

uint32_t lvm_get_version_number(void) {
    return (uint32_t(LVM_VERSION_MAJOR) << 16) | (uint32_t(LVM_VERSION_MINOR) << 8) |
           uint32_t(LVM_VERSION_PATCH);
}

int lvm_check_abi_compatibility(int header_major, int header_minor) {
    if (header_major != LVM_VERSION_MAJOR) return 0;
    if (header_minor > LVM_VERSION_MINOR) return 0;
    return 1;
}

const char* lvm_error_string(int err) {
    switch (err) {
        case LVM_OK: return "OK";
        case LVM_ERR_INVALID_ARG: return "Invalid argument";
        case LVM_ERR_NOT_RUNNING: return "Monitor not running";
        case LVM_ERR_ALREADY_RUNNING: return "Monitor already running";
        case LVM_ERR_SDK_INIT: return "LanVidSDK initialization failed";
        case LVM_ERR_SDK_ABI: return "LanVidSDK ABI mismatch";
        case LVM_ERR_SOCKET: return "UDP socket bind error";
        case LVM_ERR_NOT_FOUND: return "Resource not found";
        case LVM_ERR_BUFFER_TOO_SMALL: return "Buffer too small";
        case LVM_ERR_AUDIO: return "Audio output error";
        case LVM_ERR_IO: return "I/O error";
        case LVM_ERR_UNSUPPORTED: return "Unsupported operation";
        case LVM_ERR_INTERNAL: return "Internal error";
        default: return "Unknown error";
    }
}

const char* lvm_state_string(int state) {
    switch (state) {
        case LVM_STATE_STOPPED: return "Stopped";
        case LVM_STATE_STARTING: return "Starting";
        case LVM_STATE_LISTENING: return "Listening";
        case LVM_STATE_SWITCHING: return "Switching";
        case LVM_STATE_STREAMING: return "Streaming";
        case LVM_STATE_SIGNAL_LOST: return "SignalLost";
        case LVM_STATE_ERROR: return "Error";
        default: return "Unknown";
    }
}

void lvm_config_default(LvmConfig* cfg) {
    if (!cfg) return;
    lvm::MonitorEngine::default_config(*cfg);
}

int lvm_get_runtime_info(LvmRuntimeInfo* out_info) {
    if (!out_info) return LVM_ERR_INVALID_ARG;
    return int(lvm::MonitorEngine::runtime_info(*out_info));
}

LvmMonitorHandle* lvm_create(void) {
    auto* h = new (std::nothrow) LvmMonitorHandle();
    if (!h) return nullptr;
    h->engine = std::make_unique<lvm::MonitorEngine>();
    return h;
}

void lvm_destroy(LvmMonitorHandle* handle) {
    if (!handle) return;
    if (handle->engine) {
        handle->engine->set_frame_ready_callback(nullptr, nullptr);
        handle->engine->set_event_callback(nullptr, nullptr);
        handle->engine->stop();
    }
    delete handle;
}

int lvm_start(LvmMonitorHandle* handle, const LvmConfig* cfg) {
    if (!handle || !handle->engine) return LVM_ERR_INVALID_ARG;
    LvmConfig local{};
    if (cfg) {
        local = *cfg;
    } else {
        lvm::MonitorEngine::default_config(local);
    }
    return int(handle->engine->start(local));
}

void lvm_stop(LvmMonitorHandle* handle) {
    if (handle && handle->engine) handle->engine->stop();
}

int lvm_is_running(LvmMonitorHandle* handle) {
    return (handle && handle->engine && handle->engine->is_running()) ? 1 : 0;
}

int lvm_get_state(LvmMonitorHandle* handle) {
    if (!handle || !handle->engine) return LVM_STATE_STOPPED;
    return int(handle->engine->state());
}

int lvm_load_config(const char* path_or_null, LvmConfig* out_cfg) {
    if (!out_cfg) return LVM_ERR_INVALID_ARG;
    lvm::MonitorEngine::default_config(*out_cfg);
    const std::string p = path_or_null ? path_or_null : "";
    return lvm::ConfigStore::load(p, *out_cfg) ? LVM_OK : LVM_ERR_NOT_FOUND;
}

int lvm_save_config(LvmMonitorHandle* handle, const char* path_or_null) {
    if (!handle || !handle->engine) return LVM_ERR_INVALID_ARG;
    return int(handle->engine->save_config(path_or_null ? path_or_null : ""));
}

int lvm_get_config(LvmMonitorHandle* handle, LvmConfig* out_cfg) {
    if (!handle || !handle->engine || !out_cfg) return LVM_ERR_INVALID_ARG;
    *out_cfg = handle->engine->config();
    return LVM_OK;
}

int lvm_list_network_interfaces(LvmNetInterface* out_list, int max_count, int include_disconnected) {
    const auto list = lvm::NicManager::list_interfaces(include_disconnected != 0);
    if (!out_list || max_count <= 0) return int(list.size());
    const int n = std::min(int(list.size()), max_count);
    for (int i = 0; i < n; ++i) out_list[i] = list[size_t(i)];
    return n;
}

int lvm_set_bind_interface(LvmMonitorHandle* handle, const char* ipv4) {
    if (!handle || !handle->engine) return LVM_ERR_INVALID_ARG;
    return int(handle->engine->set_bind_interface(ipv4 ? ipv4 : "0.0.0.0"));
}

int lvm_scan_lan_peers(int timeout_ms, uint16_t discovery_port, LvmLanPeer* out_peers,
                       int max_peers) {
    const auto peers = lvm::LanAdvertiser::scan_peers(timeout_ms, discovery_port);
    if (!out_peers || max_peers <= 0) return int(peers.size());
    const int n = std::min(int(peers.size()), max_peers);
    for (int i = 0; i < n; ++i) out_peers[i] = peers[size_t(i)];
    return n;
}

int lvm_get_connection_qr_uri(LvmMonitorHandle* handle, char* out_buf, size_t cap) {
    if (!handle || !handle->engine || !out_buf || cap == 0) return LVM_ERR_INVALID_ARG;
    const std::string uri = handle->engine->connection_qr_uri();
    if (uri.size() + 1 > cap) return LVM_ERR_BUFFER_TOO_SMALL;
    std::memcpy(out_buf, uri.c_str(), uri.size() + 1);
    return LVM_OK;
}

int lvm_list_sources(LvmMonitorHandle* handle, LvmSourceInfo* out_sources, int max_sources) {
    if (!handle || !handle->engine) return LVM_ERR_INVALID_ARG;
    const auto list = handle->engine->list_sources();
    if (!out_sources || max_sources <= 0) return int(list.size());
    const int n = std::min(int(list.size()), max_sources);
    for (int i = 0; i < n; ++i) out_sources[i] = list[size_t(i)];
    return n;
}

int lvm_get_selected_source(LvmMonitorHandle* handle, LvmSourceInfo* out_source) {
    if (!handle || !handle->engine || !out_source) return LVM_ERR_INVALID_ARG;
    return int(handle->engine->get_selected_source(*out_source));
}

int lvm_select_source(LvmMonitorHandle* handle, const char* source_id) {
    if (!handle || !handle->engine || !source_id) return LVM_ERR_INVALID_ARG;
    return int(handle->engine->select_source(source_id));
}

int lvm_select_pinned_ip(LvmMonitorHandle* handle, const char* sender_ip) {
    if (!handle || !handle->engine || !sender_ip) return LVM_ERR_INVALID_ARG;
    return int(handle->engine->select_pinned_ip(sender_ip));
}

int lvm_clear_selection(LvmMonitorHandle* handle) {
    if (!handle || !handle->engine) return LVM_ERR_INVALID_ARG;
    return int(handle->engine->clear_selection());
}

int lvm_request_keyframe(LvmMonitorHandle* handle) {
    if (!handle || !handle->engine) return LVM_ERR_INVALID_ARG;
    return int(handle->engine->request_keyframe());
}

void lvm_set_frame_ready_callback(LvmMonitorHandle* handle, LvmFrameReadyCallback cb,
                                  void* user_data) {
    if (handle && handle->engine) handle->engine->set_frame_ready_callback(cb, user_data);
}

int lvm_acquire_latest_frame(LvmMonitorHandle* handle, uint64_t min_frame_seq,
                             LvmFrameView* out_frame, LvmFrameLease* out_lease) {
    if (!handle || !handle->engine || !out_frame || !out_lease) return LVM_ERR_INVALID_ARG;
    return handle->engine->acquire_latest_frame(min_frame_seq, *out_frame, *out_lease);
}

void lvm_release_frame(LvmMonitorHandle* handle, LvmFrameLease lease) {
    if (handle && handle->engine) handle->engine->release_frame(lease);
}

int lvm_set_multiview_enabled(LvmMonitorHandle* handle, int enabled) {
    if (!handle || !handle->engine) return LVM_ERR_INVALID_ARG;
    return int(handle->engine->set_multiview_enabled(enabled != 0));
}

int lvm_acquire_source_frame(LvmMonitorHandle* handle, const char* source_id,
                             uint64_t min_frame_seq, LvmFrameView* out_frame,
                             LvmFrameLease* out_lease) {
    if (!handle || !handle->engine || !source_id || !out_frame || !out_lease) return LVM_ERR_INVALID_ARG;
    return handle->engine->acquire_source_frame(source_id, min_frame_seq, *out_frame, *out_lease);
}

void lvm_release_source_frame(LvmMonitorHandle* handle, const char* source_id, LvmFrameLease lease) {
    if (handle && handle->engine && source_id) {
        handle->engine->release_source_frame(source_id, lease);
    }
}

int lvm_save_snapshot(LvmMonitorHandle* handle, const char* path) {
    if (!handle || !handle->engine || !path) return LVM_ERR_INVALID_ARG;
    return int(handle->engine->save_snapshot(path));
}

int lvm_set_playout_delay(LvmMonitorHandle* handle, uint32_t delay_ms, int fixed_mode) {
    if (!handle || !handle->engine) return LVM_ERR_INVALID_ARG;
    return int(handle->engine->set_playout_delay(delay_ms, fixed_mode != 0));
}

int lvm_set_concealment_mode(LvmMonitorHandle* handle, int mode) {
    if (!handle || !handle->engine) return LVM_ERR_INVALID_ARG;
    return int(handle->engine->set_concealment_mode(LvmConcealmentMode(mode)));
}

int lvm_list_audio_devices(LvmAudioDevice* out_devices, int max_devices) {
    const auto devs = lvm::IAudioOutput::list_output_devices();
    if (!out_devices || max_devices <= 0) return int(devs.size());
    const int n = std::min(int(devs.size()), max_devices);
    for (int i = 0; i < n; ++i) out_devices[i] = devs[size_t(i)];
    return n;
}

int lvm_set_audio_device(LvmMonitorHandle* handle, const char* device_id) {
    if (!handle || !handle->engine) return LVM_ERR_INVALID_ARG;
    return int(handle->engine->set_audio_device(device_id ? device_id : ""));
}

int lvm_set_audio_enabled(LvmMonitorHandle* handle, int enabled) {
    if (!handle || !handle->engine) return LVM_ERR_INVALID_ARG;
    return int(handle->engine->set_audio_enabled(enabled != 0));
}

int lvm_set_audio_volume(LvmMonitorHandle* handle, float volume) {
    if (!handle || !handle->engine) return LVM_ERR_INVALID_ARG;
    return int(handle->engine->set_audio_volume(volume));
}

int lvm_set_audio_mute(LvmMonitorHandle* handle, int muted) {
    if (!handle || !handle->engine) return LVM_ERR_INVALID_ARG;
    return int(handle->engine->set_audio_mute(muted != 0));
}

int lvm_set_source_tally(LvmMonitorHandle* handle, const char* source_id,
                         uint8_t tally_state, uint32_t lease_epoch, uint8_t flags) {
    if (!handle || !handle->engine || !source_id) return LVM_ERR_INVALID_ARG;
    return int(handle->engine->set_source_tally(source_id, tally_state, lease_epoch, flags));
}

int lvm_set_pipeline_profile(LvmMonitorHandle* handle, uint8_t profile) {
    if (!handle || !handle->engine) return LVM_ERR_INVALID_ARG;
    return int(handle->engine->set_pipeline_profile(profile));
}

void lvm_set_event_callback(LvmMonitorHandle* handle, LvmEventCallback cb, void* user_data) {
    if (handle && handle->engine) handle->engine->set_event_callback(cb, user_data);
}

int lvm_poll_event(LvmMonitorHandle* handle, LvmEvent* out_event) {
    if (!handle || !handle->engine || !out_event) return LVM_ERR_INVALID_ARG;
    return handle->engine->poll_event(*out_event);
}

int lvm_get_telemetry(LvmMonitorHandle* handle, LvmTelemetry* out_stats) {
    if (!handle || !handle->engine || !out_stats) return LVM_ERR_INVALID_ARG;
    *out_stats = handle->engine->telemetry();
    return LVM_OK;
}

}  // extern "C"
