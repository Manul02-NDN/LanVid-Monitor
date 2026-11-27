#pragma once
/*
 * LanVid Monitor Backend — Stable Public C ABI Types & Structs
 * Zero GUI / frontend / STL dependencies. Safe across macOS, Windows, and Linux.
 */

#include <stddef.h>
#include <stdint.h>

#include "monitor_export.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Error Codes ---- */
typedef enum LvmErrorCode {
    LVM_OK                   =  0,
    LVM_ERR_INVALID_ARG      = -1,
    LVM_ERR_NOT_RUNNING      = -2,
    LVM_ERR_ALREADY_RUNNING  = -3,
    LVM_ERR_SDK_INIT         = -4,
    LVM_ERR_SDK_ABI          = -5,
    LVM_ERR_SOCKET           = -6,
    LVM_ERR_NOT_FOUND        = -7,
    LVM_ERR_BUFFER_TOO_SMALL = -8,
    LVM_ERR_AUDIO            = -9,
    LVM_ERR_IO               = -10,
    LVM_ERR_UNSUPPORTED      = -11,
    LVM_ERR_INTERNAL         = -12
} LvmErrorCode;

/* ---- Receiver Operating Mode ---- */
typedef enum LvmMode {
    /* Receives 1..16 LanVid senders on a shared port (default 5006) and displays ONE selected source. */
    LVM_MODE_MULTI_SOURCE_DEMUX = 0,
    /* Direct 1-to-1 LanVid receiver (default port 5000) with zero-copy video + full stereo audio. */
    LVM_MODE_DIRECT_RECEIVER    = 1
} LvmMode;

/* ---- Monitor Lifecycle State Machine ---- */
typedef enum LvmState {
    LVM_STATE_STOPPED     = 0,
    LVM_STATE_STARTING    = 1,
    LVM_STATE_LISTENING   = 2, /* Bound & discoverable, awaiting frames for selected source */
    LVM_STATE_SWITCHING   = 3, /* Switching active source, awaiting clean IDR keyframe */
    LVM_STATE_STREAMING   = 4, /* Actively delivering frames for selected source */
    LVM_STATE_SIGNAL_LOST = 5, /* Selected source timed out; awaiting recovery */
    LVM_STATE_ERROR       = 6
} LvmState;

/* ---- Output Pixel Format for Future Frontend GPU Upload ---- */
typedef enum LvmPixelFormat {
    LVM_PIXEL_BGRA8888 = 0, /* Optimal for macOS Metal (BGRA8Unorm) & Windows D3D11 (B8G8R8A8) */
    LVM_PIXEL_RGBA8888 = 1  /* Optimal for Linux OpenGL / Vulkan (R8G8B8A8) */
} LvmPixelFormat;

/* ---- Concealment Mode on Packet Loss ---- */
typedef enum LvmConcealmentMode {
    LVM_CONCEAL_GRAY       = 0,
    LVM_CONCEAL_PREV_FRAME = 1
} LvmConcealmentMode;

/* ---- Video Codec Identifier (matches LV_CodecType) ---- */
typedef enum LvmCodecType {
    LVM_CODEC_LANVID_DCT = 0,
    LVM_CODEC_H264       = 1,
    LVM_CODEC_H265       = 2,
    LVM_CODEC_UNKNOWN    = 255
} LvmCodecType;

/* ---- Network Interface Type (matches LV_NetInterfaceType) ---- */
typedef enum LvmNetInterfaceType {
    LVM_NET_IFACE_OTHER        = 0,
    LVM_NET_IFACE_ETHERNET     = 1,
    LVM_NET_IFACE_WIFI         = 2,
    LVM_NET_IFACE_USB_ETHERNET = 3,
    LVM_NET_IFACE_VIRTUAL      = 4
} LvmNetInterfaceType;

