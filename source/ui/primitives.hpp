#pragma once

#include "theme.hpp"

#include <cstdint>

namespace habit3ds {

struct Rect {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;

    constexpr bool contains(int px, int py) const noexcept {
        return px >= x && px < (x + w) && py >= y && py < (y + h);
    }
};

namespace ui {

void set_stereo_offset(int dx) noexcept;
void fill_rect(int x, int y, int w, int h, Color c);
void outline_rect(int x, int y, int w, int h, Color border, Color fill);
void hline(int x, int y, int w, Color c);
void vline(int x, int y, int h, Color c);
void fill_circle(int cx, int cy, int r, Color c);

// Crisp minimalist checkbox (16x16 square for habits, circle for tasks)
void draw_checkbox(int x, int y, int size, bool checked, bool skipped, Color accent, const ThemeTokens& t);
void draw_task_circle(int x, int y, int size, bool done, bool high_prio, const ThemeTokens& t);

// Clean 4px progress bar
void draw_progress_bar(int x, int y, int w, int h, float ratio, Color fill, Color track);

// Heatmap cell (0..4 density, 5 = planned Skip marker)
void draw_heatmap_cell(int x, int y, int w, int h, uint8_t level, const HeatmapRamp& ramp, const ThemeTokens& t, bool selected);

// Minimal 16x8 hardware battery gauge
void draw_battery(int x, int y, uint8_t level_0_to_5, bool charging, const ThemeTokens& t);

} // namespace ui
} // namespace habit3ds
