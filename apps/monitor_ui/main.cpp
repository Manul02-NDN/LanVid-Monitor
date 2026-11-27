// LanVid Monitor — Native Cross-Platform Desktop UI (macOS Metal / Windows D3D11 / Linux Vulkan-OpenGL)
// Zero-latency GPU video viewport + studio dark/light design system over lanvid_monitor_core.

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include <lanvid/lanvid.hpp>

#include "app/monitor_app.hpp"

namespace {

// Generates a crisp 16:9 studio broadcast color-bars + animated gradient test frame (BGRA8888)
// used only when launched with --demo-loopback for visual verification.
void fill_demo_frame(std::vector<uint8_t>& buf, int w, int h, int frame_idx, bool alt_palette) {
    buf.resize(size_t(w) * size_t(h) * 4u);
    static const uint8_t kBars[7][3] = {
        {210, 210, 210},  // White
        {40, 200, 220},   // Yellow
        {210, 205, 45},   // Cyan
        {65, 195, 70},    // Green
        {195, 65, 205},   // Magenta
        {55, 60, 215},    // Red
        {215, 75, 50},    // Blue
    };
    const int sweep_x = (frame_idx * 12) % w;
    for (int y = 0; y < h; ++y) {
        uint8_t* row = buf.data() + size_t(y) * size_t(w) * 4u;
        const bool lower_band = (y > (h * 3) / 4);
        for (int x = 0; x < w; ++x) {
            uint8_t b = 28, g = 30, r = 34;
            if (!lower_band) {
                const int bar = std::min(6, (x * 7) / w);
                const int idx = alt_palette ? (6 - bar) : bar;
                b = uint8_t(kBars[idx][0] * 0.72f);
                g = uint8_t(kBars[idx][1] * 0.72f);
                r = uint8_t(kBars[idx][2] * 0.72f);
            } else {
                const float t = float(x) / float(w);
                b = uint8_t(24 + t * (alt_palette ? 150.0f : 90.0f));
                g = uint8_t(26 + t * 110.0f);
                r = uint8_t(30 + t * (alt_palette ? 80.0f : 150.0f));
            }
            if (std::abs(x - sweep_x) < 6) {
                b = 245;
                g = 245;
                r = 248;
            }
            row[x * 4 + 0] = b;
            row[x * 4 + 1] = g;
            row[x * 4 + 2] = r;
            row[x * 4 + 3] = 255;
        }
    }
}

bool save_renderer_bmp(SDL_Renderer* renderer, const std::string& path) {
    SDL_Surface* surf = SDL_RenderReadPixels(renderer, nullptr);
    if (!surf) return false;
    const bool ok = SDL_SaveBMP(surf, path.c_str());
    SDL_DestroySurface(surf);
    return ok;
}

}  // namespace