/* ---- Backend Event Types ---- */
typedef enum LvmEventType {
    LVM_EVENT_NONE            = 0,
    LVM_EVENT_STATE_CHANGED   = 1,
    LVM_EVENT_SOURCES_UPDATED = 2,
    LVM_EVENT_SOURCE_SELECTED = 3,
    LVM_EVENT_TELEMETRY       = 4,
    LVM_EVENT_SIGNAL_LOST     = 5,
    LVM_EVENT_SIGNAL_RESTORED = 6,
    LVM_EVENT_ERROR           = 7
} LvmEventType;

/* ---- Runtime & SDK Diagnostics ---- */
typedef struct LvmRuntimeInfo {
    char monitor_version[32];
    char sdk_version[32];
    int32_t sdk_abi_compatible;
    char simd_info[64];
    char platform_os[32];
    char supported_codecs_json[1024];
} LvmRuntimeInfo;

/* ---- Network Interface Entry ---- */
typedef struct LvmNetInterface {
    char id[128];
    char system_name[64];
    char friendly_name[128];
    char ipv4[32];
    char subnet_mask[32];
    char mac[24];
    uint8_t type;   /* LvmNetInterfaceType */
    uint8_t is_up;  /* 1 = link up with valid IPv4 */
    uint16_t reserved;
    uint32_t link_speed_mbps;
    uint32_t if_index;
} LvmNetInterface;

/* ---- Audio Output Device Entry ---- */
typedef struct LvmAudioDevice {
    char id[128];
    char name[128];
    int32_t is_default;
    int32_t sample_rate;
    int32_t channels;
} LvmAudioDevice;

/* ---- Discovered LAN Peer ---- */
typedef struct LvmLanPeer {
    char ip[64];
    uint16_t port;
    uint16_t reserved;
    uint32_t rtt_ms;
    char name[128];
    char os[32];
    char simd[32];
} LvmLanPeer;

/* ---- Monitor Configuration ---- */
typedef struct LvmConfig {
    int32_t mode;                     /* LvmMode (default: LVM_MODE_MULTI_SOURCE_DEMUX) */
    char bind_ip[64];                 /* "0.0.0.0" = all interfaces */
    uint16_t video_port;              /* default 5006 (demux) / 5000 (direct) */
    uint16_t tally_port;              /* default 5022 (0 = disabled when allow_ephemeral_port=0) */
    uint16_t discovery_port_video;    /* default 5023 (0 = disabled) */
    uint16_t discovery_port_legacy;   /* default 5099 (0 = disabled) */
    int32_t allow_ephemeral_port;     /* 1 = permit video_port=0 / tally_port=0 for OS ephemeral bind */
    int32_t enable_discovery;         /* 1 = respond to UDP LAN discovery probes */
    int32_t enable_mdns;              /* 1 = advertise _lanvid._udp via Bonjour/WinDNS/Avahi */
    int32_t enable_tally;             /* 1 = run Tally receiver on tally_port (demux mode) */
    int32_t enable_tally_indicator;   /* 1 = send Preview/Program tally state to selected camera */
    char device_name[128];            /* friendly name advertised on LAN */

    int32_t output_format;            /* LvmPixelFormat (BGRA8888 on macOS/Win, RGBA8888 on Linux) */
    uint32_t max_slots;               /* 1..16 (default 16) */
    int32_t decode_threads;           /* 0 = auto */
    int32_t conceal_mode;             /* LvmConcealmentMode (default PREV_FRAME) */
    uint32_t playout_delay_ms;        /* 5..500 ms (default 33 ms) */
    int32_t playout_fixed_mode;       /* 1 = Fixed Delay, 0 = Adaptive Auto */
    uint32_t signal_timeout_ms;       /* default 1500 ms */
    uint32_t switch_timeout_ms;       /* default 2000 ms */

    int32_t auto_select_first_source; /* 1 = automatically select first streaming source */
    char preferred_source_id[128];    /* optional initial/persisted source_id */
    char pinned_sender_ip[64];        /* optional pinned sender IPv4 */

    int32_t enable_audio_output;      /* 1 = enable native CoreAudio/WASAPI/Pulse-ALSA playback */
    double audio_target_ms;           /* stereo jitter buffer target (default 12.0 ms) */
    float audio_volume;               /* 0.0 .. 1.5 (default 1.0) */
    int32_t audio_muted;              /* 0 = unmuted, 1 = muted */
    char audio_device_id[128];        /* "" = OS default output device */

    char config_path[512];            /* "" = OS default path, "none" = disable config persistence */
} LvmConfig;

