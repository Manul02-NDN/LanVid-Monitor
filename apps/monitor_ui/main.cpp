// LanVid Monitor — Native Cross-Platform Desktop UI
//  - Windows x64: Native Direct3D 11 + DXGI 1.5 Flip-Model SwapChain with
//    DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING (Present(0, DXGI_PRESENT_ALLOW_TEARING)),
//    discrete GPU selection (Radeon RX 570 / obs_required_luid), and zero-copy
//    ULLC v12.2 3-slot KMT shared texture ring.
//  - macOS / Linux: SDL_Renderer (Metal / Vulkan / OpenGL).

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>

#if defined(_WIN32)
#include <d3d11.h>
#include <dxgi1_5.h>
#include <imgui_impl_dx11.h>
#if defined(LVM_HAS_ULLC_D3D11)
#include <ullc/d3d11_receiver.hpp>
#include <ullc/low_spec_uma.hpp>
#endif
#ifdef small
#undef small
#endif
#endif

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <lanvid/fs_utf8.hpp>
#include <string>
#include <thread>
#include <vector>

#include <lanvid/lanvid.hpp>

#include "app/monitor_app.hpp"

namespace {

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
    if (!renderer) return false;
    SDL_Surface* surf = SDL_RenderReadPixels(renderer, nullptr);
    if (!surf) return false;
    const bool ok = SDL_SaveBMP(surf, path.c_str());
    SDL_DestroySurface(surf);
    return ok;
}

#if defined(_WIN32)
struct Win32D3d11Presenter {
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    IDXGISwapChain1* swap_chain = nullptr;
    ID3D11Texture2D* offscreen_tex = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    uint64_t adapter_luid = 0;
    std::string adapter_name;
    bool allow_tearing = false;
    bool headless_session0 = false;
    uint64_t tearing_presents = 0;
    uint64_t event_wake_presents = 0;
    uint32_t display_hz = 0;
    uint32_t display_max_hz = 0;

    bool create_rtv() {
        if (rtv) { rtv->Release(); rtv = nullptr; }
        ID3D11Texture2D* back_buf = nullptr;
        if (FAILED(swap_chain->GetBuffer(0, __uuidof(ID3D11Texture2D),
                                         reinterpret_cast<void**>(&back_buf))) ||
            !back_buf) {
            return false;
        }
        const HRESULT hr = device->CreateRenderTargetView(back_buf, nullptr, &rtv);
        back_buf->Release();
        return SUCCEEDED(hr) && rtv != nullptr;
    }

    bool init(SDL_Window* window, uint64_t preferred_luid, bool want_tearing = false) {
        HWND hwnd = static_cast<HWND>(SDL_GetPointerProperty(
            SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));

        IDXGIFactory2* fac2 = nullptr;
        if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&fac2))) || !fac2) {
            return false;
        }

        DEVMODEW dm_cur{};
        dm_cur.dmSize = sizeof(dm_cur);
        if (::EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm_cur)) {
            display_hz = dm_cur.dmDisplayFrequency;
            display_max_hz = display_hz;
            DEVMODEW dm_it{};
            dm_it.dmSize = sizeof(dm_it);
            for (DWORD mi = 0; ::EnumDisplaySettingsW(nullptr, mi, &dm_it); ++mi) {
                if (dm_it.dmPelsWidth == dm_cur.dmPelsWidth &&
                    dm_it.dmPelsHeight == dm_cur.dmPelsHeight &&
                    dm_it.dmDisplayFrequency > display_max_hz) {
                    display_max_hz = dm_it.dmDisplayFrequency;
                }
            }
        }

        IDXGIFactory5* fac5 = nullptr;
        allow_tearing = false;
        if (want_tearing &&
            SUCCEEDED(fac2->QueryInterface(__uuidof(IDXGIFactory5), reinterpret_cast<void**>(&fac5))) && fac5) {
            BOOL tearing_ok = FALSE;
            if (SUCCEEDED(fac5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,
                                                    &tearing_ok, sizeof(tearing_ok)))) {
                allow_tearing = (tearing_ok == TRUE);
            }
            fac5->Release();
        }

        // Low-Spec UMA Tier detection (<= 2 logical CPUs or <= 4.5 GB RAM):
        // Pin to DXGI[0] UMA adapter when present to eliminate legacy dGPU busy-spin and Optimus copies.
        bool low_spec_prefer_dxgi0 = false;
        uint64_t dxgi0_uma_luid = 0;
