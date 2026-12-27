#pragma once
/*
 * LanVid Monitor Backend — Main Public C ABI Header
 *
 * Designed for zero-GUI, cross-platform integration with any future frontend
 * (SwiftUI/Metal on macOS, WinUI3/D3D11 on Windows, GTK4/Qt/Vulkan/OpenGL on Linux,
 * or cross-platform ImGui/SDL3/Tauri/Electron).
 */

#include "monitor_export.h"
#include "monitor_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct LvmMonitorHandle LvmMonitorHandle;
typedef uint64_t LvmFrameLease;

typedef void (*LvmFrameReadyCallback)(uint64_t frame_seq, int32_t width, int32_t height,
                                      void* user_data);
typedef void (*LvmEventCallback)(const LvmEvent* event, void* user_data);

/* ---- Lifecycle & Introspection ---- */
LVM_API void lvm_config_default(LvmConfig* cfg);
LVM_API int lvm_get_runtime_info(LvmRuntimeInfo* out_info);

LVM_API LvmMonitorHandle* lvm_create(void);
LVM_API void lvm_destroy(LvmMonitorHandle* handle);

LVM_API int lvm_start(LvmMonitorHandle* handle, const LvmConfig* cfg);
LVM_API void lvm_stop(LvmMonitorHandle* handle);
LVM_API int lvm_is_running(LvmMonitorHandle* handle);
LVM_API int lvm_get_state(LvmMonitorHandle* handle);

/* ---- Config Persistence ---- */
LVM_API int lvm_load_config(const char* path_or_null, LvmConfig* out_cfg);
LVM_API int lvm_save_config(LvmMonitorHandle* handle, const char* path_or_null);
LVM_API int lvm_get_config(LvmMonitorHandle* handle, LvmConfig* out_cfg);

/* ---- Network & Discovery ---- */
LVM_API int lvm_list_network_interfaces(LvmNetInterface* out_list, int max_count,
                                        int include_disconnected);
LVM_API int lvm_set_bind_interface(LvmMonitorHandle* handle, const char* ipv4);
LVM_API int lvm_scan_lan_peers(int timeout_ms, uint16_t discovery_port,
                               LvmLanPeer* out_peers, int max_peers);
LVM_API int lvm_get_connection_qr_uri(LvmMonitorHandle* handle, char* out_buf, size_t cap);

/* ---- Video Resource Registry & Single-Resource Selection ---- */
LVM_API int lvm_list_sources(LvmMonitorHandle* handle, LvmSourceInfo* out_sources, int max_sources);
LVM_API int lvm_get_selected_source(LvmMonitorHandle* handle, LvmSourceInfo* out_source);
LVM_API int lvm_select_source(LvmMonitorHandle* handle, const char* source_id);
LVM_API int lvm_select_pinned_ip(LvmMonitorHandle* handle, const char* sender_ip);
LVM_API int lvm_clear_selection(LvmMonitorHandle* handle);
LVM_API int lvm_request_keyframe(LvmMonitorHandle* handle);

/* ---- Zero-Tear Decoded Frame Delivery (Triple-Buffer Lease) ---- */
/* Lightweight notification fired when a newer decoded frame is published in the mailbox. */
LVM_API void lvm_set_frame_ready_callback(LvmMonitorHandle* handle, LvmFrameReadyCallback cb,
                                          void* user_data);

/* Acquires the latest decoded frame if its frame_seq > min_frame_seq (pass 0 to get latest).
 * Returns:
 *   1 if a new frame was acquired (caller MUST call lvm_release_frame(handle, lease)),
 *   0 if no newer frame is available,
 *   < 0 on LvmErrorCode. */
LVM_API int lvm_acquire_latest_frame(LvmMonitorHandle* handle, uint64_t min_frame_seq,
                                     LvmFrameView* out_frame, LvmFrameLease* out_lease);
LVM_API void lvm_release_frame(LvmMonitorHandle* handle, LvmFrameLease lease);

/* ---- 9-Stream Multiview & Per-Source Frame Acquisition ---- */
/* Enables/disables concurrent multi-source LVSP decoding (up to 9 simultaneous streams). */
LVM_API int lvm_set_multiview_enabled(LvmMonitorHandle* handle, int enabled);
LVM_API int lvm_acquire_source_frame(LvmMonitorHandle* handle, const char* source_id,
                                     uint64_t min_frame_seq, LvmFrameView* out_frame,
                                     LvmFrameLease* out_lease);
LVM_API void lvm_release_source_frame(LvmMonitorHandle* handle, const char* source_id,
                                      LvmFrameLease lease);

/* Writes the latest decoded frame as binary PPM (P6) to `path`. */
LVM_API int lvm_save_snapshot(LvmMonitorHandle* handle, const char* path);

/* ---- Playout, Concealment & Audio Controls ---- */
LVM_API int lvm_set_playout_delay(LvmMonitorHandle* handle, uint32_t delay_ms, int fixed_mode);
LVM_API int lvm_set_concealment_mode(LvmMonitorHandle* handle, int mode);

LVM_API int lvm_list_audio_devices(LvmAudioDevice* out_devices, int max_devices);
LVM_API int lvm_set_audio_device(LvmMonitorHandle* handle, const char* device_id);
LVM_API int lvm_set_audio_enabled(LvmMonitorHandle* handle, int enabled);
LVM_API int lvm_set_audio_volume(LvmMonitorHandle* handle, float volume);
LVM_API int lvm_set_audio_mute(LvmMonitorHandle* handle, int muted);
LVM_API int lvm_set_source_tally(LvmMonitorHandle* handle, const char* source_id,
                                 uint8_t tally_state, uint32_t lease_epoch, uint8_t flags);
LVM_API int lvm_set_pipeline_profile(LvmMonitorHandle* handle, uint8_t profile);

/* ---- Events & Telemetry ---- */
LVM_API void lvm_set_event_callback(LvmMonitorHandle* handle, LvmEventCallback cb, void* user_data);
/* Returns 1 if an event was popped, 0 if queue empty, < 0 on error. */
LVM_API int lvm_poll_event(LvmMonitorHandle* handle, LvmEvent* out_event);
LVM_API int lvm_get_telemetry(LvmMonitorHandle* handle, LvmTelemetry* out_stats);

#ifdef __cplusplus
}
#endif