/* ---- Video Resource Entry (One Selectable Stream) ---- */
typedef struct LvmSourceInfo {
    char source_id[128];
    char label[64];
    char source_name[64];
    char sender_ip[48];
    uint16_t sender_port;
    uint16_t listen_port;
    int32_t slot_index;               /* 0..15 in demux mode, 0 in direct mode */
    uint32_t camera_id;
    int32_t online;                   /* 1 = seen recently */
    int32_t streaming;                /* 1 = actively receiving video frames */
    int32_t is_selected;              /* 1 = currently displayed video resource */
    int32_t width;
    int32_t height;
    double fps;
    char codec[16];                   /* "DCT", "H.264", "H.265" */
    double bitrate_mbps;
    double latency_ms;
    int32_t battery_pct;              /* 0..100 or -1 if unknown */
    int32_t temp_c;                   /* Celsius or -100 if unknown */
    float audio_peak_dbfs;            /* -120..0 dBFS */
    uint8_t tally;                    /* 0=Standby, 1=Preview, 2=Program */
    uint8_t reserved[3];
    uint64_t frames;
} LvmSourceInfo;

/* ---- Decoded Frame View (Triple-Buffered Zero-Tear Lease) ---- */
typedef struct LvmFrameView {
    const uint8_t* data;
    size_t size;
    int32_t width;
    int32_t height;
    int32_t stride;
    int32_t pixel_format;             /* LvmPixelFormat */
    uint64_t frame_seq;               /* monotonic mailbox sequence (>= 1) */
    uint32_t protocol_frame_id;
    uint32_t timestamp_us;
    uint16_t slices_ok;
    uint16_t slices_total;
    uint8_t codec;                    /* LvmCodecType */
    uint8_t is_keyframe;
    uint8_t quality;
    uint8_t reserved;
    uint64_t captured_steady_us;
} LvmFrameView;

/* ---- Unified Stream & Monitor Telemetry Snapshot ---- */
typedef struct LvmTelemetry {
    int32_t state;                    /* LvmState */
    int32_t mode;                     /* LvmMode */
    char active_source_id[128];
    char active_source_name[64];
    char active_sender_ip[48];
    uint16_t bound_video_port;
    uint16_t bound_tally_port;
    int32_t width;
    int32_t height;
    double fps;
    double bitrate_mbps;
    double latency_p50_ms;
    double latency_p99_ms;
    double packet_loss_pct;
    uint64_t frames_total;
    uint64_t frames_delivered;
    uint64_t frames_concealed;
    uint64_t packets_total;
    uint64_t fec_recovered;
    uint64_t crc_errors;
    uint64_t late_packets;
    int32_t active_codec;             /* LvmCodecType */
    int32_t codec_is_hardware;
    char codec_name[16];
    char codec_backend[64];
    uint64_t audio_packets;
    double audio_kbps;
    double audio_buffer_ms;
    float audio_peak_l_dbfs;
    float audio_peak_r_dbfs;
    int32_t audio_output_active;
    int32_t audio_muted;
    float audio_volume;
    uint32_t playout_delay_ms;
    int32_t playout_fixed_mode;
    double effective_playout_ms;
    double playout_jitter_ms;
    uint32_t playout_queued_frames;
    uint32_t online_sources_count;
    uint64_t signal_uptime_ms;
    uint64_t idr_requests_sent;
} LvmTelemetry;

/* ---- Backend Event ---- */
typedef struct LvmEvent {
    int32_t type;                     /* LvmEventType */
    int32_t state;                    /* LvmState */
    int32_t error_code;               /* LvmErrorCode */
    uint32_t reserved;
    uint64_t timestamp_us;
    char source_id[128];
    char message[256];
} LvmEvent;

LVM_API const char* lvm_error_string(int err);
LVM_API const char* lvm_state_string(int state);

#ifdef __cplusplus
}
#endif
