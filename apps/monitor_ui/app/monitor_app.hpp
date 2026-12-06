#pragma once
// MonitorApp: top-level native UI controller binding lvm::Monitor (+ ULLC v12.2 D3D11 Zero-Copy
// shared texture ring on Windows) to SDL3 + Dear ImGui views.

#include <SDL3/SDL.h>
#include <cstdint>
#include <memory>
#include <string>

#include "app/app_state.hpp"
#include "app/video_texture.hpp"
#include "lanvid_monitor/monitor_engine.hpp"
#include "theme/studio_theme.hpp"

#if defined(_WIN32)
struct ID3D11Device;
struct ID3D11DeviceContext;
#if defined(LVM_HAS_ULLC_D3D11)
namespace ullc {
class UllcD3d11ReceiverEngine;
}
#endif
#endif

namespace lvm::ui {

struct AppLaunchOptions {
    UiThemeMode initial_theme = UiThemeMode::Dark;
    UiLang initial_lang = UiLang::Uk;
    ActiveTab initial_tab = ActiveTab::Monitor;
    bool disable_config_io = false;
    bool allow_ephemeral_port = false;
    uint16_t override_video_port = 0;
    bool disable_audio = false;
    bool initial_fullscreen = false;
    uint16_t ullc_stream_id = 0;  // >0 enables ULLC v12.2 zero-copy D3D11 receiver
    uint16_t ullc_port = 5100;
    bool ullc_audit_hash = false;
};

class MonitorApp {
public:
    MonitorApp();
    ~MonitorApp();

    bool init(SDL_Window* window, SDL_Renderer* renderer, const AppLaunchOptions& opts);
#if defined(_WIN32)
    void set_d3d11_context(ID3D11Device* dev, ID3D11DeviceContext* ctx, uint64_t adapter_luid) {
        if (d3d_dev_ != dev) {
            video_tex_.destroy();
        }
        d3d_dev_ = dev;
        d3d_ctx_ = ctx;
        d3d_adapter_luid_ = adapter_luid;
    }
#endif
    void shutdown();

    void handle_sdl_event(const SDL_Event& ev, uint64_t now_ms);
    void tick_and_render(uint64_t now_ms);

    void set_tab(ActiveTab tab) { state_.tab = tab; }
    void set_theme(UiThemeMode mode);
    void set_lang(UiLang lang);
    void set_fullscreen(bool fs);

    uint16_t bound_video_port() const noexcept { return state_.telemetry.bound_video_port; }
    lvm::Monitor& monitor() noexcept { return monitor_; }
    AppState& state() noexcept { return state_; }
    const VideoTexture& video_texture() const noexcept { return video_tex_; }
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    ullc::UllcD3d11ReceiverEngine* ullc_engine() const noexcept { return ullc_engine_.get(); }
#endif

private:
    void refresh_backend_state(uint64_t now_ms);
    void restart_with_config(const LvmConfig& next, uint64_t now_ms);
    void save_snapshot(uint64_t now_ms);
    void save_ui_prefs() const;
    void load_ui_prefs();
    std::string ui_prefs_path() const;
    void render_toast(uint64_t now_ms, const StudioPalette& pal);

    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
#if defined(_WIN32)
    ID3D11Device* d3d_dev_ = nullptr;
    ID3D11DeviceContext* d3d_ctx_ = nullptr;
    uint64_t d3d_adapter_luid_ = 0;
#if defined(LVM_HAS_ULLC_D3D11)
    std::unique_ptr<ullc::UllcD3d11ReceiverEngine> ullc_engine_;
    uint16_t ullc_stream_id_ = 0;
    uint16_t ullc_port_ = 5100;
    uint64_t ullc_fps_prev_seq_ = 0;
    uint64_t ullc_fps_prev_ms_ = 0;
    double ullc_measured_fps_ = 0.0;
#endif
#endif
    lvm::Monitor monitor_;
    VideoTexture video_tex_;
    AppState state_;
    StudioFonts fonts_;
    bool theme_dirty_ = true;
    bool disable_config_io_ = false;
};

}  // namespace lvm::ui
