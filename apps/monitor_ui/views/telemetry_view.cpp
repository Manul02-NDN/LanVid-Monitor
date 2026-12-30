#include "views/telemetry_view.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <imgui.h>

#include "theme/i18n.hpp"
#include "theme/studio_icons.hpp"
#include "theme/studio_widgets.hpp"

namespace lvm::ui {

namespace {

void draw_setting_row_header(const char* title, const char* sub, const StudioPalette& pal,
                             const StudioFonts& fonts) {
    ImGui::TextColored(pal.text_primary, "%s", title);
    if (sub && *sub) {
        if (fonts.small) ImGui::PushFont(fonts.small);
        ImGui::TextColored(pal.text_muted, "%s", sub);
        if (fonts.small) ImGui::PopFont();
    }
}

}  // namespace

void render_telemetry_view(AppState& state, const StudioPalette& pal, const StudioFonts& fonts,
                           const TelemetryViewCallbacks& cbs) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::BeginChild("##telemetry_scroll", ImGui::GetContentRegionAvail(), false);
    ImGui::PopStyleVar();

    if (state.pending_telemetry_scroll_y >= 0.0f) {
        ImGui::SetScrollY(state.pending_telemetry_scroll_y);
        state.pending_telemetry_scroll_y = -1.0f;
    }

    const float full_w = ImGui::GetContentRegionAvail().x;
    const float content_w = std::min(1280.0f, std::max(700.0f, full_w - 56.0f));
    const float margin_x = std::max(20.0f, (full_w - content_w) * 0.5f);

    ImGui::SetCursorPos(ImVec2(margin_x, 22.0f));
    ImGui::BeginGroup();

    const LvmTelemetry& tel = state.telemetry;

    // ---- Page Title ----
    if (fonts.title) ImGui::PushFont(fonts.title);
    ImGui::TextColored(pal.text_primary, "%s", tr(state.lang, Str::TelemetryPageTitle));
    if (fonts.title) ImGui::PopFont();
    ImGui::TextColored(pal.text_muted, "%s", tr(state.lang, Str::TelemetryPageSubtitle));
    ImGui::Dummy(ImVec2(0.0f, 16.0f));

    // ---- Section 1: Network Monitoring & Telemetry Header (matches Screenshot 3) ----
    const ImVec2 sec_p = ImGui::GetCursorScreenPos();
    if (fonts.regular) ImGui::PushFont(fonts.regular);
    ImGui::TextColored(pal.text_secondary, "%s", tr(state.lang, Str::SectionNetTelemetry));
    if (fonts.regular) ImGui::PopFont();

    char proto_pill[96];
    std::snprintf(proto_pill, sizeof(proto_pill), "LanVid LVSP v1 · %s %u",
                  state.lang == UiLang::Uk ? "Порт" : "Port", unsigned(tel.bound_video_port));
    const char* idr_lbl = tr(state.lang, Str::BtnRequestIdr);
    const char* rst_lbl = tr(state.lang, Str::BtnResetCounters);
    const float idr_w = ImGui::CalcTextSize(idr_lbl).x + 22.0f;
    const float rst_w = ImGui::CalcTextSize(rst_lbl).x + 22.0f;
    if (fonts.small) ImGui::PushFont(fonts.small);
    const float pill_w = ImGui::CalcTextSize(proto_pill).x + 16.0f;
    if (fonts.small) ImGui::PopFont();

    ImGui::SetCursorScreenPos(
        ImVec2(sec_p.x + content_w - (pill_w + 8.0f + idr_w + 8.0f + rst_w), sec_p.y - 3.0f));
    studio_badge(proto_pill, pal.accent_blue_bg, pal.accent_blue_text, fonts);
    ImGui::SameLine(0.0f, 8.0f);
    if (state.ullc_active) ImGui::BeginDisabled();  // ULLC: no IDR keyframes
    if (studio_secondary_button("##tel_idr", idr_lbl, pal, 26.0f, idr_w)) {
        if (cbs.on_request_idr) cbs.on_request_idr();
    }
    if (state.ullc_active) ImGui::EndDisabled();
    ImGui::SameLine(0.0f, 8.0f);
    if (studio_secondary_button("##tel_rst", rst_lbl, pal, 26.0f, rst_w)) {
        if (cbs.on_reset_counters) cbs.on_reset_counters();
    }

    ImGui::SetCursorScreenPos(ImVec2(sec_p.x, sec_p.y + 30.0f));

    // ---- 4 KPI Cards Row (pixel-exact layout from Screenshots 3 & 4) ----
    const float kpi_gap = 12.0f;
    const float kpi_w = (content_w - kpi_gap * 3.0f) * 0.25f;
    const float kpi_h = 114.0f;

    const uint64_t disp_pkts = (tel.packets_total >= state.base_packets_total)
                                   ? (tel.packets_total - state.base_packets_total)
                                   : tel.packets_total;
    const uint64_t disp_fec = (tel.fec_recovered >= state.base_fec_recovered)
                                  ? (tel.fec_recovered - state.base_fec_recovered)
                                  : tel.fec_recovered;
    const uint64_t disp_conc = (tel.frames_concealed >= state.base_frames_concealed)
                                   ? (tel.frames_concealed - state.base_frames_concealed)
                                   : tel.frames_concealed;
    const uint64_t disp_frames = (tel.frames_delivered >= state.base_frames_delivered)
                                     ? (tel.frames_delivered - state.base_frames_delivered)
                                     : tel.frames_delivered;

