# LanVid Monitor — Cross-Platform Desktop Application & Core SDK (macOS, Windows, Linux)

Native desktop monitor (`LanVidMonitor`), pure C++20 / C ABI backend library (`lanvid_monitor_core`), proprietary 9-slot Windows DirectShow Virtual Camera driver (`LanVidVirtualCam.dll`), and headless CLI (`lanvid_monitor_cli`) for discovering, receiving, and displaying **up to 9 simultaneous camera streams** over **ULLC-HE v12.2 Zero-Copy D3D11** and **LanVid** (`LVSP v1`, **LanVidSDK v3.1.0**).

## Native Desktop UI (`LanVidMonitor`)

Built with **C++20 + SDL3 (Metal / D3D11 ALLOW_TEARING / Vulkan-OpenGL) + Studio UI over Dear ImGui** directly on top of `lanvid_monitor_core`:

- **3×3 Multiview (9 Simultaneous Cameras) & Per-Stream Virtual Cameras (Windows DirectShow):**
  - **Up to 9 Concurrent Live Streams:** Unified persistent 9-slot receiver pool (`Сітка 3×3`, `Сітка 2×2`, and `Solo 1×1`) decoding up to 9 ULLC-HE (Zero-Copy D3D11 KMT shared ring with OBS failover) and/or LVSP streams simultaneously without interrupting background slots `1..9`.
  - **Per-Stream Virtual Camera (`LanVid Cam 1..9`):** One-click `[VCAM]` toggle on any tile `1..9` (or in `Джерела`) dynamically registers/unregisters a physical-grade Windows DirectShow Video Capture Device (`LanVid Cam N (<Camera Name>)`) via `HKCU` without UAC prompts — visible in **OBS Studio** (*Video Capture Device / Пристрій захоплення відео*), Zoom, Teams, Discord, Chrome/Edge, and vMix (`NV12` / `YUY2` / `RGB32`, demand-gated GPU HLSL `cs_bgra_to_nv12` + `D3D11_MAP_FLAG_DO_NOT_WAIT`).
- **3 Studio Views:**
  - **Монітор / Monitor:** GPU-accelerated zero-tear 16:9 `3×3` / `2×2` / `Solo` viewport, Tally borders (`ON AIR` / `PVW` / `STBY`), live per-tile audio VU meter, battery/thermal telemetry, `[VCAM]` pill, remote camera optical control (`LVSP 0x58`), Snapshot, and Fullscreen Clean Feed.
  - **Джерела / Sources:** 2-column layout with discovered ULLC & LVSP network cameras, persistent `[Слот 1..9]` assignment, per-camera `[VCAM]` toggle, built-in QR pairing card (`lanvid://`), discovery status badges (`UDP :5023`, `UDP :5099`, `mDNS`), and sender IP pinning.
  - **Моніторинг / Monitoring:** 4 real-time KPI cards (Video Traffic, Latency/Buffer, Packet Loss & FEC, Frame Rate), live multi-series 60s chart, vertical studio Master stereo audio fader + dual VU meters, and 2-column Quality/Latency & Receive Mode/Network settings cards.
- **Themes & Languages:**
  - Instant **Dark Studio** and **Light Studio** theme toggle in the Top Bar.
  - Live **Українська (`UK`, default)** and **English (`EN`)** language switch in the `...` menu.
  - Live UI zoom control (`- 100% +`, `75%`–`150%`).
- **Hotkeys:**
  - `F` / double-click video — Fullscreen Clean Feed (`Esc` to exit)
  - `1`..`9` — Instant switch between discovered sources
  - `M` — Mute / Unmute audio
  - `K` — Request IDR keyframe
  - `S` — Save PPM snapshot
  - `Cmd/Ctrl +` / `-` / `0` — Adjust or reset UI zoom

## Backend Core (`lanvid_monitor_core`)

Zero GUI or frontend dependencies — reusable via [`include/lanvid_monitor/monitor_c_api.h`](include/lanvid_monitor/monitor_c_api.h) and [`include/lanvid_monitor/monitor_engine.hpp`](include/lanvid_monitor/monitor_engine.hpp):

- **Two Receive Modes:**
  - `LVM_MODE_MULTI_SOURCE_DEMUX` (`:5006` + Tally `:5022`): demultiplexes 1–16 LanVid senders and delivers **only the selected resource** with instant IDR switching and `VideoPlayoutBuffer` smoothing.
  - `LVM_MODE_DIRECT_RECEIVER` (`:5000`): 1-to-1 zero-copy video + 48 kHz stereo PCM audio, full `LV_StreamStats`, concealment controls, and automatic recovery if the sender restarts (`frame_id` reset).
- **Zero-Tear Frame Delivery (`FrameMailbox`):** 4-slot reference-counted frame pool with zero pixel copying under locks (`lvm_acquire_latest_frame` / `lvm_release_frame`), supporting `BGRA8888` and `RGBA8888`.
- **Discovery & Networking:** dual-port UDP LAN responder (`:5023` `ROLE=video` + `:5099` legacy), mDNS `_lanvid._udp` (Apple Bonjour, Win32 DNS-SD, Linux runtime-loaded Avahi with fallback), NIC enumeration, and `lanvid://` QR connection URI generation.
- **Native Audio Output:** CoreAudio (`AUHAL`) on macOS, WASAPI Shared Mode (`Pro Audio` MMCSS) on Windows, and runtime-loaded PulseAudio/PipeWire → ALSA → headless Null sink on Linux.
- **Lifecycle & Persistence:** FSM + `SignalWatchdog` (`Stopped / Starting / Listening / Switching / Streaming / SignalLost / Error`), event bus, unified telemetry snapshot, and atomic JSON `ConfigStore` (App Support / `%APPDATA%` / XDG).

## Build & Run

### macOS / Linux

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DLANVID_SDK_DIR=/path/to/LanVidSDK
cmake --build build --parallel
ctest --test-dir build --output-on-failure

# Launch Native Desktop UI
./build/apps/monitor_ui/LanVidMonitor
```

To build only the headless backend and CLI without SDL3/ImGui, pass `-DLVM_BUILD_UI=OFF`.

### Windows (Visual Studio 2022 Developer Shell)

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DLANVID_SDK_DIR="C:\Program Files\LanVidSDK"
cmake --build build --parallel
ctest --test-dir build --output-on-failure

.\build\apps\monitor_ui\LanVidMonitor.exe
```

### Desktop UI CLI Options

```bash
./build/apps/monitor_ui/LanVidMonitor --theme dark --lang uk --tab monitor
./build/apps/monitor_ui/LanVidMonitor --theme light --lang en --tab telemetry
./build/apps/monitor_ui/LanVidMonitor --port 5006 --no-audio
./build/apps/monitor_ui/LanVidMonitor --demo-loopback
```

### Sanitizers (macOS / Linux)

```bash
cmake -S . -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DLVM_BUILD_UI=OFF -DLVM_ENABLE_ASAN=ON
cmake --build build-asan --parallel && ctest --test-dir build-asan --output-on-failure

cmake -S . -B build-tsan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DLVM_BUILD_UI=OFF -DLVM_ENABLE_TSAN=ON
cmake --build build-tsan --parallel && ctest --test-dir build-tsan --output-on-failure
```

## Headless CLI (`lanvid_monitor_cli`)

```bash
./build/lanvid_monitor_cli --runtime-info
./build/lanvid_monitor_cli --list-nics
./build/lanvid_monitor_cli --list-audio
./build/lanvid_monitor_cli --mode demux --port 5006 --interactive
./build/lanvid_monitor_cli --mode direct --port 5000 --snapshot frame.ppm
```
