#pragma once

#include "../core/models.hpp"

#include <array>
#include <cstdint>

namespace habit3ds {

// Packed ABGR8888 (matches citro2d C2D_Color32(r, g, b, a) memory layout directly)
struct Color {
    uint32_t abgr = 0xFF000000u;

    constexpr Color() noexcept = default;
    constexpr explicit Color(uint32_t raw_abgr) noexcept : abgr(raw_abgr) {}

    static constexpr Color rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 0xFF) noexcept {
        return Color(
            static_cast<uint32_t>(r) |
            (static_cast<uint32_t>(g) << 8) |
            (static_cast<uint32_t>(b) << 16) |
            (static_cast<uint32_t>(a) << 24)
        );
    }

    static constexpr Color hex(uint32_t rgb, uint8_t a = 0xFF) noexcept {
        return rgba(
            static_cast<uint8_t>((rgb >> 16) & 0xFFu),
            static_cast<uint8_t>((rgb >> 8) & 0xFFu),
            static_cast<uint8_t>(rgb & 0xFFu),
            a
        );
    }

    constexpr uint8_t r() const noexcept { return static_cast<uint8_t>(abgr & 0xFFu); }
    constexpr uint8_t g() const noexcept { return static_cast<uint8_t>((abgr >> 8) & 0xFFu); }
    constexpr uint8_t b() const noexcept { return static_cast<uint8_t>((abgr >> 16) & 0xFFu); }
    constexpr uint8_t a() const noexcept { return static_cast<uint8_t>((abgr >> 24) & 0xFFu); }

    constexpr Color with_alpha(uint8_t new_a) const noexcept {
        return rgba(r(), g(), b(), new_a);
    }

    constexpr bool operator==(Color o) const noexcept { return abgr == o.abgr; }
    constexpr bool operator!=(Color o) const noexcept { return abgr != o.abgr; }
};

constexpr Color blend_color(Color base, Color target, uint8_t weight_0_to_255) noexcept {
    uint32_t w = weight_0_to_255;
    uint32_t inv = 255u - w;
    uint8_t nr = static_cast<uint8_t>((base.r() * inv + target.r() * w + 127u) / 255u);
    uint8_t ng = static_cast<uint8_t>((base.g() * inv + target.g() * w + 127u) / 255u);
    uint8_t nb = static_cast<uint8_t>((base.b() * inv + target.b() * w + 127u) / 255u);
    return Color::rgba(nr, ng, nb, 0xFF);
}

using HeatmapRamp = std::array<Color, 5>;

enum class AccentId : uint8_t {
    Sage       = 0,
    Terracotta = 1,
    SlateBlue  = 2,
    Mustard    = 3,
    Ocean      = 4,
    Plum       = 5,
    Graphite   = 6,
    Copper     = 7
};

inline constexpr uint8_t kAccentCount = 8;

struct AccentSpec {
    AccentId    id;
    const char* key;
    Color       light_fg;
    Color       dark_fg;
};

inline constexpr std::array<AccentSpec, kAccentCount> kAccents = {{
    { AccentId::Sage,       "sage",       Color::hex(0x2D6A4F), Color::hex(0x52A87E) },
    { AccentId::Terracotta, "terracotta", Color::hex(0xB8523B), Color::hex(0xDC7A62) },
    { AccentId::SlateBlue,  "slateblue",  Color::hex(0x2B59C3), Color::hex(0x638CE8) },
    { AccentId::Mustard,    "mustard",    Color::hex(0xA67C1E), Color::hex(0xD4A843) },
    { AccentId::Ocean,      "ocean",      Color::hex(0x1E6B7B), Color::hex(0x4EA3B5) },
    { AccentId::Plum,       "plum",       Color::hex(0x6D436D), Color::hex(0xA87AA8) },
    { AccentId::Graphite,   "graphite",   Color::hex(0x4A4E57), Color::hex(0x9A9FA9) },
    { AccentId::Copper,     "copper",     Color::hex(0x9C5527), Color::hex(0xCC804E) }
}};

struct ThemeTokens {
    ThemeMode mode;

    Color bg;
    Color surface;
    Color surface_alt;
    Color border;
    Color border_strong;

    Color text_primary;
    Color text_secondary;
    Color text_muted;

    Color accent;
    Color accent_subtle;
    Color high_priority;
    Color skip_marker;
    Color danger;

    Color heat_empty;
};