    char v_mbps[32], b_pps[32], sub_mbps[96];
    std::snprintf(v_mbps, sizeof(v_mbps), "%.1f", tel.bitrate_mbps);
    if (disp_pkts > 0) {
        std::snprintf(b_pps, sizeof(b_pps), "%llu pkt", static_cast<unsigned long long>(disp_pkts));
    } else if (disp_frames > 0) {
        std::snprintf(b_pps, sizeof(b_pps), "%llu fr", static_cast<unsigned long long>(disp_frames));
    } else {
        std::snprintf(b_pps, sizeof(b_pps), "0 pkt");
    }
    std::snprintf(sub_mbps, sizeof(sub_mbps), "RX %.1f %s · %s%s", tel.bitrate_mbps,
                  tr(state.lang, Str::UnitMbps), tel.codec_name[0] ? tel.codec_name : "DCT",
                  tel.codec_is_hardware ? " HW" : "");
    studio_kpi_card("##kpi_bitrate", kpi_w, kpi_h, tr(state.lang, Str::KpiVideoTraffic), b_pps,
                    v_mbps, tr(state.lang, Str::UnitMbps), sub_mbps,
                    std::clamp(float(tel.bitrate_mbps / 60.0), 0.08f, 1.0f), pal.accent_blue, pal, fonts);

    ImGui::SameLine(0.0f, kpi_gap);
    char v_lat[32], sub_lat[96];
    const double eff_buf_ms = (tel.effective_playout_ms > 0.01) ? tel.effective_playout_ms
                                                                : double(tel.playout_delay_ms);
    const double total_lat_ms = tel.latency_p50_ms + eff_buf_ms;
    std::snprintf(v_lat, sizeof(v_lat), "%.1f", total_lat_ms);
    std::snprintf(sub_lat, sizeof(sub_lat),
                  state.lang == UiLang::Uk ? "Мережа %.1f мс · Буфер %.0f мс (%u кд)"
                                           : "Net %.1f ms · Buf %.0f ms (%u fr)",
                  tel.latency_p50_ms, eff_buf_ms, unsigned(tel.playout_queued_frames));
    bool kpi_mode_clicked = false;
    studio_kpi_card("##kpi_latency", kpi_w, kpi_h, tr(state.lang, Str::KpiLatencyBuffer),
                    state.ullc_active ? "Zero-Buf"
                                      : (tel.playout_fixed_mode ? tr(state.lang, Str::BadgeFixed) : tr(state.lang, Str::BadgeAuto)),
                    v_lat, tr(state.lang, Str::UnitMs), sub_lat,
                    std::clamp(float(total_lat_ms / 250.0), 0.08f, 1.0f), pal.accent_purple, pal, fonts,
                    !state.ullc_active, &kpi_mode_clicked, tel.playout_fixed_mode != 0);
    if (!state.ullc_active && kpi_mode_clicked && cbs.on_playout_changed) {
        cbs.on_playout_changed(state.config.playout_delay_ms, state.config.playout_fixed_mode == 0);
    }

    ImGui::SameLine(0.0f, kpi_gap);
    char v_loss[32], b_fec[32], sub_loss[96];
    std::snprintf(v_loss, sizeof(v_loss), "%.2f", tel.packet_loss_pct);
    if (disp_pkts > 0) {
        std::snprintf(b_fec, sizeof(b_fec), "%llu/%llu", static_cast<unsigned long long>(disp_fec),
                      static_cast<unsigned long long>(disp_pkts));
    } else {
        std::snprintf(b_fec, sizeof(b_fec), "FEC %llu", static_cast<unsigned long long>(disp_fec));
    }
    std::snprintf(sub_loss, sizeof(sub_loss), "%s: %llu · FEC: %llu",
                  tr(state.lang, Str::ChipConcealed),
                  static_cast<unsigned long long>(disp_conc),
                  static_cast<unsigned long long>(disp_fec));
    const ImVec4 loss_col = (tel.packet_loss_pct < 0.5) ? pal.accent_green
                                                        : ((tel.packet_loss_pct < 3.0) ? pal.accent_amber : pal.accent_red);
    studio_kpi_card("##kpi_loss", kpi_w, kpi_h, tr(state.lang, Str::KpiLossFec), b_fec,
                    v_loss, "%", sub_loss, std::clamp(1.0f - float(tel.packet_loss_pct / 10.0), 0.1f, 1.0f),
                    loss_col, pal, fonts);

