#pragma once

#include "calendar.hpp"
#include "models.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <unordered_map>
#include <vector>

namespace habit3ds {

struct DaySummary {
    uint32_t habits_done    = 0;
    uint32_t habits_total   = 0;
    uint32_t habits_skipped = 0;
    uint32_t tasks_open     = 0;
    uint32_t tasks_done     = 0;
    uint32_t rollover_count = 0;
};

// Heatmap cell code: 0 = empty, 1..4 = intensity level, 5 = planned Skip day, 255 = future/blank
struct MonthHeatmap {
    MonthGrid grid{};
    std::array<uint8_t, 42> levels{};
};

// 16 weeks x 7 days (112 days) contribution grid, column-major: col=0..15 (weeks), row=0..6 (Mon..Sun)
struct ContributionGrid16w {
    Date start_monday{};
    Date as_of{};
    std::array<uint8_t, 112> levels{};
    uint32_t active_days = 0;
};

struct WeekdayBreakdown {
    std::array<uint8_t, 7>  pct{};       // 0..100 completion % for Mon..Sun
    std::array<uint16_t, 7> done_cnt{};
    std::array<uint16_t, 7> sched_cnt{};
};

struct CorrelationInsight {
    std::string label;     // e.g. "Görev tamamlama" or other habit name
    uint8_t     with_pct;  // % on days when anchor habit is completed
    uint8_t     without_pct; // % on days when anchor habit is NOT completed
    int16_t     delta_pct; // with_pct - without_pct
};

namespace analytics {

inline const HabitLog* find_log(const std::vector<HabitLog>& logs, uint32_t habit_id, Date d) noexcept {
    for (const auto& l : logs) {
        if (l.habit_id == habit_id && l.date == d) return &l;
    }
    return nullptr;
}

inline bool is_entry_completed(const Habit& h, const HabitLog* log) noexcept {
    if (!log) return false;
    if (log->status == HabitEntryStatus::Completed) return true;
    if (h.kind == HabitKind::Quant && h.target_x10 > 0 && log->value_x10 >= h.target_x10) {
        return log->status != HabitEntryStatus::Skipped && log->status != HabitEntryStatus::Failed;
    }
    return false;
}

inline uint8_t entry_heat_level(const Habit& h, const HabitLog* log) noexcept {
    if (!log) return 0;
    if (log->status == HabitEntryStatus::Skipped) return 5;
    if (log->status == HabitEntryStatus::Failed) return 0;
    if (h.kind == HabitKind::Quant && h.target_x10 > 0) {
        if (log->value_x10 <= 0) return (log->status == HabitEntryStatus::Completed) ? 4 : 0;
        int32_t pct = (log->value_x10 * 100) / h.target_x10;
        if (pct >= 100) return 4;
        if (pct >= 70)  return 3;
        if (pct >= 40)  return 2;
        return 1;
    }
    return (log->status == HabitEntryStatus::Completed) ? 4 : 0;
}

// Compute honest current streak, best streak, and EWMA consistency score (0..100%)
inline HabitMetrics compute_habit_metrics(
    const Habit& h,
    const std::vector<HabitLog>& logs,
    Date as_of
) {
    HabitMetrics m{};

    std::unordered_map<uint32_t, const HabitLog*> by_day;
    Date earliest = as_of;
    for (const auto& l : logs) {
        if (l.habit_id != h.id) continue;
        by_day[calendar::to_ymd_key(l.date)] = &l;
        if (l.date < earliest) earliest = l.date;
        if (is_entry_completed(h, &l)) ++m.total_completed;
        else if (l.status == HabitEntryStatus::Skipped) ++m.total_skipped;
    }

    if (calendar::is_valid_date(h.created_date) && h.created_date < earliest) {
        earliest = h.created_date;
    }
    if (as_of < earliest) earliest = as_of;

    auto get_log = [&](Date d) -> const HabitLog* {
        auto it = by_day.find(calendar::to_ymd_key(d));
        return (it != by_day.end()) ? it->second : nullptr;
    };

    if (h.schedule == ScheduleKind::TimesPerWeek) {
        uint8_t quota = (h.weekly_quota >= 1 && h.weekly_quota <= 7) ? h.weekly_quota : 1;
        Date w_cur = calendar::week_start_mon(earliest);
        Date w_end = calendar::week_start_mon(as_of);

        uint32_t running_days = 0;
        uint32_t best_days = 0;
        double ewma = 0.0;
        bool has_history = false;

        for (Date ws = w_cur; ws <= w_end; ws = calendar::add_days(ws, 7)) {
            uint32_t done_in_week = 0;
            uint32_t skip_in_week = 0;
            for (int i = 0; i < 7; ++i) {
                Date d = calendar::add_days(ws, i);
                if (d > as_of) break;
                const HabitLog* lg = get_log(d);
                if (is_entry_completed(h, lg)) ++done_in_week;
                else if (lg && lg->status == HabitEntryStatus::Skipped) ++skip_in_week;
            }
            bool is_current_week = (ws == w_end);
            bool met = (done_in_week + skip_in_week >= quota);

            double ratio = std::min(1.0, static_cast<double>(done_in_week) / static_cast<double>(quota));
            if (!is_current_week || met || !has_history) {
                ewma = has_history ? (0.30 * ratio + 0.70 * ewma) : ratio;
                has_history = true;
            }

            if (met) {
                running_days += done_in_week;
                if (running_days > best_days) best_days = running_days;
            } else if (is_current_week) {
                running_days += done_in_week;
                if (running_days > best_days) best_days = running_days;
            } else {
                running_days = 0;
            }
        }
        m.current_streak  = running_days;
        m.best_streak     = best_days;
        m.consistency_pct = static_cast<uint8_t>(std::lround(std::clamp(ewma * 100.0, 0.0, 100.0)));
        return m;
    }

    int32_t s_start = calendar::to_serial(earliest);
    int32_t s_end   = calendar::to_serial(as_of);
    if (s_end - s_start > 730) s_start = s_end - 730;

    uint32_t run = 0;
    uint32_t best = 0;
    double ewma = 0.0;
    constexpr double kAlpha = 0.12;

    for (int32_t s = s_start; s <= s_end; ++s) {
        Date d = calendar::from_serial(s);
        bool scheduled = h.is_scheduled_on(d);
        const HabitLog* lg = get_log(d);
        bool done   = is_entry_completed(h, lg);
        bool skip   = (lg && lg->status == HabitEntryStatus::Skipped);
        bool failed = (lg && lg->status == HabitEntryStatus::Failed);

        if (failed) {
            // Explicit slip (e.g. Avoidance habit) breaks streak immediately even on as_of
            run = 0;
            ewma = (1.0 - kAlpha) * ewma;
        } else if (done) {
            ++run;
            if (run > best) best = run;
            ewma = kAlpha * 1.0 + (1.0 - kAlpha) * ewma;
        } else if (skip || !scheduled) {
            // Planned skip or unscheduled weekday preserves streak & EWMA honestly
        } else {
            if (s < s_end) {
                run = 0;
                ewma = (1.0 - kAlpha) * ewma;
            }
        }
    }

    m.current_streak  = run;
    m.best_streak     = best;
    m.consistency_pct = static_cast<uint8_t>(std::lround(std::clamp(ewma * 100.0, 0.0, 100.0)));
    return m;
}

inline uint8_t aggregate_day_level(
    const std::vector<Habit>& habits,
    const std::vector<HabitLog>& logs,
    Date d
) noexcept {
    uint32_t scheduled = 0;
    uint32_t done = 0;
    uint32_t skipped = 0;
    for (const auto& h : habits) {
        if (h.archived || !h.is_scheduled_on(d)) continue;
        ++scheduled;
        const HabitLog* lg = find_log(logs, h.id, d);
        if (is_entry_completed(h, lg)) ++done;
        else if (lg && lg->status == HabitEntryStatus::Skipped) ++skipped;
    }
    if (scheduled == 0) return 0;
    if (done == 0 && skipped > 0) return 5;
    if (done == 0) return 0;
    uint32_t pct = (done * 100u) / scheduled;
    if (pct >= 95u) return 4;
    if (pct >= 65u) return 3;
    if (pct >= 35u) return 2;
    return 1;
}

inline MonthHeatmap compute_month_heatmap(
    const std::vector<Habit>& habits,
    const std::vector<HabitLog>& logs,
    int16_t year,
    uint8_t month,
    uint32_t habit_id
) {
    MonthHeatmap hm{};
    hm.grid = calendar::build_month_grid(year, month);

    const Habit* single = nullptr;
    if (habit_id != 0) {
        for (const auto& h : habits) if (h.id == habit_id) { single = &h; break; }
    }

    for (size_t i = 0; i < 42; ++i) {
        Date d = hm.grid.cells[i].date;
        hm.levels[i] = single ? entry_heat_level(*single, find_log(logs, single->id, d))
                              : aggregate_day_level(habits, logs, d);
    }
    return hm;
}

// 16-week (112-day) contribution grid aligned Monday..Sunday ending in the week of as_of
inline ContributionGrid16w compute_16week_grid(
    const std::vector<Habit>& habits,
    const std::vector<HabitLog>& logs,
    Date as_of,
    uint32_t habit_id // 0 = aggregate
) {
    ContributionGrid16w g{};
    g.as_of = as_of;
    Date end_mon = calendar::week_start_mon(as_of);
    g.start_monday = calendar::add_days(end_mon, -15 * 7);

    const Habit* single = nullptr;
    if (habit_id != 0) {
        for (const auto& h : habits) if (h.id == habit_id) { single = &h; break; }
    }

    for (int col = 0; col < 16; ++col) {
        for (int row = 0; row < 7; ++row) {
            Date d = calendar::add_days(g.start_monday, col * 7 + row);
            size_t idx = static_cast<size_t>(col * 7 + row);
            if (d > as_of) {
                g.levels[idx] = 255u; // Future cell in current week
                continue;
            }
            uint8_t lvl = single ? entry_heat_level(*single, find_log(logs, single->id, d))
                                 : aggregate_day_level(habits, logs, d);
            g.levels[idx] = lvl;
            if (lvl >= 1 && lvl <= 4) ++g.active_days;
        }
    }
    return g;
}

// Weekday success breakdown (Mon=0..Sun=6) over the last `window_days` (default 84 = 12 weeks)
inline WeekdayBreakdown compute_weekday_breakdown(
    const std::vector<Habit>& habits,
    const std::vector<HabitLog>& logs,
    Date as_of,
    uint32_t habit_id, // 0 = aggregate
    int window_days = 84
) {
    WeekdayBreakdown wb{};
    const Habit* single = nullptr;
    if (habit_id != 0) {
        for (const auto& h : habits) if (h.id == habit_id) { single = &h; break; }
    }

    for (int i = 0; i < window_days; ++i) {
        Date d = calendar::add_days(as_of, -i);
        uint8_t wd = calendar::weekday_mon0(d);
        if (single) {
            if (!single->is_scheduled_on(d)) continue;
            const HabitLog* lg = find_log(logs, single->id, d);
            if (lg && lg->status == HabitEntryStatus::Skipped) continue;
            ++wb.sched_cnt[wd];
            if (is_entry_completed(*single, lg)) ++wb.done_cnt[wd];
        } else {
            for (const auto& h : habits) {
                if (h.archived || !h.is_scheduled_on(d)) continue;
                const HabitLog* lg = find_log(logs, h.id, d);
                if (lg && lg->status == HabitEntryStatus::Skipped) continue;
                ++wb.sched_cnt[wd];
                if (is_entry_completed(h, lg)) ++wb.done_cnt[wd];
            }
        }
    }
    for (size_t wd = 0; wd < 7; ++wd) {
        if (wb.sched_cnt[wd] > 0) {
            wb.pct[wd] = static_cast<uint8_t>((wb.done_cnt[wd] * 100u + wb.sched_cnt[wd] / 2u) / wb.sched_cnt[wd]);
        }
    }
    return wb;
}

// Local honest Habit-Task & Habit-Habit correlations over last 60 days (requires >= 2 samples in both buckets)
inline std::vector<CorrelationInsight> compute_correlations(
    const std::vector<Habit>& habits,
    const std::vector<HabitLog>& logs,
    const std::vector<AgendaItem>& agenda,
    Date as_of,
    uint32_t anchor_habit_id
) {
    std::vector<CorrelationInsight> out;
    const Habit* anchor = nullptr;
    for (const auto& h : habits) {
        if (!h.archived && (anchor_habit_id == 0 || h.id == anchor_habit_id)) {
            anchor = &h;
            break;
        }
    }
    if (!anchor) return out;

    constexpr int kDays = 60;
    // 1. Anchor habit vs Agenda task completion %
    {
        uint32_t sum_with = 0, cnt_with = 0;
        uint32_t sum_without = 0, cnt_without = 0;
        for (int i = 0; i < kDays; ++i) {
            Date d = calendar::add_days(as_of, -i);
            uint32_t t_tot = 0, t_done = 0;
            for (const auto& a : agenda) {
                if (a.date == d && a.status != AgendaStatus::Cancelled) {
                    ++t_tot;
                    if (a.status == AgendaStatus::Completed) ++t_done;
                }
            }
            if (t_tot == 0) continue;
            uint32_t day_pct = (t_done * 100u) / t_tot;
            bool a_done = is_entry_completed(*anchor, find_log(logs, anchor->id, d));
            if (a_done) { sum_with += day_pct; ++cnt_with; }
            else        { sum_without += day_pct; ++cnt_without; }
        }
        if (cnt_with >= 2 && cnt_without >= 2) {
            uint8_t wp  = static_cast<uint8_t>(sum_with / cnt_with);
            uint8_t wop = static_cast<uint8_t>(sum_without / cnt_without);
            out.push_back(CorrelationInsight{"Ajanda görevleri", wp, wop, static_cast<int16_t>(static_cast<int>(wp) - static_cast<int>(wop))});
        }
    }

    // 2. Anchor habit vs other active habits
    for (const auto& other : habits) {
        if (other.archived || other.id == anchor->id) continue;
        uint32_t done_with = 0, cnt_with = 0;
        uint32_t done_without = 0, cnt_without = 0;
        for (int i = 0; i < kDays; ++i) {
            Date d = calendar::add_days(as_of, -i);
            if (!other.is_scheduled_on(d)) continue;
            bool a_done = is_entry_completed(*anchor, find_log(logs, anchor->id, d));
            bool o_done = is_entry_completed(other, find_log(logs, other.id, d));
            if (a_done) { if (o_done) ++done_with; ++cnt_with; }
            else        { if (o_done) ++done_without; ++cnt_without; }
        }
        if (cnt_with >= 2 && cnt_without >= 2) {
            uint8_t wp  = static_cast<uint8_t>((done_with * 100u) / cnt_with);
            uint8_t wop = static_cast<uint8_t>((done_without * 100u) / cnt_without);
            out.push_back(CorrelationInsight{other.name, wp, wop, static_cast<int16_t>(static_cast<int>(wp) - static_cast<int>(wop))});
        }
    }

    std::sort(out.begin(), out.end(), [](const CorrelationInsight& a, const CorrelationInsight& b) {
        return std::abs(a.delta_pct) > std::abs(b.delta_pct);
    });
    if (out.size() > 3) out.resize(3);
    return out;
}

inline std::array<uint8_t, 30> compute_30day_trend(
    const std::vector<Habit>& habits,
    const std::vector<HabitLog>& logs,
    Date as_of,
    uint32_t habit_id
) {
    std::array<uint8_t, 30> out{};
    const Habit* single = nullptr;
    if (habit_id != 0) {
        for (const auto& h : habits) if (h.id == habit_id) { single = &h; break; }
    }

    for (int i = 0; i < 30; ++i) {
        Date d = calendar::add_days(as_of, i - 29);
        if (single) {
            const HabitLog* lg = find_log(logs, single->id, d);
            if (!lg) out[static_cast<size_t>(i)] = 0;
            else if (single->kind == HabitKind::Quant && single->target_x10 > 0) {
                int32_t pct = (lg->value_x10 * 100) / single->target_x10;
                out[static_cast<size_t>(i)] = static_cast<uint8_t>(std::clamp<int32_t>(pct, 0, 100));
            } else {
                out[static_cast<size_t>(i)] = is_entry_completed(*single, lg) ? 100u : 0u;
            }
        } else {
            uint32_t sched = 0, done = 0;
            for (const auto& h : habits) {
                if (h.archived || !h.is_scheduled_on(d)) continue;
                ++sched;
                if (is_entry_completed(h, find_log(logs, h.id, d))) ++done;
            }
            out[static_cast<size_t>(i)] = (sched > 0) ? static_cast<uint8_t>((done * 100u) / sched) : 0u;
        }
    }
    return out;
}

inline DaySummary compute_day_summary(
    const std::vector<Habit>& habits,
    const std::vector<HabitLog>& logs,
    const std::vector<AgendaItem>& agenda,
    Date d,
    Date today
) {
    DaySummary s{};
    for (const auto& h : habits) {
        if (h.archived || !h.is_scheduled_on(d)) continue;
        ++s.habits_total;
        const HabitLog* lg = find_log(logs, h.id, d);
        if (is_entry_completed(h, lg)) ++s.habits_done;
        else if (lg && lg->status == HabitEntryStatus::Skipped) ++s.habits_skipped;
    }
    for (const auto& item : agenda) {
        if (item.date == d) {
            if (item.status == AgendaStatus::Pending) ++s.tasks_open;
            else if (item.status == AgendaStatus::Completed) ++s.tasks_done;
        } else if (d == today && item.date < today && item.status == AgendaStatus::Pending) {
            ++s.rollover_count;
        }
    }
    return s;
}

} // namespace analytics
} // namespace habit3ds
