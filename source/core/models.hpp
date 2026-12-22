#pragma once

#include "calendar.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace habit3ds {

inline constexpr uint32_t kSchemaVersion = 1;

// Weekday bitmask constants (ISO: Mon=bit0 .. Sun=bit6)
inline constexpr uint8_t kDayMon = 1u << 0;
inline constexpr uint8_t kDayTue = 1u << 1;
inline constexpr uint8_t kDayWed = 1u << 2;
inline constexpr uint8_t kDayThu = 1u << 3;
inline constexpr uint8_t kDayFri = 1u << 4;
inline constexpr uint8_t kDaySat = 1u << 5;
inline constexpr uint8_t kDaySun = 1u << 6;
inline constexpr uint8_t kDaysAll = 0x7Fu;
inline constexpr uint8_t kDaysWeekdays = kDayMon | kDayTue | kDayWed | kDayThu | kDayFri;

// -----------------------------------------------------------------------------
// 1. Habit Pillar
// -----------------------------------------------------------------------------
enum class HabitKind : uint8_t {
    Boolean   = 0, // Done / Not done
    Quant     = 1, // Target + Unit + Step (e.g. 2500 ml / +250)
    Avoidance = 2  // Negative habit (e.g. No sugar; completed = avoided)
};

enum class ScheduleKind : uint8_t {
    Daily        = 0,
    SpecificDays = 1, // Uses weekday_mask
    TimesPerWeek = 2  // Uses weekly_quota (1..7)
};

enum class HabitEntryStatus : uint8_t {
    None      = 0,
    Completed = 1,
    Skipped   = 2, // Planned rest/skip day — preserves streak honestly
    Failed    = 3  // Explicit slip (mainly for Avoidance habits)
};

struct Habit {
    uint32_t     id             = 0;
    std::string  name;
    HabitKind    kind           = HabitKind::Boolean;
    ScheduleKind schedule       = ScheduleKind::Daily;
    uint8_t      weekday_mask   = kDaysAll; // For ScheduleKind::SpecificDays
    uint8_t      weekly_quota   = 7;        // For ScheduleKind::TimesPerWeek (1..7)
    uint8_t      accent_index   = 0;        // 0..7 architectural palette slot

    // Quant settings (stored as x10 fixed-point to avoid float drift: 7.5 -> 75, 2500 -> 25000)
    int32_t      target_x10     = 10;       // Default 1.0
    int32_t      step_x10       = 10;       // Default 1.0
    std::string  unit;                      // e.g. "ml", "dk", "sa", "sayfa"

    Date         created_date{};
    bool         archived       = false;
    uint16_t     sort_order     = 0;

    constexpr bool is_scheduled_on(Date d) const noexcept {
        if (archived) return false;
        if (schedule == ScheduleKind::SpecificDays) {
            return (weekday_mask & calendar::weekday_mask(d)) != 0;
        }
        return true;
    }
};

struct HabitLog {
    uint32_t         habit_id  = 0;
    Date             date{};
    HabitEntryStatus status    = HabitEntryStatus::None;
    int32_t          value_x10 = 0; // Fixed-point x10 progress for Quant habits
};

struct HabitMetrics {
    uint32_t current_streak   = 0;
    uint32_t best_streak      = 0;
    uint8_t  consistency_pct  = 0; // 0..100 EWMA consistency score
    uint32_t total_completed  = 0;
    uint32_t total_skipped    = 0;
};

// -----------------------------------------------------------------------------
// 2. Agenda & Task Planner Pillar
// -----------------------------------------------------------------------------
enum class Priority : uint8_t {
    Normal = 0,
    High   = 1
};

enum class Recurrence : uint8_t {
    None    = 0,
    Daily   = 1,
    Weekly  = 2,
    Monthly = 3
};

enum class AgendaStatus : uint8_t {
    Pending   = 0,
    Completed = 1,
    Cancelled = 2
};