int main(int argc, char** argv) {
    lvm::ui::AppLaunchOptions opts;
    bool demo_loopback = false;
    std::string capture_dir;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--theme" && i + 1 < argc) {
            const std::string t = argv[++i];
            opts.initial_theme = (t == "light") ? lvm::ui::UiThemeMode::Light : lvm::ui::UiThemeMode::Dark;
        } else if (arg == "--lang" && i + 1 < argc) {
            const std::string l = argv[++i];
            opts.initial_lang = (l == "en") ? lvm::ui::UiLang::En : lvm::ui::UiLang::Uk;
        } else if (arg == "--tab" && i + 1 < argc) {
            const std::string tab = argv[++i];
            if (tab == "sources") opts.initial_tab = lvm::ui::ActiveTab::Sources;
            else if (tab == "telemetry") opts.initial_tab = lvm::ui::ActiveTab::Telemetry;
            else opts.initial_tab = lvm::ui::ActiveTab::Monitor;
        } else if (arg == "--port" && i + 1 < argc) {
            opts.override_video_port = uint16_t(std::atoi(argv[++i]));
        } else if (arg == "--no-audio") {
            opts.disable_audio = true;
        } else if (arg == "--demo-loopback") {
            demo_loopback = true;
            opts.disable_config_io = true;
            opts.allow_ephemeral_port = true;
            opts.disable_audio = true;
        } else if (arg == "--capture-screenshots" && i + 1 < argc) {
            capture_dir = argv[++i];
            opts.disable_config_io = true;
        }
    }

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    const SDL_WindowFlags wflags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    SDL_Window* window = SDL_CreateWindow("LanVid Monitor", 1360, 840, wflags);
    if (!window) {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    SDL_SetWindowMinimumSize(window, 920, 580);

    SDL_Renderer* renderer = SDL_CreateRenderer(window, nullptr);
    if (!renderer) {
        std::fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    SDL_SetRenderVSync(renderer, 1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr;  // Layout is strictly managed by our studio design system

    ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer3_Init(renderer);

    lvm::ui::MonitorApp app;
    app.init(window, renderer, opts);

    // Optional built-in 2-source loopback generator for automated visual verification
    std::atomic<bool> stop_demo{false};
    std::thread demo_thread;
    if (demo_loopback) {
        const uint16_t port = app.bound_video_port();
        demo_thread = std::thread([port, &stop_demo]() {
            lanvid::Sender tx1;
            lanvid::Sender tx2;
            auto scfg = lanvid::Sender::default_config("127.0.0.1", port);
            scfg.width = 640;
            scfg.height = 360;
            scfg.fps = 30.0;
            scfg.quality = 85;
            scfg.codec = LV_CODEC_LANVID_DCT;
            tx1.start(scfg);
            tx2.start(scfg);

            std::vector<uint8_t> f1, f2;
            int idx = 0;
            while (!stop_demo.load(std::memory_order_acquire)) {
                fill_demo_frame(f1, 640, 360, idx, false);
                fill_demo_frame(f2, 640, 360, idx, true);
                tx1.push_frame(f1.data(), 640, 360);
                tx2.push_frame(f2.data(), 640, 360);
                ++idx;
                SDL_Delay(25);
            }
            tx1.stop();
            tx2.stop();
        });
    }

    bool running = true;
    int frame_count = 0;
    if (!capture_dir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(capture_dir, ec);
    }

    while (running) {
        const uint64_t now_ms = SDL_GetTicks();

        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            ImGui_ImplSDL3_ProcessEvent(&ev);
            if (ev.type == SDL_EVENT_QUIT) running = false;
            if (ev.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
                ev.window.windowID == SDL_GetWindowID(window)) {
                running = false;
            }
            app.handle_sdl_event(ev, now_ms);
        }

        // Automated screenshot capture sequence across tabs, settings cards & both themes when requested
        if (!capture_dir.empty()) {
            if (frame_count == 55) {
                app.set_tab(lvm::ui::ActiveTab::Monitor);
            } else if (frame_count == 75) {
                app.set_tab(lvm::ui::ActiveTab::Sources);
            } else if (frame_count == 95) {
                app.set_tab(lvm::ui::ActiveTab::Telemetry);
                app.state().pending_telemetry_scroll_y = 0.0f;
            } else if (frame_count == 112) {
                app.state().pending_telemetry_scroll_y = 920.0f;
            } else if (frame_count == 128) {
                app.set_theme(lvm::ui::UiThemeMode::Light);
                app.set_tab(lvm::ui::ActiveTab::Monitor);
            } else if (frame_count == 145) {
                app.set_lang(lvm::ui::UiLang::En);
                app.set_tab(lvm::ui::ActiveTab::Telemetry);
                app.state().pending_telemetry_scroll_y = 0.0f;
            } else if (frame_count == 162) {
                app.state().pending_telemetry_scroll_y = 920.0f;
            }
        }

        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();

        app.tick_and_render(now_ms);

        ImGui::Render();
        const auto& pal = lvm::ui::get_palette(app.state().theme);
        SDL_SetRenderScale(renderer, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
        SDL_SetRenderDrawColorFloat(renderer, pal.bg_canvas.x, pal.bg_canvas.y, pal.bg_canvas.z, 1.0f);
        SDL_RenderClear(renderer);
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);

        if (!capture_dir.empty()) {
            if (frame_count == 65) save_renderer_bmp(renderer, capture_dir + "/01_monitor_dark_uk.bmp");
            else if (frame_count == 85) save_renderer_bmp(renderer, capture_dir + "/02_sources_dark_uk.bmp");
            else if (frame_count == 105) save_renderer_bmp(renderer, capture_dir + "/03_telemetry_dark_uk.bmp");
            else if (frame_count == 120) save_renderer_bmp(renderer, capture_dir + "/04_settings_dark_uk.bmp");
            else if (frame_count == 137) save_renderer_bmp(renderer, capture_dir + "/05_monitor_light_uk.bmp");
            else if (frame_count == 154) save_renderer_bmp(renderer, capture_dir + "/06_telemetry_light_en.bmp");
            else if (frame_count == 170) {
                save_renderer_bmp(renderer, capture_dir + "/07_settings_light_en.bmp");
                running = false;
            }
        }

        SDL_RenderPresent(renderer);
        ++frame_count;
    }

    stop_demo.store(true, std::memory_order_release);
    if (demo_thread.joinable()) demo_thread.join();

    app.shutdown();
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();

    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