    ImGui::SameLine(0.0f, kpi_gap);
    char v_fps[32], b_res[32], sub_fps[96];
    std::snprintf(v_fps, sizeof(v_fps), "%.1f", tel.fps);
    if (tel.width > 0 && tel.height > 0) std::snprintf(b_res, sizeof(b_res), "%dx%d", tel.width, tel.height);
    else std::snprintf(b_res, sizeof(b_res), "LanVid");
    const uint64_t up_s = tel.signal_uptime_ms / 1000ull;
    std::snprintf(sub_fps, sizeof(sub_fps), "%llu fr · %02llu:%02llu",
                  static_cast<unsigned long long>(disp_frames),
                  static_cast<unsigned long long>(up_s / 60ull),
                  static_cast<unsigned long long>(up_s % 60ull));
    studio_kpi_card("##kpi_fps", kpi_w, kpi_h, tr(state.lang, Str::KpiFrameRate), b_res,
                    v_fps, tr(state.lang, Str::UnitFps), sub_fps,
                    std::clamp(float(tel.fps / 60.0), 0.08f, 1.0f), pal.accent_green, pal, fonts);

    ImGui::Dummy(ImVec2(0.0f, 14.0f));

    // ---- Real-Time Multi-Series Telemetry Chart Card ----
    studio_telemetry_chart_card("##live_chart", content_w, 246.0f, state.history, tel,
                                state.lang, pal, fonts);

    ImGui::Dummy(ImVec2(0.0f, 18.0f));

    // ---- Section 2: Studio Audio Monitor Card (matches Screenshot 3 fader & VU strip) ----
    if (begin_studio_card("##audio_monitor_card", ImVec2(content_w, 0.0f), pal, 18.0f, 14.0f, true)) {
        const float aw = ImGui::GetContentRegionAvail().x;
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(pal.text_primary, "%s", tr(state.lang, Str::SectionAudioControl));

        // Right-aligned Audio Output Device selector
        const float lbl_dev_w = ImGui::CalcTextSize(tr(state.lang, Str::LabelOutputDevice)).x;
        ImGui::SameLine(std::max(200.0f, 18.0f + aw - (lbl_dev_w + 8.0f + 240.0f)));
        ImGui::TextColored(pal.text_muted, "%s", tr(state.lang, Str::LabelOutputDevice));
        ImGui::SameLine(0.0f, 8.0f);
        ImGui::SetNextItemWidth(240.0f);
        std::string cur_dev_name = tr(state.lang, Str::OutputDeviceDefault);
        for (const auto& d : state.audio_devices) {
            if ((state.config.audio_device_id[0] != '\0' && std::strcmp(d.id, state.config.audio_device_id) == 0) ||
                (state.config.audio_device_id[0] == '\0' && d.is_default)) {
                cur_dev_name = d.name;
                break;
            }
        }
        if (ImGui::BeginCombo("##audio_dev_combo", cur_dev_name.c_str())) {
            if (ImGui::Selectable(tr(state.lang, Str::OutputDeviceDefault),
                                  state.config.audio_device_id[0] == '\0')) {
                if (cbs.on_audio_device_changed) cbs.on_audio_device_changed("");
            }
            for (const auto& d : state.audio_devices) {
                const bool sel = (std::strcmp(d.id, state.config.audio_device_id) == 0);
                if (ImGui::Selectable(d.name, sel)) {
                    if (cbs.on_audio_device_changed) cbs.on_audio_device_changed(d.id);
                }
            }
            ImGui::EndCombo();
        }

        ImGui::Dummy(ImVec2(0.0f, 10.0f));

        // Master vertical stereo fader + status summary side-by-side
        float vol = state.config.audio_volume;
        bool muted = (state.config.audio_muted != 0);
        if (studio_audio_fader_vertical("##master_fader", tr(state.lang, Str::LabelMaster),
                                        tel.audio_peak_l_dbfs, tel.audio_peak_r_dbfs,
                                        &vol, &muted, pal, fonts)) {
            if (vol != state.config.audio_volume && cbs.on_volume_changed) cbs.on_volume_changed(vol);
            if ((muted ? 1 : 0) != state.config.audio_muted && cbs.on_mute_changed) cbs.on_mute_changed(muted);
        }

        ImGui::SameLine(0.0f, 24.0f);
        ImGui::BeginGroup();
        ImGui::Dummy(ImVec2(0.0f, 22.0f));
        if (tel.audio_output_active) {
            studio_badge("48 kHz Stereo PCM · Active", pal.accent_green_bg, pal.accent_green_text, fonts);
        } else {
            studio_badge(tr(state.lang, Str::AudioUnavailableDemux), pal.bg_pill_track, pal.text_secondary, fonts);
        }
        ImGui::Dummy(ImVec2(0.0f, 10.0f));
        ImGui::TextColored(pal.text_secondary, "Audio Bitrate: %.1f kbps  ·  Buffer: %.1f ms",
                           tel.audio_kbps, tel.audio_buffer_ms);
        ImGui::TextColored(pal.text_muted, "L: %.1f dBFS  ·  R: %.1f dBFS  ·  Packets: %llu",
                           tel.audio_peak_l_dbfs, tel.audio_peak_r_dbfs,
                           static_cast<unsigned long long>(tel.audio_packets));
        ImGui::EndGroup();
    }
    end_studio_card();

    ImGui::Dummy(ImVec2(0.0f, 18.0f));

    // ---- Section 3: 2-Column Settings Cards (EXACT match to Screenshot 4) ----
    const float col_gap = 16.0f;
    const float col_w = (content_w - col_gap) * 0.5f;
    const ImVec2 sc_top = ImGui::GetCursorScreenPos();

