#pragma once

#include "../audio/audio.hpp"
#include "../core/search.hpp"
#include "../core/state.hpp"
#include "../core/timer.hpp"
#include "../input/input.hpp"
#include "../storage/storage.hpp"
#include "font.hpp"
#include "primitives.hpp"
#include "theme.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace habit3ds {

enum class UiModal : uint8_t {
    None          = 0,
    AddMenu       = 1,
    Settings      = 2,
    AgendaEditor  = 3,
    Rollover      = 4,
    BlockPicker   = 5,
    BlockActions  = 6,
    NoteMeta      = 7,
    HabitEditor   = 8,
    FocusTimer    = 9,
    GlobalSearch  = 10,
    BackupRestore = 11
};

enum class TodayRowKind : uint8_t {
    Rollover  = 0,
    Habit     = 1,
    Task      = 2,
    DailyNote = 3
};

struct TodayRow {
    TodayRowKind kind = TodayRowKind::Habit;
    uint32_t     id   = 0;
};

struct HabitDraft {
    uint32_t     edit_id       = 0;
    std::string  name;
    HabitKind    kind          = HabitKind::Boolean;
    ScheduleKind schedule      = ScheduleKind::Daily;
    uint8_t      weekday_mask  = kDaysAll;
    uint8_t      weekly_quota  = 3;
    uint8_t      accent_index  = 0;
    int32_t      target_x10    = 600;
    int32_t      step_x10      = 150;
    std::string  unit          = "dk";
    bool         archive_armed = false;
};

struct AgendaDraft {
    uint32_t    edit_id      = 0;
    std::string title;
    Date        date{};
    bool        has_time     = false;
    TimeOfDay   start_time{9, 0};
    uint16_t    duration_min = 60;
    Priority    priority     = Priority::Normal;
    Recurrence  recurrence   = Recurrence::None;
    std::string category;
};

struct NoteMetaDraft {
    bool        is_new       = false;
    NoteRef     ref{};
    std::string title;
    std::string folder;
    std::string tags_csv;
    bool        pinned       = false;
    bool        delete_armed = false;
};

struct UiContext {
    AppState    state{};
    InputState  input{};
    std::string storage_root = storage::kDefaultRoot;

    bool        should_exit   = false;
    bool        ptmu_ready    = false;
    uint32_t    frame_tick    = 0;
    uint8_t     battery_level = 5;
    bool        charging      = false;
    int         clock_hour    = 12;
    int         clock_min     = 0;

    UiModal       modal           = UiModal::None;
    int           modal_cursor    = 0;
    int           modal_scroll    = 0;
    int           rollover_scroll = 0;
    HabitDraft    habit_draft{};
    AgendaDraft   agenda_draft{};
    NoteMetaDraft note_meta{};
    uint32_t      action_block_id = 0;

    // v5.0 Global Search & Backup Restore state
    std::string              search_query;
    std::vector<SearchHit>   search_hits;
    std::vector<BackupEntry> backups;
    bool                     restore_armed = false;

    FocusTimer    focus_timer{};
    int64_t       last_timer_epoch = 0;

    std::vector<TodayRow> today_rows;
    uint32_t focused_habit_id = 0;
    NoteRef  preview_note{};
    bool     has_preview_note = false;
};

