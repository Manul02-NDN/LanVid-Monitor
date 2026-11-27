#include "theme/studio_icons.hpp"

#include <algorithm>
#include <cmath>

namespace lvm::ui {

void draw_logo_mark(ImDrawList* dl, ImVec2 c, float r, ImU32 circle_col, ImU32 wave_col) {
    dl->AddCircleFilled(c, r, circle_col, 24);
    const float s = r * 0.62f;
    ImVec2 pts[6] = {
        {c.x - s, c.y + s * 0.08f},
        {c.x - s * 0.42f, c.y + s * 0.08f},
        {c.x - s * 0.16f, c.y - s * 0.56f},
        {c.x + s * 0.16f, c.y + s * 0.56f},
        {c.x + s * 0.44f, c.y - s * 0.05f},
        {c.x + s, c.y - s * 0.05f},
    };
    dl->AddPolyline(pts, 6, wave_col, ImDrawFlags_None, std::max(1.4f, r * 0.16f));
}

void draw_icon_monitor(ImDrawList* dl, ImVec2 c, float s, ImU32 col) {
    const float w = s * 0.92f;
    const float h = s * 0.64f;
    const float t = std::max(1.2f, s * 0.10f);
    const ImVec2 tl(c.x - w * 0.5f, c.y - h * 0.58f);
    const ImVec2 br(c.x + w * 0.5f, c.y + h * 0.42f);
    dl->AddRect(tl, br, col, s * 0.14f, 0, t);
    dl->AddLine(ImVec2(c.x, br.y), ImVec2(c.x, br.y + s * 0.18f), col, t);
    dl->AddLine(ImVec2(c.x - w * 0.26f, br.y + s * 0.18f),
                ImVec2(c.x + w * 0.26f, br.y + s * 0.18f), col, t);
}

void draw_icon_devices(ImDrawList* dl, ImVec2 c, float s, ImU32 col) {
    const float t = std::max(1.2f, s * 0.10f);
    // Laptop screen
    dl->AddRect(ImVec2(c.x - s * 0.48f, c.y - s * 0.34f),
                ImVec2(c.x + s * 0.18f, c.y + s * 0.22f), col, s * 0.10f, 0, t);
    dl->AddLine(ImVec2(c.x - s * 0.54f, c.y + s * 0.28f),
                ImVec2(c.x + s * 0.22f, c.y + s * 0.28f), col, t);
    // Companion mobile device on right
    dl->AddRect(ImVec2(c.x + s * 0.24f, c.y - s * 0.24f),
                ImVec2(c.x + s * 0.52f, c.y + s * 0.34f), col, s * 0.10f, 0, t);
}

void draw_icon_telemetry(ImDrawList* dl, ImVec2 c, float s, ImU32 col) {
    const float t = std::max(1.3f, s * 0.11f);
    const float xs[5] = {-0.38f, -0.19f, 0.0f, 0.19f, 0.38f};
    const float hs[5] = {0.22f, 0.42f, 0.56f, 0.34f, 0.20f};
    for (int i = 0; i < 5; ++i) {
        const float x = c.x + xs[i] * s;
        const float hh = hs[i] * s * 0.5f;
        dl->AddLine(ImVec2(x, c.y - hh), ImVec2(x, c.y + hh), col, t);
    }
}

void draw_icon_refresh(ImDrawList* dl, ImVec2 c, float s, ImU32 col) {
    const float r = s * 0.36f;
    const float t = std::max(1.2f, s * 0.10f);
    dl->PathClear();
    dl->PathArcTo(c, r, 0.4f, 5.4f, 18);
    dl->PathStroke(col, ImDrawFlags_None, t);
    const ImVec2 tip(c.x + std::cos(5.4f) * r, c.y + std::sin(5.4f) * r);
    dl->AddLine(tip, ImVec2(tip.x - s * 0.18f, tip.y - s * 0.02f), col, t);
    dl->AddLine(tip, ImVec2(tip.x + s * 0.03f, tip.y - s * 0.18f), col, t);
}

void draw_icon_link(ImDrawList* dl, ImVec2 c, float s, ImU32 col) {
    const float t = std::max(1.2f, s * 0.10f);
    const float r = s * 0.22f;
    dl->AddCircle(ImVec2(c.x - s * 0.18f, c.y + s * 0.12f), r, col, 14, t);
    dl->AddCircle(ImVec2(c.x + s * 0.18f, c.y - s * 0.12f), r, col, 14, t);
    dl->AddLine(ImVec2(c.x - s * 0.10f, c.y + s * 0.06f),
                ImVec2(c.x + s * 0.10f, c.y - s * 0.06f), col, t);
}

void draw_icon_camera(ImDrawList* dl, ImVec2 c, float s, ImU32 col) {
    const float t = std::max(1.2f, s * 0.10f);
    dl->AddRect(ImVec2(c.x - s * 0.46f, c.y - s * 0.30f),
                ImVec2(c.x + s * 0.20f, c.y + s * 0.30f), col, s * 0.12f, 0, t);
    ImVec2 tri[3] = {
        {c.x + s * 0.22f, c.y},
        {c.x + s * 0.48f, c.y - s * 0.22f},
        {c.x + s * 0.48f, c.y + s * 0.22f},
    };
    dl->AddPolyline(tri, 3, col, ImDrawFlags_Closed, t);
}

void draw_icon_fullscreen(ImDrawList* dl, ImVec2 c, float s, ImU32 col, bool active) {
    const float t = std::max(1.2f, s * 0.10f);
    const float h = s * 0.38f;
    const float l = s * 0.20f;
    if (!active) {
        // Outward corner brackets
        dl->AddLine(ImVec2(c.x - h, c.y - h + l), ImVec2(c.x - h, c.y - h), col, t);
        dl->AddLine(ImVec2(c.x - h, c.y - h), ImVec2(c.x - h + l, c.y - h), col, t);
        dl->AddLine(ImVec2(c.x + h - l, c.y - h), ImVec2(c.x + h, c.y - h), col, t);
        dl->AddLine(ImVec2(c.x + h, c.y - h), ImVec2(c.x + h, c.y - h + l), col, t);
        dl->AddLine(ImVec2(c.x - h, c.y + h - l), ImVec2(c.x - h, c.y + h), col, t);
        dl->AddLine(ImVec2(c.x - h, c.y + h), ImVec2(c.x - h + l, c.y + h), col, t);
        dl->AddLine(ImVec2(c.x + h - l, c.y + h), ImVec2(c.x + h, c.y + h), col, t);
        dl->AddLine(ImVec2(c.x + h, c.y + h), ImVec2(c.x + h, c.y + h - l), col, t);
    } else {
        // Inward exit brackets
        const float k = s * 0.14f;
        dl->AddLine(ImVec2(c.x - h, c.y - k), ImVec2(c.x - k, c.y - k), col, t);
        dl->AddLine(ImVec2(c.x - k, c.y - h), ImVec2(c.x - k, c.y - k), col, t);
        dl->AddLine(ImVec2(c.x + h, c.y - k), ImVec2(c.x + k, c.y - k), col, t);
        dl->AddLine(ImVec2(c.x + k, c.y - h), ImVec2(c.x + k, c.y - k), col, t);
        dl->AddLine(ImVec2(c.x - h, c.y + k), ImVec2(c.x - k, c.y + k), col, t);
        dl->AddLine(ImVec2(c.x - k, c.y + h), ImVec2(c.x - k, c.y + k), col, t);
        dl->AddLine(ImVec2(c.x + h, c.y + k), ImVec2(c.x + k, c.y + k), col, t);
        dl->AddLine(ImVec2(c.x + k, c.y + h), ImVec2(c.x + k, c.y + k), col, t);
    }
}

void draw_icon_theme(ImDrawList* dl, ImVec2 c, float s, ImU32 col, bool dark_mode) {
    const float t = std::max(1.2f, s * 0.10f);
    if (dark_mode) {
        // Crescent moon (matching top-right moon icon in reference screenshots)
        const float r = s * 0.36f;
        dl->PathClear();
        dl->PathArcTo(c, r, 0.55f, 5.25f, 18);
        dl->PathArcTo(ImVec2(c.x + r * 0.42f, c.y - r * 0.25f), r * 0.78f, 4.75f, 1.05f, 14);
        dl->PathStroke(col, ImDrawFlags_Closed, t);
    } else {
        // Sun icon when in light mode
        const float r = s * 0.20f;
        dl->AddCircle(c, r, col, 16, t);
        for (int i = 0; i < 8; ++i) {
            const float a = float(i) * 0.785398f;
            dl->AddLine(ImVec2(c.x + std::cos(a) * r * 1.45f, c.y + std::sin(a) * r * 1.45f),
                        ImVec2(c.x + std::cos(a) * r * 2.0f, c.y + std::sin(a) * r * 2.0f), col, t);
        }
    }
}

void draw_icon_more(ImDrawList* dl, ImVec2 c, float s, ImU32 col) {
    const float r = std::max(1.3f, s * 0.09f);
    const float dx = s * 0.28f;
    dl->AddCircleFilled(ImVec2(c.x - dx, c.y), r, col, 10);
    dl->AddCircleFilled(ImVec2(c.x, c.y), r, col, 10);
    dl->AddCircleFilled(ImVec2(c.x + dx, c.y), r, col, 10);
}

void draw_icon_shield(ImDrawList* dl, ImVec2 c, float s, ImU32 col) {
    const float t = std::max(1.2f, s * 0.10f);
    ImVec2 pts[5] = {
        {c.x, c.y - s * 0.42f},
        {c.x + s * 0.34f, c.y - s * 0.26f},
        {c.x + s * 0.30f, c.y + s * 0.12f},
        {c.x, c.y + s * 0.44f},
        {c.x - s * 0.30f, c.y + s * 0.12f},
    };
    ImVec2 pts6[6] = {pts[0], pts[1], pts[2], pts[3], pts[4], {c.x - s * 0.34f, c.y - s * 0.26f}};
    dl->AddPolyline(pts6, 6, col, ImDrawFlags_Closed, t);
}

void draw_icon_clock(ImDrawList* dl, ImVec2 c, float s, ImU32 col) {
    const float t = std::max(1.2f, s * 0.10f);
    dl->AddCircle(c, s * 0.38f, col, 20, t);
    dl->AddLine(c, ImVec2(c.x, c.y - s * 0.20f), col, t);
    dl->AddLine(c, ImVec2(c.x + s * 0.16f, c.y + s * 0.08f), col, t);
}

void draw_icon_qr(ImDrawList* dl, ImVec2 c, float s, ImU32 col) {
    const float t = std::max(1.1f, s * 0.09f);
    const float h = s * 0.38f;
    const float q = s * 0.28f;
    dl->AddRect(ImVec2(c.x - h, c.y - h), ImVec2(c.x - h + q, c.y - h + q), col, 1.0f, 0, t);
    dl->AddRect(ImVec2(c.x + h - q, c.y - h), ImVec2(c.x + h, c.y - h + q), col, 1.0f, 0, t);
    dl->AddRect(ImVec2(c.x - h, c.y + h - q), ImVec2(c.x - h + q, c.y + h), col, 1.0f, 0, t);
    dl->AddRectFilled(ImVec2(c.x + s * 0.06f, c.y + s * 0.06f), ImVec2(c.x + h, c.y + h), col, 1.0f);
}

void draw_icon_speaker(ImDrawList* dl, ImVec2 c, float s, ImU32 col, bool muted) {
    const float t = std::max(1.2f, s * 0.10f);
    ImVec2 body[6] = {
        {c.x - s * 0.42f, c.y - s * 0.14f},
        {c.x - s * 0.18f, c.y - s * 0.14f},
        {c.x + s * 0.06f, c.y - s * 0.36f},
        {c.x + s * 0.06f, c.y + s * 0.36f},
        {c.x - s * 0.18f, c.y + s * 0.14f},
        {c.x - s * 0.42f, c.y + s * 0.14f},
    };
    dl->AddPolyline(body, 6, col, ImDrawFlags_Closed, t);
    if (muted) {
        dl->AddLine(ImVec2(c.x + s * 0.18f, c.y - s * 0.18f),
                    ImVec2(c.x + s * 0.44f, c.y + s * 0.18f), col, t);
        dl->AddLine(ImVec2(c.x + s * 0.44f, c.y - s * 0.18f),
                    ImVec2(c.x + s * 0.18f, c.y + s * 0.18f), col, t);
    } else {
        dl->PathClear();
        dl->PathArcTo(ImVec2(c.x + s * 0.10f, c.y), s * 0.22f, -0.75f, 0.75f, 10);
        dl->PathStroke(col, ImDrawFlags_None, t);
        dl->PathClear();
        dl->PathArcTo(ImVec2(c.x + s * 0.10f, c.y), s * 0.36f, -0.75f, 0.75f, 12);
        dl->PathStroke(col, ImDrawFlags_None, t);
    }
}

void draw_icon_chevron(ImDrawList* dl, ImVec2 c, float s, ImU32 col, bool down) {
    const float t = std::max(1.2f, s * 0.11f);
    const float r = s * 0.24f;
    if (down) {
        ImVec2 pts[3] = {{c.x - r, c.y - r * 0.5f}, {c.x, c.y + r * 0.5f}, {c.x + r, c.y - r * 0.5f}};
        dl->AddPolyline(pts, 3, col, ImDrawFlags_None, t);
    } else {
        ImVec2 pts[3] = {{c.x - r * 0.5f, c.y - r}, {c.x + r * 0.5f, c.y}, {c.x - r * 0.5f, c.y + r}};
        dl->AddPolyline(pts, 3, col, ImDrawFlags_None, t);
    }
}

}  // namespace lvm::ui