struct AgendaItem {
    uint32_t     id             = 0;
    std::string  title;
    Date         date{};
    std::optional<TimeOfDay> start_time;   // Optional time block start
    uint16_t     duration_min   = 0;       // 0 = pure task without duration block
    Priority     priority       = Priority::Normal;
    Recurrence   recurrence     = Recurrence::None;
    AgendaStatus status         = AgendaStatus::Pending;
    std::string  category;                 // Short tag (e.g. "Klinik", "Sınav", "Kişisel")
    uint8_t      accent_index   = 2;       // Default slate blue
    uint16_t     rollover_count = 0;       // Tracks how many times deferred via Smart Rollover

    constexpr bool is_time_blocked() const noexcept {
        return start_time.has_value();
    }
    constexpr bool is_open() const noexcept {
        return status == AgendaStatus::Pending;
    }
};

// -----------------------------------------------------------------------------
// 3. Block-Based Markdown Notes Pillar (Obsidian-compatible .md)
// -----------------------------------------------------------------------------
enum class BlockKind : uint8_t {
    Heading1  = 0, // # ...
    Heading2  = 1, // ## ...
    Paragraph = 2, // plain text
    Checklist = 3, // - [ ] / - [x]
    Bullet    = 4, // - ...
    Quote     = 5, // > ...
    Divider   = 6  // ---
};

struct NoteBlock {
    uint32_t    id      = 0;
    BlockKind   kind    = BlockKind::Paragraph;
    std::string text;
    bool        checked = false; // Relevant when kind == BlockKind::Checklist
};

enum class NoteScope : uint8_t {
    Daily      = 0, // notes/daily/YYYY-MM-DD.md
    Standalone = 1, // notes/<slug>.md
    Inbox      = 2  // notes/inbox.md (quick capture)
};

struct NoteDocument {
    std::string            slug;           // Filename stem without .md
    std::string            title;
    NoteScope              scope  = NoteScope::Standalone;
    std::optional<Date>    linked_date;    // Set for Daily notes (or date-linked standalone notes)
    std::string            folder;         // Optional folder/category
    std::vector<std::string> tags;         // Without leading '#'
    bool                   pinned = false;
    std::vector<NoteBlock> blocks;

    uint32_t count_checklist_total() const noexcept {
        uint32_t n = 0;
        for (const auto& b : blocks) {
            if (b.kind == BlockKind::Checklist) ++n;
        }
        return n;
    }

    uint32_t count_checklist_done() const noexcept {
        uint32_t n = 0;
        for (const auto& b : blocks) {
            if (b.kind == BlockKind::Checklist && b.checked) ++n;
        }
        return n;
    }
};

// -----------------------------------------------------------------------------
// 4. Application Configuration & Navigation Enums
// -----------------------------------------------------------------------------
enum class ThemeMode : uint8_t {
    Paper        = 0, // Warm Paper (Day)
    Slate        = 1, // Slate Dark (Night)
    HighContrast = 2, // Pure Black & Crisp White (Accessibility)
    RetroMono    = 3  // Monochrome Handheld LCD (Dieter Rams / Retro)
};

inline constexpr uint8_t kThemeModeCount = 4;

enum class MainTab : uint8_t {
    Today    = 0,
    Agenda   = 1,
    Notes    = 2,
    Analysis = 3
};

enum class TopViewMode : uint8_t {
    Heatmap     = 0,
    Trend       = 1,
    Calendar    = 2,
    NotePreview = 3
};

struct AppConfig {
    uint32_t    schema_version  = kSchemaVersion;
    ThemeMode   theme           = ThemeMode::Paper;
    uint8_t     primary_accent  = 0;       // 0 = Forest/Sage, 2 = Architectural Cobalt, etc.
    uint8_t     day_cutoff_hour = 4;       // 0..12, default 04:00
    bool        sound_enabled   = true;
    std::string language        = "tr";    // "tr" or "en"
    bool        depth_3d        = false;   // Optional subtle 3D parallax (v5.0)
};

} // namespace habit3ds
