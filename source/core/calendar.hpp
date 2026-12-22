#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>

namespace habit3ds {

struct Date {
    int16_t year  = 2026;
    uint8_t month = 1; // 1..12
    uint8_t day   = 1; // 1..31

    constexpr bool operator==(const Date& o) const noexcept {
        return year == o.year && month == o.month && day == o.day;
    }
    constexpr bool operator!=(const Date& o) const noexcept { return !(*this == o); }
    constexpr bool operator<(const Date& o) const noexcept {
        if (year != o.year) return year < o.year;
        if (month != o.month) return month < o.month;
        return day < o.day;
    }
    constexpr bool operator<=(const Date& o) const noexcept { return !(o < *this); }
    constexpr bool operator>(const Date& o) const noexcept { return o < *this; }
    constexpr bool operator>=(const Date& o) const noexcept { return !(*this < o); }
};

struct TimeOfDay {
    uint8_t hour   = 0; // 0..23
    uint8_t minute = 0; // 0..59

    constexpr bool is_valid() const noexcept { return hour < 24 && minute < 60; }
    constexpr uint16_t to_minutes() const noexcept {
        return static_cast<uint16_t>(hour * 60u + minute);
    }
    constexpr bool operator==(const TimeOfDay& o) const noexcept {
        return hour == o.hour && minute == o.minute;
    }
    constexpr bool operator!=(const TimeOfDay& o) const noexcept { return !(*this == o); }
    constexpr bool operator<(const TimeOfDay& o) const noexcept {
        return to_minutes() < o.to_minutes();
    }
};

struct MonthGridCell {
    Date date{};
    bool in_month = false;
};

// 6 weeks x 7 days (Monday-first: Pzt=0 .. Paz=6)
struct MonthGrid {
    int16_t year  = 2026;
    uint8_t month = 1;
    std::array<MonthGridCell, 42> cells{};
    uint8_t active_rows = 6; // 4, 5, or 6 visible weeks needed for this month
};


struct WeekStrip {
    Date week_start{};
    std::array<Date, 7> days{};
};

namespace calendar {

constexpr bool is_leap_year(int year) noexcept {
    return (year % 4 == 0) && ((year % 100 != 0) || (year % 400 == 0));
}

constexpr uint8_t days_in_month(int year, uint8_t month) noexcept {
    constexpr uint8_t kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) return 0;
    if (month == 2 && is_leap_year(year)) return 29;
    return kDays[month - 1];
}

constexpr bool is_valid_date(Date d) noexcept {
    if (d.year < 1970 || d.year > 2199) return false;
    if (d.month < 1 || d.month > 12) return false;
    return d.day >= 1 && d.day <= days_in_month(d.year, d.month);
}

// Days since 1970-01-01 (Howard Hinnant's civil calendar formula)
constexpr int32_t to_serial(Date d) noexcept {
    int32_t y = static_cast<int32_t>(d.year) - (d.month <= 2 ? 1 : 0);
    int32_t era = (y >= 0 ? y : y - 399) / 400;
    uint32_t yoe = static_cast<uint32_t>(y - era * 400);
    uint32_t doy = (153u * (static_cast<uint32_t>(d.month) + (d.month > 2 ? -3u : 9u)) + 2u) / 5u + d.day - 1u;
    uint32_t doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097 + static_cast<int32_t>(doe) - 719468;
}

constexpr Date from_serial(int32_t z) noexcept {
    int32_t shifted = z + 719468;
    int32_t era = (shifted >= 0 ? shifted : shifted - 146096) / 146097;
    uint32_t doe = static_cast<uint32_t>(shifted - era * 146097);
    uint32_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    int32_t y = static_cast<int32_t>(yoe) + era * 400;
    uint32_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    uint32_t mp = (5u * doy + 2u) / 153u;
    uint32_t d = doy - (153u * mp + 2u) / 5u + 1u;
    uint32_t m = mp + (mp < 10u ? 3u : -9u);
    y += (m <= 2u ? 1 : 0);
    return Date{static_cast<int16_t>(y), static_cast<uint8_t>(m), static_cast<uint8_t>(d)};
}

constexpr Date add_days(Date d, int32_t delta) noexcept {
    return from_serial(to_serial(d) + delta);
}

constexpr int32_t diff_days(Date a, Date b) noexcept {
    return to_serial(a) - to_serial(b);
}

// ISO weekday: Monday = 0, Tuesday = 1, ..., Sunday = 6
constexpr uint8_t weekday_mon0(Date d) noexcept {
    // 1970-01-01 was Thursday (index 3 in Mon=0..Sun=6)
    int32_t s = to_serial(d) + 3;
    int32_t rem = s % 7;
    return static_cast<uint8_t>(rem < 0 ? rem + 7 : rem);
}

constexpr uint8_t weekday_mask(Date d) noexcept {
    return static_cast<uint8_t>(1u << weekday_mon0(d));
}

// Start of the ISO week (Monday) containing date d
constexpr Date week_start_mon(Date d) noexcept {
    return add_days(d, -static_cast<int32_t>(weekday_mon0(d)));
}

// Logical study/habit day respecting day_cutoff_hour (e.g. 04:00 -> 01:30 belongs to previous day)
constexpr Date resolve_logical_date(Date wall_date, uint8_t wall_hour, uint8_t cutoff_hour) noexcept {
    if (cutoff_hour > 12) cutoff_hour = 4;
    if (wall_hour < cutoff_hour) {
        return add_days(wall_date, -1);
    }
    return wall_date;
}

constexpr Date add_months(Date d, int32_t delta_months) noexcept {
    int32_t total = static_cast<int32_t>(d.year) * 12 + static_cast<int32_t>(d.month - 1) + delta_months;
    int32_t ny = total >= 0 ? (total / 12) : ((total - 11) / 12);
    int32_t nm = total - ny * 12 + 1;
    uint8_t max_d = days_in_month(ny, static_cast<uint8_t>(nm));
    uint8_t nd = d.day > max_d ? max_d : d.day;
    return Date{static_cast<int16_t>(ny), static_cast<uint8_t>(nm), nd};
}

constexpr MonthGrid build_month_grid(int16_t year, uint8_t month) noexcept {
    MonthGrid grid{};
    grid.year  = year;
    grid.month = month;

    Date first{year, month, 1};
    uint8_t lead = weekday_mon0(first);
    Date start = add_days(first, -static_cast<int32_t>(lead));

    uint8_t dim = days_in_month(year, month);
    grid.active_rows = static_cast<uint8_t>((lead + dim + 6u) / 7u);
    if (grid.active_rows < 4) grid.active_rows = 4;
    if (grid.active_rows > 6) grid.active_rows = 6;

    for (int i = 0; i < 42; ++i) {
        Date cur = add_days(start, i);
        grid.cells[static_cast<size_t>(i)] = MonthGridCell{
            cur,
            cur.year == year && cur.month == month
        };
    }
    return grid;
}

// Compact YYYYMMDD integer key for fast map lookups and deterministic serialization
constexpr uint32_t to_ymd_key(Date d) noexcept {
    return static_cast<uint32_t>(d.year) * 10000u +
           static_cast<uint32_t>(d.month) * 100u +
           static_cast<uint32_t>(d.day);
}

constexpr Date from_ymd_key(uint32_t key) noexcept {
    return Date{
        static_cast<int16_t>(key / 10000u),
        static_cast<uint8_t>((key / 100u) % 100u),
        static_cast<uint8_t>(key % 100u)
    };
}

inline std::string format_iso(Date d) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%04d-%02u-%02u",
                  static_cast<int>(d.year),
                  static_cast<unsigned>(d.month),
                  static_cast<unsigned>(d.day));
    return std::string(buf);
}