namespace app_ui {

inline const char* month_name_tr(uint8_t m) noexcept {
    static constexpr const char* kMonths[12] = {
        "Ocak", "Şubat", "Mart", "Nisan", "Mayıs", "Haziran",
        "Temmuz", "Ağustos", "Eylül", "Ekim", "Kasım", "Aralık"
    };
    return (m >= 1 && m <= 12) ? kMonths[m - 1] : "Ocak";
}

inline const char* month_short_tr(uint8_t m) noexcept {
    static constexpr const char* kShort[12] = {
        "Oca", "Şub", "Mar", "Nis", "May", "Haz",
        "Tem", "Ağu", "Eyl", "Eki", "Kas", "Ara"
    };
    return (m >= 1 && m <= 12) ? kShort[m - 1] : "Oca";
}

inline const char* weekday_short_tr(uint8_t wd0) noexcept {
    static constexpr const char* kDays[7] = {"Pzt", "Sal", "Çar", "Per", "Cum", "Cmt", "Paz"};
    return kDays[wd0 % 7u];
}

inline const char* weekday_letter_tr(uint8_t wd0) noexcept {
    static constexpr const char* kLets[7] = {"Pt", "Sa", "Ça", "Pe", "Cu", "Ct", "Pz"};
    return kLets[wd0 % 7u];
}

inline const char* theme_name_tr(ThemeMode m) noexcept {
    switch (m) {
        case ThemeMode::Slate:        return "Kömür";
        case ThemeMode::HighContrast: return "Y. Kontrast";
        case ThemeMode::RetroMono:    return "Retro Mono";
        case ThemeMode::Paper:
        default:                      return "Kağıt";
    }
}

inline const char* accent_name_tr(uint8_t idx) noexcept {
    static constexpr const char* kNames[8] = {
        "Adaçayı", "Terracotta", "Arduvaz Mavisi", "Hardal",
        "Okyanus", "Erik", "Grafit", "Bakır"
    };
    return kNames[idx % 8u];
}

inline const char* habit_kind_name_tr(HabitKind k) noexcept {
    switch (k) {
        case HabitKind::Quant:     return "Nicel";
        case HabitKind::Avoidance: return "Kaçınma";
        case HabitKind::Boolean:
        default:                   return "İkili";
    }
}

inline const char* schedule_kind_name_tr(ScheduleKind s) noexcept {
    switch (s) {
        case ScheduleKind::SpecificDays: return "Seçili günler";
        case ScheduleKind::TimesPerWeek: return "Haftada X gün";
        case ScheduleKind::Daily:
        default:                         return "Her gün";
    }
}

inline const char* recurrence_name_tr(Recurrence r) noexcept {
    switch (r) {
        case Recurrence::Daily:   return "Günlük";
        case Recurrence::Weekly:  return "Haftalık";
        case Recurrence::Monthly: return "Aylık";
        case Recurrence::None:
        default:                  return "Tek seferlik";
    }
}

inline const char* block_kind_name_tr(BlockKind k) noexcept {
    switch (k) {
        case BlockKind::Heading1:  return "Başlık 1 (#)";
        case BlockKind::Heading2:  return "Başlık 2 (##)";
        case BlockKind::Checklist: return "Kontrol Listesi";
        case BlockKind::Bullet:    return "Madde (-)";
        case BlockKind::Quote:     return "Alıntı (>)";
        case BlockKind::Divider:   return "Ayırıcı (---)";
        case BlockKind::Paragraph:
        default:                   return "Paragraf";
    }
}

inline const char* block_kind_tag(BlockKind k) noexcept {
    switch (k) {
        case BlockKind::Heading1:  return "H1";
        case BlockKind::Heading2:  return "H2";
        case BlockKind::Checklist: return "[]";
        case BlockKind::Bullet:    return "•";
        case BlockKind::Quote:     return ">";
        case BlockKind::Divider:   return "—";
        case BlockKind::Paragraph:
        default:                   return "P";
    }
}

inline std::string format_x10(int32_t val_x10) {
    char buf[24];
    if (val_x10 % 10 == 0) {
        std::snprintf(buf, sizeof(buf), "%d", static_cast<int>(val_x10 / 10));
    } else {
        std::snprintf(buf, sizeof(buf), "%d,%d", static_cast<int>(val_x10 / 10), static_cast<int>(std::abs(val_x10 % 10)));
    }
    return std::string(buf);
}

inline std::string format_date_long_tr(Date d) {
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%u %s %d, %s",
                  static_cast<unsigned>(d.day),
                  month_short_tr(d.month),
                  static_cast<int>(d.year),
                  weekday_short_tr(calendar::weekday_mon0(d)));
    return std::string(buf);
}

void init(UiContext& ctx, const std::string& root_dir);
void shutdown(UiContext& ctx);
void on_suspend(UiContext& ctx);
void rebuild_today_rows(UiContext& ctx);
void update(UiContext& ctx);
void render_top(const UiContext& ctx, int stereo_px = 0);
void render_bottom(const UiContext& ctx);

} // namespace app_ui
} // namespace habit3ds