#if defined(LVM_HAS_ULLC_D3D11)
        {
            ullc::LowSpecHostProfile hp = ullc::detect_win32_cpu_ram_profile();
            ullc::populate_dxgi_profile(fac2, hp);
            const ullc::LowSpecUmaPolicy pol = ullc::evaluate_low_spec_uma_policy(hp);
            low_spec_prefer_dxgi0 = pol.prefer_dxgi0_uma && (hp.dxgi0_luid != 0ull);
            dxgi0_uma_luid = hp.dxgi0_luid;
        }
#endif

        // Select preferred OBS LUID if published, else DXGI[0] UMA on low-spec dual-GPU laptops,
        // else discrete GPU with max DedicatedVideoMemory (e.g. Radeon RX 570).
        IDXGIAdapter1* best_adapter = nullptr;
        SIZE_T best_vram = 0;
        for (UINT idx = 0;; ++idx) {
            IDXGIAdapter1* cand = nullptr;
            if (fac2->EnumAdapters1(idx, &cand) == DXGI_ERROR_NOT_FOUND) break;
            DXGI_ADAPTER_DESC1 desc{};
            cand->GetDesc1(&desc);
            if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) {
                cand->Release();
                continue;
            }
            const uint64_t cand_luid =
                (uint64_t(uint32_t(desc.AdapterLuid.HighPart)) << 32u) | uint64_t(desc.AdapterLuid.LowPart);
            if (preferred_luid != 0 && cand_luid == preferred_luid) {
                if (best_adapter) best_adapter->Release();
                best_adapter = cand;
                break;
            }
            if (preferred_luid == 0 && low_spec_prefer_dxgi0 && cand_luid == dxgi0_uma_luid) {
                if (best_adapter) best_adapter->Release();
                best_adapter = cand;
                break;
            }
            if (!best_adapter || desc.DedicatedVideoMemory > best_vram) {
                if (best_adapter) best_adapter->Release();
                best_adapter = cand;
                best_vram = desc.DedicatedVideoMemory;
            } else {
                cand->Release();
            }
        }

        const D3D_FEATURE_LEVEL fls[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
        D3D_FEATURE_LEVEL got_fl = D3D_FEATURE_LEVEL_11_0;
        const HRESULT hr_dev = D3D11CreateDevice(
            best_adapter,
            best_adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE,
            nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            fls, 2, D3D11_SDK_VERSION,
            &device, &got_fl, &ctx);

        if (best_adapter) {
            DXGI_ADAPTER_DESC1 desc{};
            best_adapter->GetDesc1(&desc);
            adapter_luid =
                (uint64_t(uint32_t(desc.AdapterLuid.HighPart)) << 32u) | uint64_t(desc.AdapterLuid.LowPart);
            char mb[256]{};
            WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, mb, int(sizeof(mb)) - 1, nullptr, nullptr);
            adapter_name = mb;
            best_adapter->Release();
        }

        if (FAILED(hr_dev) || !device || !ctx) {
            fac2->Release();
            shutdown();
            return false;
        }

        IDXGIDevice1* dxgi_dev1 = nullptr;
        if (SUCCEEDED(device->QueryInterface(__uuidof(IDXGIDevice1), reinterpret_cast<void**>(&dxgi_dev1))) &&
            dxgi_dev1) {
            dxgi_dev1->SetMaximumFrameLatency(1);
            dxgi_dev1->Release();
        }

        int w = 1360, h = 840;
        SDL_GetWindowSizeInPixels(window, &w, &h);
        DXGI_SWAP_CHAIN_DESC1 sd{};
        sd.Width = UINT(std::max(1, w));
        sd.Height = UINT(std::max(1, h));
        sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = allow_tearing ? 2u : 3u;
        sd.Scaling = DXGI_SCALING_NONE;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        sd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        sd.Flags = allow_tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0u;

        HRESULT hr_sc = hwnd ? fac2->CreateSwapChainForHwnd(device, hwnd, &sd, nullptr, nullptr, &swap_chain) : E_FAIL;
        if (FAILED(hr_sc) && hwnd) {
            sd.Scaling = DXGI_SCALING_STRETCH;
            hr_sc = fac2->CreateSwapChainForHwnd(device, hwnd, &sd, nullptr, nullptr, &swap_chain);
        }
        if (hwnd) fac2->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
        fac2->Release();

        if (SUCCEEDED(hr_sc) && swap_chain && create_rtv()) {
            return true;
        }

        // Session-0 / headless SSH fallback: keep hardware discrete GPU device (`Radeon RX 570`)
        // with an offscreen BGRA8 render target so D3D11 ImGui + Zero-Copy OpenSharedResource run natively!
        if (swap_chain) { swap_chain->Release(); swap_chain = nullptr; }
        D3D11_TEXTURE2D_DESC otd{};
        otd.Width = sd.Width;
        otd.Height = sd.Height;
        otd.MipLevels = 1;
        otd.ArraySize = 1;
        otd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        otd.SampleDesc.Count = 1;
        otd.Usage = D3D11_USAGE_DEFAULT;
        otd.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(device->CreateTexture2D(&otd, nullptr, &offscreen_tex)) || !offscreen_tex ||
            FAILED(device->CreateRenderTargetView(offscreen_tex, nullptr, &rtv)) || !rtv) {
            shutdown();
            return false;
        }
        headless_session0 = true;
        return true;
    }

    void resize(int w, int h) {
        if (!swap_chain || w <= 0 || h <= 0) return;
        if (rtv) { rtv->Release(); rtv = nullptr; }
        swap_chain->ResizeBuffers(0, UINT(w), UINT(h), DXGI_FORMAT_UNKNOWN,
                                  allow_tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0u);
        create_rtv();
    }

    HRESULT present() {
        if (headless_session0) {
            ctx->Flush();
            return S_OK;
        }
        if (!swap_chain) return E_FAIL;
        const UINT sync_interval = allow_tearing ? 0u : 1u;
        const UINT flags = allow_tearing ? DXGI_PRESENT_ALLOW_TEARING : 0u;
        const HRESULT hr = swap_chain->Present(sync_interval, flags);
        if (SUCCEEDED(hr) && allow_tearing) {
            ++tearing_presents;
        }
        return hr;
    }

    void shutdown() {
        if (rtv) { rtv->Release(); rtv = nullptr; }
        if (offscreen_tex) { offscreen_tex->Release(); offscreen_tex = nullptr; }
        if (swap_chain) { swap_chain->Release(); swap_chain = nullptr; }
        if (ctx) { ctx->Release(); ctx = nullptr; }
        if (device) { device->Release(); device = nullptr; }
    }
};
#endif

}  // namespace