    // LEFT SETTINGS CARD: Quality & Latency
    ImGui::BeginGroup();
    if (fonts.small) ImGui::PushFont(fonts.small);
    ImGui::TextColored(pal.text_secondary, "%s", tr(state.lang, Str::CardQualityLatency));
    if (fonts.small) ImGui::PopFont();
    ImGui::Dummy(ImVec2(0.0f, 4.0f));

    if (begin_studio_card("##card_quality_latency", ImVec2(col_w, 0.0f), pal, 18.0f, 14.0f, true)) {
        const float iw = ImGui::GetContentRegionAvail().x;
        if (state.ullc_active) {
            if (fonts.small) ImGui::PushFont(fonts.small);
            ImGui::TextColored(pal.text_muted, "%s",
                               state.lang == UiLang::Uk
                                   ? "Активний прямий D3D11 Zero-Copy потік ULLC v12.2 (BGRA8 без буфера playout)"
                                   : "Direct D3D11 Zero-Copy ULLC v12.2 active (BGRA8, zero playout buffer)");
            if (fonts.small) ImGui::PopFont();
            ImGui::Dummy(ImVec2(0.0f, 6.0f));
            ImGui::BeginDisabled();
        }

        // 0. 3-Mode Image Profile Selector (Low-Light Clean / Studio Sharp / Hardware HEVC)
        {
            draw_setting_row_header(
                state.lang == UiLang::Uk ? "Профіль зображення" : "Image Profile",
                state.lang == UiLang::Uk ? "Авто 3DNR для слабкого світла, різкість або апаратний HEVC"
                                         : "Auto 3DNR for low-light, studio sharpness, or hardware HEVC",
                pal, fonts);
            ImGui::Dummy(ImVec2(0.0f, 4.0f));
            const char* prof_labels_uk[3] = {
                "Чиста картинка / Слабке світло (Auto 3DNR)",
                "Студія / Макс. різкість",
                "Апаратний HEVC"
            };
            const char* prof_labels_en[3] = {
                "Clean Picture / Low-Light (Auto 3DNR)",
                "Studio / Max Sharpness",
                "Hardware HEVC"
            };
            const char** prof_labels = (state.lang == UiLang::Uk) ? prof_labels_uk : prof_labels_en;
            const int cur_p = std::clamp(state.image_profile, 0, 2);
            ImGui::SetNextItemWidth(iw);
            if (ImGui::BeginCombo("##image_profile_combo", prof_labels[cur_p])) {
                for (int pi = 0; pi < 3; ++pi) {
                    if (ImGui::Selectable(prof_labels[pi], pi == cur_p)) {
                        state.image_profile = pi;
                        if (cbs.on_image_profile_changed) cbs.on_image_profile_changed(pi);
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::Dummy(ImVec2(0.0f, 10.0f));
            ImGui::Separator();
            ImGui::Dummy(ImVec2(0.0f, 10.0f));
        }

        // 1. Pixel format
        draw_setting_row_header(tr(state.lang, Str::LabelPixelFormat),
                                tr(state.lang, Str::SubPixelFormat), pal, fonts);
        ImGui::Dummy(ImVec2(0.0f, 4.0f));
        int pfmt = state.config.output_format;
        const char* pfmt_opts[2] = {"BGRA 8888", "RGBA 8888"};
        if (studio_segmented("##set_pfmt", pfmt_opts, 2, &pfmt, pal, 28.0f)) {
            LvmConfig next = state.config;
            next.output_format = pfmt;
            if (cbs.on_restart_with_config) cbs.on_restart_with_config(next);
        }

        ImGui::Dummy(ImVec2(0.0f, 10.0f));
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0.0f, 10.0f));

        // 2. Concealment mode
        draw_setting_row_header(tr(state.lang, Str::LabelConcealment),
                                tr(state.lang, Str::SubConcealment), pal, fonts);
        ImGui::Dummy(ImVec2(0.0f, 4.0f));
        int cmode = (state.config.conceal_mode == LVM_CONCEAL_PREV_FRAME) ? 0 : 1;
        const char* cmode_opts[2] = {tr(state.lang, Str::OptPrevFrame), tr(state.lang, Str::OptGray)};
        if (studio_segmented("##set_conceal", cmode_opts, 2, &cmode, pal, 28.0f)) {
            const LvmConcealmentMode m = (cmode == 0) ? LVM_CONCEAL_PREV_FRAME : LVM_CONCEAL_GRAY;
            if (cbs.on_concealment_changed) cbs.on_concealment_changed(m);
        }

        ImGui::Dummy(ImVec2(0.0f, 10.0f));
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0.0f, 10.0f));

        // 3. Playout latency mode (Auto | Fixed)
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(pal.text_primary, "%s", tr(state.lang, Str::LabelLatencyMode));
        const char* lmode_opts[2] = {tr(state.lang, Str::BadgeAuto), tr(state.lang, Str::BadgeFixed)};
        const float seg_est = ImGui::CalcTextSize(lmode_opts[0]).x + ImGui::CalcTextSize(lmode_opts[1]).x + 54.0f;
        ImGui::SameLine(std::max(160.0f, 18.0f + iw - seg_est));
        int lmode = state.config.playout_fixed_mode ? 1 : 0;
        if (studio_segmented("##set_lmode", lmode_opts, 2, &lmode, pal, 28.0f)) {
            if (cbs.on_playout_changed) cbs.on_playout_changed(state.config.playout_delay_ms, lmode == 1);
        }

