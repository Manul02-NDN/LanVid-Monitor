#pragma once
// MonitorApp: top-level native UI controller binding lvm::Monitor backend to SDL3 + Dear ImGui views.

#include <SDL3/SDL.h>
#include <cstdint>
#include <string>

#include "app/app_state.hpp"
#include "app/video_texture.hpp"
#include "lanvid_monitor/monitor_engine.hpp"
#include "theme/studio_theme.hpp"

namespace lvm::ui {

struct AppLaunchOptions {
    UiThemeMode initial_theme = UiThemeMode::Dark;
    UiLang initial_lang = UiLang::Uk;
    ActiveTab initial_tab = ActiveTab::Monitor;
    bool disable_config_io = false;
    bool allow_ephemeral_port = false;
    uint16_t override_video_port = 0;
    bool disable_audio = false;
};

class MonitorApp {
public:
    MonitorApp() = default;
    ~MonitorApp() { shutdown(); }

    bool init(SDL_Window* window, SDL_Renderer* renderer, const AppLaunchOptions& opts);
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
    lvm::Monitor monitor_;
    VideoTexture video_tex_;
    AppState state_;
    StudioFonts fonts_;
    bool theme_dirty_ = true;
    bool disable_config_io_ = false;
};

}  // namespace lvm::ui