int main(int argc, char** argv) {
    lvm::ui::AppLaunchOptions opts;
    bool demo_loopback = false;
    bool opt_allow_tearing = false;
#if defined(_WIN32) && defined(LVM_HAS_ULLC_D3D11)
    {
        const auto hp = ullc::detect_win32_cpu_ram_profile();
        if (ullc::evaluate_low_spec_uma_policy(hp).prefer_allow_tearing) {
            opt_allow_tearing = true;
        }
    }
#endif
    std::string capture_dir;
    double run_seconds = 0.0;
    std::string stats_out_path;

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
        } else if (arg == "--ullc-stream" && i + 1 < argc) {
            opts.ullc_stream_id = uint16_t(std::max(1, std::atoi(argv[++i])));
            opts.disable_config_io = true;
        } else if (arg == "--ullc-port" && i + 1 < argc) {
            opts.ullc_port = uint16_t(std::atoi(argv[++i]));
            if (opts.ullc_stream_id == 0) opts.ullc_stream_id = 1;
            opts.disable_config_io = true;
        } else if (arg == "--ullc-audit-hash") {
            opts.ullc_audit_hash = true;
        } else if (arg == "--tearing") {
            opt_allow_tearing = true;
        } else if (arg == "--fullscreen") {
            opts.initial_fullscreen = true;
        } else if (arg == "--run-seconds" && i + 1 < argc) {
            run_seconds = std::atof(argv[++i]);
        } else if (arg == "--stats-out" && i + 1 < argc) {
            stats_out_path = argv[++i];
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
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
        if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
            std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
            return 1;
        }
    }

    const SDL_WindowFlags wflags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    SDL_Window* window = SDL_CreateWindow("LanVid Monitor", 1360, 840, wflags);
    if (!window) {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    SDL_SetWindowMinimumSize(window, 920, 580);
#if defined(_WIN32)
    if (HWND hwnd_ic = static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr))) {
        HINSTANCE hi = GetModuleHandleW(nullptr);
        if (HICON hb = static_cast<HICON>(LoadImageW(hi, L"IDI_ICON1", IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR)))
            SendMessageW(hwnd_ic, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hb));
        if (HICON hs = static_cast<HICON>(LoadImageW(hi, L"IDI_ICON1", IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR)))
            SendMessageW(hwnd_ic, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hs));
    }
