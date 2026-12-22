#include "primitives.hpp"

#include <algorithm>

#ifdef __3DS__
#include <citro2d.h>
#endif

namespace habit3ds {
namespace ui {

namespace { int g_stereo_dx = 0; }
void set_stereo_offset(int dx) noexcept { g_stereo_dx = dx; }

void fill_rect(int x, int y, int w, int h, Color c) {
#ifdef __3DS__
    if (w <= 0 || h <= 0) return;
    C2D_DrawRectSolid(static_cast<float>(x + g_stereo_dx), static_cast<float>(y), 0.5f,
                      static_cast<float>(w), static_cast<float>(h), c.abgr);
#else
    (void)x; (void)y; (void)w; (void)h; (void)c;
#endif
}

void outline_rect(int x, int y, int w, int h, Color border, Color fill) {
    if (w <= 0 || h <= 0) return;
    fill_rect(x, y, w, h, border);
    if (w > 2 && h > 2) {
        fill_rect(x + 1, y + 1, w - 2, h - 2, fill);
    }
}

void hline(int x, int y, int w, Color c) {
    fill_rect(x, y, w, 1, c);
}

void vline(int x, int y, int h, Color c) {
    fill_rect(x, y, 1, h, c);
}

void fill_circle(int cx, int cy, int r, Color c) {
#ifdef __3DS__
    if (r <= 0) return;
    C2D_DrawCircleSolid(static_cast<float>(cx + g_stereo_dx), static_cast<float>(cy), 0.5f,
                        static_cast<float>(r), c.abgr);
#else
    (void)cx; (void)cy; (void)r; (void)c;
#endif
}

void draw_checkbox(int x, int y, int size, bool checked, bool skipped, Color accent, const ThemeTokens& t) {
    if (checked) {
        outline_rect(x, y, size, size, accent, accent);
        // Clean minimal inner mark (high contrast on accent)
        Color mark = theme::ink_on_accent(t.mode);
        int pad = size / 4;
        fill_rect(x + pad, y + size / 2 - 1, size - pad * 2, 2, mark);
        fill_rect(x + size / 2 - 1, y + pad, 2, size - pad * 2, mark);
    } else if (skipped) {
        outline_rect(x, y, size, size, t.skip_marker, t.surface_alt);
        fill_rect(x + 4, y + size / 2 - 1, size - 8, 2, t.skip_marker);
    } else {
        outline_rect(x, y, size, size, t.border_strong, t.surface);
    }
}

void draw_task_circle(int x, int y, int size, bool done, bool high_prio, const ThemeTokens& t) {
    int r = size / 2;
    int cx = x + r;
    int cy = y + r;
    Color rim = done ? t.accent : (high_prio ? t.high_priority : t.border_strong);
    fill_circle(cx, cy, r, rim);
    if (done) {
        fill_circle(cx, cy, r - 3, theme::ink_on_accent(t.mode));
        fill_circle(cx, cy, r - 5, t.accent);
    } else {
        fill_circle(cx, cy, r - 1, t.surface);
    }
}

void draw_progress_bar(int x, int y, int w, int h, float ratio, Color fill, Color track) {
    fill_rect(x, y, w, h, track);
    float clamped = std::clamp(ratio, 0.0f, 1.0f);
    int fw = static_cast<int>(static_cast<float>(w) * clamped + 0.5f);
    if (fw > 0) fill_rect(x, y, fw, h, fill);
}

void draw_heatmap_cell(int x, int y, int w, int h, uint8_t level, const HeatmapRamp& ramp, const ThemeTokens& t, bool selected) {
    Color fill = (level <= 4) ? ramp[level] : t.surface_alt;
    if (selected) {
        outline_rect(x, y, w, h, t.text_primary, fill);
    } else {
        fill_rect(x, y, w, h, fill);
    }
    if (level == 5) {
        // Planned skip marker: crisp centered horizontal dash
        fill_rect(x + 3, y + h / 2, w - 6, 1, t.skip_marker);
    }
}

void draw_battery(int x, int y, uint8_t level_0_to_5, bool charging, const ThemeTokens& t) {
    outline_rect(x, y, 16, 8, t.text_muted, t.bg);
    fill_rect(x + 16, y + 2, 2, 4, t.text_muted);
    uint8_t lvl = level_0_to_5 > 5 ? 5 : level_0_to_5;
    int fw = (12 * static_cast<int>(lvl)) / 5;
    Color clr = charging ? t.accent : (lvl <= 1 ? t.danger : t.text_secondary);
    if (fw > 0) fill_rect(x + 2, y + 2, fw, 4, clr);
}

} // namespace ui
} // namespace habit3ds