inline bool parse_iso(const std::string& s, Date& out) noexcept {
    if (s.size() != 10 || s[4] != '-' || s[7] != '-') return false;
    int y = 0, m = 0, d = 0;
    if (std::sscanf(s.c_str(), "%4d-%2d-%2d", &y, &m, &d) != 3) return false;
    Date candidate{static_cast<int16_t>(y), static_cast<uint8_t>(m), static_cast<uint8_t>(d)};
    if (!is_valid_date(candidate)) return false;
    out = candidate;
    return true;
}

inline std::string format_time(TimeOfDay t) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%02u:%02u",
                  static_cast<unsigned>(t.hour),
                  static_cast<unsigned>(t.minute));
    return std::string(buf);
}


constexpr WeekStrip build_week_strip(Date d) noexcept {
    WeekStrip w{};
    w.week_start = week_start_mon(d);
    for (int i = 0; i < 7; ++i) {
        w.days[static_cast<size_t>(i)] = add_days(w.week_start, i);
    }
    return w;
}

constexpr TimeOfDay add_minutes(TimeOfDay t, uint16_t mins) noexcept {
    uint32_t total = (static_cast<uint32_t>(t.to_minutes()) + static_cast<uint32_t>(mins)) % 1440u;
    return TimeOfDay{static_cast<uint8_t>(total / 60u), static_cast<uint8_t>(total % 60u)};
}

inline std::string format_time_range(TimeOfDay start, uint16_t duration_min) {
    if (duration_min == 0) return format_time(start);
    TimeOfDay end = add_minutes(start, duration_min);
    char buf[20];
    std::snprintf(buf, sizeof(buf), "%02u:%02u–%02u:%02u",
                  static_cast<unsigned>(start.hour),
                  static_cast<unsigned>(start.minute),
                  static_cast<unsigned>(end.hour),
                  static_cast<unsigned>(end.minute));
    return std::string(buf);
}

inline bool parse_time_hhmm(const std::string& s, TimeOfDay& out) noexcept {
    int h = -1, m = -1;
    if (std::sscanf(s.c_str(), "%d:%d", &h, &m) != 2) return false;
    if (h < 0 || h > 23 || m < 0 || m > 59) return false;
    out = TimeOfDay{static_cast<uint8_t>(h), static_cast<uint8_t>(m)};
    return true;
}

inline std::string format_due_badge_tr(Date target, Date today) {
    int32_t diff = diff_days(target, today);
    if (diff < -1) {
        return std::to_string(-diff) + "g gecikti";
    }
    if (diff == -1) return "Dün";
    if (diff == 0)  return "Bugün";
    if (diff == 1)  return "Yarın";
    if (diff <= 14) return "+" + std::to_string(diff) + " gün";
    static constexpr const char* kMon[12] = {
        "Oca", "Şub", "Mar", "Nis", "May", "Haz",
        "Tem", "Ağu", "Eyl", "Eki", "Kas", "Ara"
    };
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%u %s",
                  static_cast<unsigned>(target.day),
                  (target.month >= 1 && target.month <= 12) ? kMon[target.month - 1] : "Oca");
    return std::string(buf);
}

} // namespace calendar
} // namespace habit3ds