#endif

    SDL_Renderer* renderer = nullptr;
    bool using_native_d3d11 = false;
#if defined(_WIN32)
    Win32D3d11Presenter d3d11_pres;
    uint64_t preferred_obs_luid = 0;
#if defined(LVM_HAS_ULLC_D3D11)
    {
        ullc::UllcSharedTdmaRegistry tdma_probe;
        if (tdma_probe.open()) {
            LARGE_INTEGER qpc{}, freq{};
            QueryPerformanceFrequency(&freq);
            QueryPerformanceCounter(&qpc);
            const uint64_t now_ns =
                (freq.QuadPart > 0)
                    ? uint64_t((double(qpc.QuadPart) * 1e9) / double(freq.QuadPart))
                    : 0ull;
            preferred_obs_luid = tdma_probe.query_obs_required_luid(now_ns);
        }
    }
#endif
    if (capture_dir.empty() && d3d11_pres.init(window, preferred_obs_luid, opt_allow_tearing)) {
        using_native_d3d11 = true;
    }
#endif

    if (!using_native_d3d11) {
        renderer = SDL_CreateRenderer(window, nullptr);
        if (!renderer) {
            std::fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
            SDL_DestroyWindow(window);
            SDL_Quit();
            return 1;
        }
        SDL_SetRenderVSync(renderer, 1);
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr;

#if defined(_WIN32)
    if (using_native_d3d11) {
        ImGui_ImplSDL3_InitForD3D(window);
        ImGui_ImplDX11_Init(d3d11_pres.device, d3d11_pres.ctx);
    } else
#endif
    {
        ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
        ImGui_ImplSDLRenderer3_Init(renderer);
    }

    lvm::ui::MonitorApp app;
#if defined(_WIN32)
    if (using_native_d3d11) {
        app.set_d3d11_context(d3d11_pres.device, d3d11_pres.ctx, d3d11_pres.adapter_luid,
                              d3d11_pres.allow_tearing);
    }
#endif
    app.init(window, renderer, opts);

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
    [[maybe_unused]] uint64_t last_waited_ullc_seq = 0;
    const uint64_t start_ticks_ms = SDL_GetTicks();
    if (!capture_dir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(capture_dir, ec);
    }

    while (running) {
        const uint64_t now_ms = SDL_GetTicks();
        if (run_seconds > 0.0 && double(now_ms - start_ticks_ms) >= run_seconds * 1000.0) {
            break;
        }

        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            ImGui_ImplSDL3_ProcessEvent(&ev);
            if (ev.type == SDL_EVENT_QUIT) running = false;
            if (ev.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
                ev.window.windowID == SDL_GetWindowID(window)) {
                running = false;
            }
#if defined(_WIN32)
            if (using_native_d3d11 && ev.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED &&
                ev.window.windowID == SDL_GetWindowID(window)) {
                d3d11_pres.resize(ev.window.data1, ev.window.data2);
            }
#endif
            app.handle_sdl_event(ev, now_ms);
        }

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

#if defined(_WIN32)
        if (using_native_d3d11) {
#if defined(LVM_HAS_ULLC_D3D11)
            if (auto* ue_chk = app.active_display_ullc_engine()) {
                const uint64_t eng_luid = ue_chk->stats().adapter_luid;
                if (eng_luid != 0ull && eng_luid != d3d11_pres.adapter_luid) {
                    app.set_d3d11_context(nullptr, nullptr, 0ull);
                    ImGui_ImplDX11_Shutdown();
                    d3d11_pres.shutdown();
                    if (d3d11_pres.init(window, eng_luid, opt_allow_tearing)) {
                        ImGui_ImplDX11_Init(d3d11_pres.device, d3d11_pres.ctx);
                        app.set_d3d11_context(d3d11_pres.device, d3d11_pres.ctx, d3d11_pres.adapter_luid,
                                              d3d11_pres.allow_tearing);
                    }
                }
            }
#endif
            ImGui_ImplDX11_NewFrame();
        } else
#endif
        {
            ImGui_ImplSDLRenderer3_NewFrame();
        }
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();

        app.tick_and_render(now_ms);

        ImGui::Render();
        const auto& pal = lvm::ui::get_palette(app.state().theme);

#if defined(_WIN32)
        if (using_native_d3d11) {
            const float clear_col[4] = {pal.bg_canvas.x, pal.bg_canvas.y, pal.bg_canvas.z, 1.0f};
            d3d11_pres.ctx->OMSetRenderTargets(1, &d3d11_pres.rtv, nullptr);
            d3d11_pres.ctx->ClearRenderTargetView(d3d11_pres.rtv, clear_col);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            const HRESULT hr_p = d3d11_pres.present();
            if (hr_p == DXGI_STATUS_OCCLUDED || d3d11_pres.headless_session0) {
                SDL_Delay(16);
            } else if (d3d11_pres.allow_tearing) {
#if defined(LVM_HAS_ULLC_D3D11)
                if (auto* ue = app.active_display_ullc_engine()) {
                    SDL_PumpEvents();
                    if (!SDL_HasEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST)) {
                        const auto& disp_tex = app.active_display_video_texture();
                        const uint64_t cur_seq = std::max(disp_tex.last_seq(), last_waited_ullc_seq);
                        if (ue->wait_for_shared_frame(cur_seq, 8u)) {
                            ++d3d11_pres.event_wake_presents;
                            last_waited_ullc_seq = std::max(cur_seq + 1u, ue->stats().frames_reconstructed);
                        }
                    }
                } else
#endif
                if (!app.active_display_video_texture().has_frame()) {
                    SDL_Delay(8);
                } else {
                    SDL_Delay(1);
                }
            }
        } else