        ImGui::Dummy(ImVec2(0.0f, 10.0f));
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0.0f, 10.0f));

        // 4. Buffer delay slider + numeric badge (5..500 ms with live mode-aware explanation)
        char delay_sub[160];
        if (state.config.playout_fixed_mode) {
            std::snprintf(delay_sub, sizeof(delay_sub),
                          state.lang == UiLang::Uk
                              ? "Фіксована: точне утримання кожного кадру на %u мс (буфер: %u кд)"
                              : "Fixed: holds every frame for exact %u ms (queued: %u fr)",
                          unsigned(state.config.playout_delay_ms), unsigned(tel.playout_queued_frames));
        } else {
            std::snprintf(delay_sub, sizeof(delay_sub),
                          state.lang == UiLang::Uk
                              ? "Авто: мін. 10 мс, зараз %.0f мс, стеля %u мс при джиттері"
                              : "Auto: 10 ms min, active %.0f ms, ceiling %u ms on jitter",
                          eff_buf_ms, unsigned(std::max<uint32_t>(state.config.playout_delay_ms, 200u)));
        }
        draw_setting_row_header(tr(state.lang, Str::LabelBufferDelay), delay_sub, pal, fonts);
        ImGui::Dummy(ImVec2(0.0f, 6.0f));
        int delay_ms = int(state.config.playout_delay_ms);
        if (studio_slider_int("##set_delay", &delay_ms, 5, 500, pal, std::max(140.0f, iw - 92.0f))) {
            if (cbs.on_playout_changed) {
                cbs.on_playout_changed(uint32_t(delay_ms), state.config.playout_fixed_mode != 0);
            }
        }
        ImGui::SameLine(0.0f, 10.0f);
        char d_lbl[24];
        std::snprintf(d_lbl, sizeof(d_lbl), "%d %s", delay_ms, tr(state.lang, Str::UnitMs));
        studio_badge(d_lbl, pal.bg_inset, pal.text_primary, fonts, &pal.border);

        ImGui::Dummy(ImVec2(0.0f, 10.0f));
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0.0f, 10.0f));

        // 5. Latency preset chips (all apply exact Fixed delay; user toggles Auto <-> Fixed explicitly)
        ImGui::TextColored(pal.text_secondary, "%s", tr(state.lang, Str::LabelLatencyPresets));
        ImGui::Dummy(ImVec2(0.0f, 6.0f));
        struct Preset {
            Str label;
            uint32_t ms;
        };
        const Preset presets[4] = {
            {Str::PresetUltraLow, 16},
            {Str::PresetStudioLan, 33},
            {Str::PresetWifiStable, 80},
            {Str::PresetHighBuffer, 150},
        };
        for (int i = 0; i < 4; ++i) {
            if (i > 0) ImGui::SameLine(0.0f, 6.0f);
            char pid[24];
            std::snprintf(pid, sizeof(pid), "##preset_%d", i);
            const bool active =
                (state.config.playout_fixed_mode != 0 && state.config.playout_delay_ms == presets[i].ms);
            if (studio_preset_chip(pid, tr(state.lang, presets[i].label), active, pal, fonts)) {
                if (cbs.on_playout_changed) cbs.on_playout_changed(presets[i].ms, true);
            }
        }
        if (state.ullc_active) ImGui::EndDisabled();

        ImGui::Dummy(ImVec2(0.0f, 10.0f));
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0.0f, 10.0f));

        // 6. ChronoSync Playout Horizon Mode (Genlock Studio Sync <-> Ultra-Low Solo)
        {
            char cs_sub[160];
            if (state.chronosync_mode == 0) {
                std::snprintf(cs_sub, sizeof(cs_sub),
                              state.lang == UiLang::Uk
                                  ? "Вирівнює 3x3 та VCam 1..9 на спільний горизонт (%.1f мс)"
                                  : "Aligns 3x3 & VCam 1..9 to shared group horizon (%.1f ms)",
                              double(state.chronosync_horizon_ms));
            } else {
                std::snprintf(cs_sub, sizeof(cs_sub), "%s",
                              state.lang == UiLang::Uk
                                  ? "0 мс додаткової затримки (миттєвий вивід для Solo)"
                                  : "0 ms extra horizon (instant Solo playout)");
            }
            draw_setting_row_header(
                state.lang == UiLang::Uk ? "ChronoSync Playout" : "ChronoSync Playout",
                cs_sub, pal, fonts);
            ImGui::Dummy(ImVec2(0.0f, 4.0f));
            int csmode = (state.chronosync_mode == 0) ? 0 : 1;
            const char* cs_opts[2] = {
                "Genlock Studio Sync",
                "Ultra-Low Solo",
            };
            if (studio_segmented("##set_chronosync_mode", cs_opts, 2, &csmode, pal, 28.0f)) {
                if (cbs.on_chronosync_mode_changed) cbs.on_chronosync_mode_changed(csmode);
            }
        }

        ImGui::Dummy(ImVec2(0.0f, 10.0f));
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0.0f, 10.0f));

        // 7. ARCH-03 Pipeline Profile (Stage ULL <= 20 ms vs Broadcast HQ <= 100 ms FP16)
        {
            char pp_sub[160];
            if (state.pipeline_profile == 1) {
                std::snprintf(pp_sub, sizeof(pp_sub),
                              state.lang == UiLang::Uk
                                  ? "FP16 пост-обробка + Micro-ARQ (затримка відео: %.1f мс)"
                                  : "FP16 post-loop + Micro-ARQ (video delay: %.1f ms)",
                              double(state.effective_video_delay_us) / 1000.0);
            } else {
                std::snprintf(pp_sub, sizeof(pp_sub),
                              state.lang == UiLang::Uk
                                  ? "Мінімальна затримка без буфера lookahead (%.1f мс)"
                                  : "Ultra-low latency with zero lookahead (%.1f ms)",
                              double(state.effective_video_delay_us) / 1000.0);
            }
            draw_setting_row_header(
                state.lang == UiLang::Uk ? "Профіль конвеєра" : "Pipeline Profile",
                pp_sub, pal, fonts);
            ImGui::Dummy(ImVec2(0.0f, 4.0f));
            const char* pp_labels_uk[2] = {
                "Сцена / Ультранизька затримка (<= 20 мс)",
                "Ефір HQ / Макс. якість (<= 100 мс)"
            };
            const char* pp_labels_en[2] = {
                "Stage / Ultra-Low Latency (<= 20 ms)",
                "Broadcast HQ / Max Quality (<= 100 ms)"
            };
            const char** pp_labels = (state.lang == UiLang::Uk) ? pp_labels_uk : pp_labels_en;
            const int cur_pp = (state.pipeline_profile != 0) ? 1 : 0;
            ImGui::SetNextItemWidth(iw);
            if (ImGui::BeginCombo("##pipeline_profile_combo", pp_labels[cur_pp])) {
                for (int pi = 0; pi < 2; ++pi) {
                    if (ImGui::Selectable(pp_labels[pi], pi == cur_pp)) {
                        state.pipeline_profile = pi;
                        if (cbs.on_pipeline_profile_changed) cbs.on_pipeline_profile_changed(pi);
                    }
                }
                ImGui::EndCombo();
            }

            ImGui::Dummy(ImVec2(0.0f, 8.0f));
            bool gimbal_no_eis = state.gimbal_tripod_no_eis;
            const char* gimbal_lbl = (state.lang == UiLang::Uk)
                                         ? "На стабілізаторі / штативі (без EIS-кропу)"
                                         : "Gimbal / Tripod (no EIS crop)";
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(pal.text_secondary, "%s", gimbal_lbl);
            ImGui::SameLine(std::max(180.0f, 18.0f + iw - 38.0f));
            if (studio_toggle("##toggle_gimbal_no_eis", &gimbal_no_eis, pal)) {
                state.gimbal_tripod_no_eis = gimbal_no_eis;
                if (cbs.on_gimbal_tripod_changed) cbs.on_gimbal_tripod_changed(gimbal_no_eis);
            }
        }
    }
    end_studio_card();
    ImGui::EndGroup();

    // RIGHT SETTINGS CARD: Receive Mode & Network
    ImGui::SetCursorScreenPos(ImVec2(sc_top.x + col_w + col_gap, sc_top.y));
    ImGui::BeginGroup();
    if (fonts.small) ImGui::PushFont(fonts.small);
    ImGui::TextColored(pal.text_secondary, "%s", tr(state.lang, Str::CardReceiveModeNet));
    if (fonts.small) ImGui::PopFont();
    ImGui::Dummy(ImVec2(0.0f, 4.0f));

    if (begin_studio_card("##card_mode_net", ImVec2(col_w, 0.0f), pal, 18.0f, 14.0f, true)) {
        const float iw = ImGui::GetContentRegionAvail().x;

        // 1. Receive mode segmented pill
        draw_setting_row_header(tr(state.lang, Str::LabelReceiveMode),
                                tr(state.lang, Str::SubReceiveMode), pal, fonts);
        ImGui::Dummy(ImVec2(0.0f, 4.0f));
        int rmode = state.config.mode;
        const char* rmode_opts[2] = {tr(state.lang, Str::OptModeDemux), tr(state.lang, Str::OptModeDirect)};
        if (studio_segmented("##set_rmode", rmode_opts, 2, &rmode, pal, 28.0f)) {
            LvmConfig next = state.config;
            next.mode = rmode;
            next.video_port = (rmode == LVM_MODE_DIRECT_RECEIVER) ? 5000 : 5006;
            state.edit_video_port = int(next.video_port);
            if (cbs.on_restart_with_config) cbs.on_restart_with_config(next);
        }

        ImGui::Dummy(ImVec2(0.0f, 10.0f));
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0.0f, 10.0f));

        // 2. Network Interface dropdown
        draw_setting_row_header(tr(state.lang, Str::LabelNetworkInterface),
                                tr(state.lang, Str::SubNetworkInterface), pal, fonts);
        ImGui::Dummy(ImVec2(0.0f, 4.0f));
        std::string cur_nic = tr(state.lang, Str::OptAllInterfaces);
        if (state.config.bind_ip[0] != '\0' && std::strcmp(state.config.bind_ip, "0.0.0.0") != 0) {
            cur_nic = state.config.bind_ip;
            for (const auto& n : state.nics) {
                if (std::strcmp(n.ipv4, state.config.bind_ip) == 0) {
                    cur_nic = std::string(n.friendly_name) + " (" + n.ipv4 + ")";
                    break;
                }
            }
        }
        ImGui::SetNextItemWidth(iw);
        if (ImGui::BeginCombo("##nic_combo", cur_nic.c_str())) {
            const bool is_all = (state.config.bind_ip[0] == '\0' || std::strcmp(state.config.bind_ip, "0.0.0.0") == 0);
            if (ImGui::Selectable(tr(state.lang, Str::OptAllInterfaces), is_all)) {
                LvmConfig next = state.config;
                std::snprintf(next.bind_ip, sizeof(next.bind_ip), "0.0.0.0");
                if (cbs.on_restart_with_config) cbs.on_restart_with_config(next);
            }
            for (const auto& n : state.nics) {
                if (!n.is_up || n.ipv4[0] == '\0') continue;
                char lbl[192];
                std::snprintf(lbl, sizeof(lbl), "%s (%s)", n.friendly_name, n.ipv4);
                const bool sel = (std::strcmp(n.ipv4, state.config.bind_ip) == 0);
                if (ImGui::Selectable(lbl, sel)) {
                    LvmConfig next = state.config;
                    std::snprintf(next.bind_ip, sizeof(next.bind_ip), "%s", n.ipv4);
                    if (cbs.on_restart_with_config) cbs.on_restart_with_config(next);
                }
            }
            ImGui::EndCombo();
        }

        ImGui::Dummy(ImVec2(0.0f, 10.0f));
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0.0f, 10.0f));

        // 3. Ports inline row
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(pal.text_secondary, "%s", tr(state.lang, Str::LabelVideoPort));
        ImGui::SameLine(0.0f, 8.0f);
        ImGui::SetNextItemWidth(82.0f);
        ImGui::InputInt("##cfg_vport", &state.edit_video_port, 0, 0);
        state.edit_video_port = std::clamp(state.edit_video_port, 1024, 65535);
        ImGui::SameLine(0.0f, 14.0f);
        ImGui::TextColored(pal.text_secondary, "%s", tr(state.lang, Str::LabelTallyPort));
        ImGui::SameLine(0.0f, 8.0f);
        ImGui::SetNextItemWidth(82.0f);
        ImGui::InputInt("##cfg_tport", &state.edit_tally_port, 0, 0);
        state.edit_tally_port = std::clamp(state.edit_tally_port, 1024, 65535);
        ImGui::SameLine(0.0f, 12.0f);
        if (studio_secondary_button("##cfg_ports_apply", tr(state.lang, Str::BtnApply), pal, 28.0f)) {
            LvmConfig next = state.config;
            next.video_port = uint16_t(state.edit_video_port);
            next.tally_port = uint16_t(state.edit_tally_port);
            if (cbs.on_restart_with_config) cbs.on_restart_with_config(next);
        }

        ImGui::Dummy(ImVec2(0.0f, 12.0f));
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0.0f, 10.0f));

        // 4. Collapsible Discovery & Network group (with Shield icon — exact match to Screenshot 4)
        auto toggle_row = [&](const char* tid, const char* label, bool val) -> bool {
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(pal.text_secondary, "%s", label);
            ImGui::SameLine(18.0f + iw - 38.0f);
            bool v = val;
            if (studio_toggle(tid, &v, pal)) return true;
            return false;
        };

        {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 gp = ImGui::GetCursorScreenPos();
            draw_icon_shield(dl, ImVec2(gp.x + 8.0f, gp.y + 9.0f), 14.0f, to_u32(pal.text_secondary));
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 24.0f);
            ImGui::TextColored(pal.text_primary, "%s", tr(state.lang, Str::GroupDiscoveryNet));
            ImGui::Dummy(ImVec2(0.0f, 4.0f));

            if (toggle_row("##tog_disc", tr(state.lang, Str::ToggleLanDiscovery),
                           state.config.enable_discovery != 0)) {
                LvmConfig next = state.config;
                next.enable_discovery = next.enable_discovery ? 0 : 1;
                if (cbs.on_restart_with_config) cbs.on_restart_with_config(next);
            }
            if (toggle_row("##tog_mdns", tr(state.lang, Str::ToggleMdns),
                           state.config.enable_mdns != 0)) {
                LvmConfig next = state.config;
                next.enable_mdns = next.enable_mdns ? 0 : 1;
                if (cbs.on_restart_with_config) cbs.on_restart_with_config(next);
            }
            if (toggle_row("##tog_autosel", tr(state.lang, Str::ToggleAutoSelect),
                           state.config.auto_select_first_source != 0)) {
                LvmConfig next = state.config;
                next.auto_select_first_source = next.auto_select_first_source ? 0 : 1;
                if (cbs.on_restart_with_config) cbs.on_restart_with_config(next);
            }
        }

        ImGui::Dummy(ImVec2(0.0f, 10.0f));
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0.0f, 10.0f));

        // 5. Collapsible Sync & Tally group (with Clock icon — exact match to Screenshot 4)
        {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 gp = ImGui::GetCursorScreenPos();
            draw_icon_clock(dl, ImVec2(gp.x + 8.0f, gp.y + 9.0f), 14.0f, to_u32(pal.text_secondary));
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 24.0f);
            ImGui::TextColored(pal.text_primary, "%s", tr(state.lang, Str::GroupSyncTally));
            ImGui::Dummy(ImVec2(0.0f, 4.0f));

            if (toggle_row("##tog_tally", tr(state.lang, Str::ToggleTallyIndicator),
                           state.config.enable_tally_indicator != 0)) {
                LvmConfig next = state.config;
                next.enable_tally_indicator = next.enable_tally_indicator ? 0 : 1;
                if (cbs.on_restart_with_config) cbs.on_restart_with_config(next);
            }
            if (toggle_row("##tog_autosave", tr(state.lang, Str::ToggleAutoSave),
                           state.auto_save_config)) {
                state.auto_save_config = !state.auto_save_config;
                if (state.auto_save_config && cbs.on_save_config) cbs.on_save_config();
            }
        }

        ImGui::Dummy(ImVec2(0.0f, 10.0f));
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0.0f, 10.0f));

        // 6. Sovereign Diagnostics Flight Recorder (.lvdiag)
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(pal.text_primary, "%s",
                               state.lang == UiLang::Uk ? "Діагностика (Flight Recorder)"
                                                        : "Diagnostics (Flight Recorder)");
            ImGui::SameLine(0.0f, 8.0f);
            char diag_badge[64];
            if (state.flight_diag_enabled) {
                std::snprintf(diag_badge, sizeof(diag_badge),
                              state.lang == UiLang::Uk ? "Активно (%llu)" : "Active (%llu)",
                              static_cast<unsigned long long>(state.flight_diag_events));
            } else {
                std::snprintf(diag_badge, sizeof(diag_badge), "%s",
                              state.lang == UiLang::Uk ? "Вимкнено" : "Disabled");
            }
            studio_badge(diag_badge,
                         state.flight_diag_enabled ? pal.accent_green_bg : pal.bg_inset,
                         state.flight_diag_enabled ? pal.accent_green : pal.text_muted,
                         fonts, &pal.border);
            ImGui::Dummy(ImVec2(0.0f, 4.0f));

            if (toggle_row("##tog_flight_diag",
                           state.lang == UiLang::Uk ? "Запис телеметрії Flight Recorder"
                                                    : "Record Flight Recorder telemetry",
                           state.flight_diag_enabled)) {
                if (cbs.on_diag_toggle) cbs.on_diag_toggle(!state.flight_diag_enabled);
            }
            ImGui::Dummy(ImVec2(0.0f, 6.0f));
            if (studio_secondary_button(
                    "##btn_export_lvdiag",
                    state.lang == UiLang::Uk ? "Експортувати діагностику (.lvdiag)"
                                             : "Export Diagnostics (.lvdiag)",
                    pal, 30.0f)) {
                if (cbs.on_diag_export) cbs.on_diag_export();
            }
            ImGui::Dummy(ImVec2(0.0f, 6.0f));
            if (studio_secondary_button(
                    "##btn_collect_studio_lvdiag",
                    state.lang == UiLang::Uk ? "Зібрати діагностику студії (studio_bundle.lvdiag)"
                                             : "Collect Studio Diagnostics (studio_bundle.lvdiag)",
                    pal, 30.0f)) {
                if (cbs.on_collect_studio_bundle) cbs.on_collect_studio_bundle();
            }
        }

        ImGui::Dummy(ImVec2(0.0f, 10.0f));
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0.0f, 10.0f));

        // 7. Snapshot Folder & Explorer Shortcut (UTF-16 Native Dialog)
        {
            ImGui::TextColored(pal.text_primary, "%s",
                               state.lang == UiLang::Uk ? "Папка знімків (Snapshot)"
                                                        : "Snapshots Folder");
            if (!state.snapshot_dir.empty()) {
                if (fonts.small) ImGui::PushFont(fonts.small);
                ImGui::TextColored(pal.text_muted, "%s", state.snapshot_dir.c_str());
                if (fonts.small) ImGui::PopFont();
            }
            ImGui::Dummy(ImVec2(0.0f, 4.0f));
            if (studio_secondary_button(
                    "##btn_pick_snap_dir",
                    state.lang == UiLang::Uk ? "Папка знімків..." : "Snapshots Folder...",
                    pal, 30.0f)) {
                if (cbs.on_pick_snapshot_dir) cbs.on_pick_snapshot_dir();
            }
            ImGui::SameLine(0.0f, 8.0f);
            if (studio_secondary_button(
                    "##btn_open_snap_dir",
                    state.lang == UiLang::Uk ? "Відкрити папку знімків" : "Open Snapshots Folder",
                    pal, 30.0f)) {
                if (cbs.on_open_snapshot_dir) cbs.on_open_snapshot_dir();
            }
        }
    }
    end_studio_card();
    ImGui::EndGroup();

    ImGui::Dummy(ImVec2(0.0f, 28.0f));
    ImGui::EndGroup();
    ImGui::EndChild();
}

}  // namespace lvm::ui