namespace theme {

inline constexpr int kTopWidth      = 400;
inline constexpr int kTopHeight     = 240;
inline constexpr int kBottomWidth   = 320;
inline constexpr int kBottomHeight  = 240;
inline constexpr int kGridUnit      = 4;
inline constexpr int kHeaderHeight  = 28;
inline constexpr int kTabBarHeight  = 32;
inline constexpr int kMinRowHeight  = 36;

constexpr bool is_light_theme(ThemeMode mode) noexcept {
    return mode == ThemeMode::Paper || mode == ThemeMode::RetroMono;
}

constexpr Color ink_on_accent(ThemeMode mode) noexcept {
    if (mode == ThemeMode::Paper)        return Color::hex(0xFDFCF9);
    if (mode == ThemeMode::RetroMono)    return Color::hex(0xD7DFC6);
    if (mode == ThemeMode::HighContrast) return Color::hex(0x000000);
    return Color::hex(0x121316);
}

constexpr const AccentSpec& accent_spec(uint8_t index) noexcept {
    return kAccents[index < kAccentCount ? index : 0u];
}

constexpr Color accent_color(ThemeMode mode, uint8_t accent_index) noexcept {
    if (mode == ThemeMode::RetroMono) {
        return Color::hex(0x1E261B); // Deep olive-charcoal LCD ink
    }
    if (mode == ThemeMode::HighContrast) {
        return Color::hex(0xFFFFFF); // Crisp maximum contrast white
    }
    const auto& spec = accent_spec(accent_index);
    return (mode == ThemeMode::Paper) ? spec.light_fg : spec.dark_fg;
}

constexpr HeatmapRamp build_heatmap_ramp(ThemeMode mode, uint8_t accent_index) noexcept {
    if (mode == ThemeMode::RetroMono) {
        return HeatmapRamp{
            Color::hex(0xC2CCA9), // Empty LCD cell
            Color::hex(0x9BAA82), // Level 1
            Color::hex(0x6D7E5A), // Level 2
            Color::hex(0x435138), // Level 3
            Color::hex(0x1E261B)  // Level 4
        };
    }
    if (mode == ThemeMode::HighContrast) {
        return HeatmapRamp{
            Color::hex(0x1C1C1C),
            Color::hex(0x525252),
            Color::hex(0x8A8A8A),
            Color::hex(0xC4C4C4),
            Color::hex(0xFFFFFF)
        };
    }
    Color empty = (mode == ThemeMode::Paper) ? Color::hex(0xE8E4DA) : Color::hex(0x22252C);
    Color peak  = accent_color(mode, accent_index);
    return HeatmapRamp{
        empty,
        blend_color(empty, peak, 68),
        blend_color(empty, peak, 132),
        blend_color(empty, peak, 196),
        peak
    };
}

constexpr ThemeTokens make_tokens(ThemeMode mode, uint8_t primary_accent = 0) noexcept {
    Color acc = accent_color(mode, primary_accent);

    if (mode == ThemeMode::Paper) {
        Color bg      = Color::hex(0xF4F2EC);
        Color surface = Color::hex(0xFDFCF9);
        return ThemeTokens{
            ThemeMode::Paper,
            bg, surface,
            Color::hex(0xECE9E0),
            Color::hex(0xE2DED5),
            Color::hex(0xB8B2A6),
            Color::hex(0x1C1B18),
            Color::hex(0x6B675E),
            Color::hex(0x948F84),
            acc,
            blend_color(surface, acc, 32),
            Color::hex(0xB8523B),
            Color::hex(0x8E8A80),
            Color::hex(0xB03A2E),
            Color::hex(0xE8E4DA)
        };
    }

    if (mode == ThemeMode::HighContrast) {
        return ThemeTokens{
            ThemeMode::HighContrast,
            Color::hex(0x000000), // Pure pitch black
            Color::hex(0x0A0A0A), // Near-black surface
            Color::hex(0x1A1A1A), // Raised focus surface
            Color::hex(0x5C5C5C), // High-visibility 1px dividers
            Color::hex(0xFFFFFF), // Maximum focus outline
            Color::hex(0xFFFFFF), // Pure white primary text
            Color::hex(0xD4D4D4), // High-contrast secondary
            Color::hex(0x9E9E9E), // Legible muted
            Color::hex(0xFFFFFF), // White primary accent
            Color::hex(0x242424), // Subtle fill
            Color::hex(0xFFD60A), // High-contrast amber warning
            Color::hex(0xA6A6A6), // Skip marker
            Color::hex(0xFF4D4F), // Crisp danger red
            Color::hex(0x1C1C1C)  // Empty heatmap cell
        };
    }

    if (mode == ThemeMode::RetroMono) {
        // Dieter Rams / Classic Dot-Matrix Monochrome LCD (calm warm olive-gray)
        Color bg      = Color::hex(0xCAD4B4);
        Color surface = Color::hex(0xD7DFC6);
        return ThemeTokens{
            ThemeMode::RetroMono,
            bg, surface,
            Color::hex(0xBCC7A3),
            Color::hex(0x8D9B74),
            Color::hex(0x3D4933),
            Color::hex(0x1E261B),
            Color::hex(0x435138),
            Color::hex(0x647353),
            Color::hex(0x1E261B),
            Color::hex(0xB5C19B),
            Color::hex(0x2B3424),
            Color::hex(0x647353),
            Color::hex(0x1E261B),
            Color::hex(0xC2CCA9)
        };
    }

    // Slate Dark (Night)
    Color bg      = Color::hex(0x121316);
    Color surface = Color::hex(0x1A1C21);
    return ThemeTokens{
        ThemeMode::Slate,
        bg, surface,
        Color::hex(0x23262D),
        Color::hex(0x2A2D35),
        Color::hex(0x454A57),
        Color::hex(0xECEBE6),
        Color::hex(0x8B8E98),
        Color::hex(0x5E626E),
        acc,
        blend_color(surface, acc, 44),
        Color::hex(0xDC7A62),
        Color::hex(0x6C707D),
        Color::hex(0xD95B5B),
        Color::hex(0x22252C)
    };
}

} // namespace theme
} // namespace habit3ds