#endif
        {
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
        }
        ++frame_count;
    }

    if (!stats_out_path.empty()) {
        std::ofstream out = lanvid::fs::open_ofstream_utf8(stats_out_path, std::ios::trunc);
        if (out.is_open()) {
            out << "render_frames=" << frame_count << "\n";
            out << "video_has_frame=" << (app.video_texture().has_frame() ? 1 : 0) << "\n";
            out << "video_last_seq=" << app.video_texture().last_seq() << "\n";
            out << "video_kmt_handle=0x" << std::hex << app.video_texture().active_shared_kmt_handle()
                << std::dec << "\n";
#if defined(_WIN32)
            out << "using_native_d3d11=" << (using_native_d3d11 ? 1 : 0) << "\n";
            out << "adapter_name=" << d3d11_pres.adapter_name << "\n";
            out << "adapter_luid=0x" << std::hex << d3d11_pres.adapter_luid << std::dec << "\n";
            out << "allow_tearing=" << (d3d11_pres.allow_tearing ? 1 : 0) << "\n";
            out << "tearing_presents=" << d3d11_pres.tearing_presents << "\n";
            out << "event_wake_presents=" << d3d11_pres.event_wake_presents << "\n";
            out << "display_hz=" << d3d11_pres.display_hz << "\n";
            out << "display_max_hz=" << d3d11_pres.display_max_hz << "\n";
#if defined(LVM_HAS_ULLC_D3D11)
            if (auto* ue = app.active_display_ullc_engine()) {
                const auto ust = ue->stats();
                out << "ullc_is_primary=" << (ust.is_primary ? 1 : 0) << "\n";
                out << "ullc_rx_packets=" << ust.rx_packets << "\n";
                out << "ullc_frames_reconstructed=" << ust.frames_reconstructed << "\n";
                out << "ullc_frame_event_signals=" << ust.frame_event_signals << "\n";
                out << "ullc_effective_tally=" << unsigned(ust.effective_tally) << "\n";
                out << "ullc_active_tdma_hold_us=" << ust.active_tdma_hold_us << "\n";
                out << "ullc_takeover_events=" << ust.takeover_events << "\n";
            }
#endif
#endif
        }
    }

    stop_demo.store(true, std::memory_order_release);
    if (demo_thread.joinable()) demo_thread.join();

    app.shutdown();
#if defined(_WIN32)
    if (using_native_d3d11) {
        ImGui_ImplDX11_Shutdown();
    } else
#endif
    {
        ImGui_ImplSDLRenderer3_Shutdown();
    }
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();

#if defined(_WIN32)
    d3d11_pres.shutdown();
#endif
    if (renderer) SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
