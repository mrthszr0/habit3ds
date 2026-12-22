#include "core/analytics.hpp"
#include "core/calendar.hpp"
#include "core/markdown.hpp"
#include "core/models.hpp"
#include "core/state.hpp"
#include "core/search.hpp"
#include "core/timer.hpp"
#include "storage/storage.hpp"
#include "ui/theme.hpp"

#include <cassert>
#include <cstdio>
#include <fstream>
#include <string>

using namespace habit3ds;

static int g_tests_run = 0;

#define RUN_TEST(fn) do { \
    fn(); \
    ++g_tests_run; \
    std::printf("[PASS] %s\n", #fn); \
} while (0)

static void test_calendar_and_theme() {
    assert(calendar::is_leap_year(2024) && !calendar::is_leap_year(2026));
    assert(calendar::resolve_logical_date({2026, 12, 22}, 1, 4) == (Date{2026, 12, 21}));
    assert(calendar::resolve_logical_date({2026, 12, 22}, 4, 4) == (Date{2026, 12, 22}));
    MonthGrid g = calendar::build_month_grid(2026, 12);
    assert(g.active_rows == 5 && g.cells[1].date == (Date{2026, 12, 1}));

    ThemeTokens paper = theme::make_tokens(ThemeMode::Paper, 0);
    ThemeTokens slate = theme::make_tokens(ThemeMode::Slate, 2);
    assert(paper.bg == Color::hex(0xF4F2EC) && slate.bg == Color::hex(0x121316));
    for (uint8_t i = 0; i < kAccentCount; ++i) {
        auto r = theme::build_heatmap_ramp(ThemeMode::Paper, i);
        assert(r[0] == paper.heat_empty && r[4] == theme::accent_color(ThemeMode::Paper, i));
    }
}

static void test_honest_streaks_skip_and_weekly_quota() {
    AppState st{};
    st.today = {2026, 12, 22};
    st.selected_date = st.today;

    // 1. Daily habit with a planned Skip day in the middle preserves streak honestly
    uint32_t h1 = st.add_habit("Okuma", HabitKind::Boolean, ScheduleKind::Daily, kDaysAll, 7, 0, 10, 10, "");
    st.trigger_habit_primary(h1, {2026, 12, 19}); // Completed
    st.trigger_habit_primary(h1, {2026, 12, 20}); // Completed
    st.trigger_habit_secondary(h1, {2026, 12, 21}); // Planned Skip!
    // Today (Dec 22) not logged yet -> streak must still be 2, not 0!
    HabitMetrics m1 = analytics::compute_habit_metrics(*st.find_habit(h1), st.logs, {2026, 12, 22});
    assert(m1.current_streak == 2 && m1.best_streak == 2 && m1.total_completed == 2 && m1.total_skipped == 1);
    assert(m1.consistency_pct > 0);

    // Complete today -> streak becomes 3
    st.trigger_habit_primary(h1, {2026, 12, 22});
    HabitMetrics m2 = analytics::compute_habit_metrics(*st.find_habit(h1), st.logs, {2026, 12, 22});
    assert(m2.current_streak == 3 && m2.total_completed == 3);

    // 2. Quant habit (+step / -step / heatmap density levels)
    uint32_t h2 = st.add_habit("Su", HabitKind::Quant, ScheduleKind::Daily, kDaysAll, 7, 4, 20000, 5000, "ml");
    st.trigger_habit_primary(h2, {2026, 12, 22}); // 500 ml = 25% -> level 1
    assert(analytics::entry_heat_level(*st.find_habit(h2), analytics::find_log(st.logs, h2, {2026, 12, 22})) == 1);
    st.trigger_habit_primary(h2, {2026, 12, 22}); // 1000 ml = 50% -> level 2
    assert(analytics::entry_heat_level(*st.find_habit(h2), analytics::find_log(st.logs, h2, {2026, 12, 22})) == 2);
    st.trigger_habit_primary(h2, {2026, 12, 22}); // 1500 ml = 75% -> level 3
    assert(analytics::entry_heat_level(*st.find_habit(h2), analytics::find_log(st.logs, h2, {2026, 12, 22})) == 3);
    st.trigger_habit_primary(h2, {2026, 12, 22}); // 2000 ml = 100% -> level 4 (Completed)
    assert(analytics::entry_heat_level(*st.find_habit(h2), analytics::find_log(st.logs, h2, {2026, 12, 22})) == 4);
    assert(analytics::is_entry_completed(*st.find_habit(h2), analytics::find_log(st.logs, h2, {2026, 12, 22})));

    // 3. TimesPerWeek (3x/week): completing 3 days last week preserves streak into this week
    uint32_t h3 = st.add_habit("Koşu", HabitKind::Boolean, ScheduleKind::TimesPerWeek, kDaysAll, 3, 1, 10, 10, "");
    st.find_habit(h3)->created_date = {2026, 12, 14}; // Monday of prev week
    st.trigger_habit_primary(h3, {2026, 12, 14});
    st.trigger_habit_primary(h3, {2026, 12, 16});
    st.trigger_habit_primary(h3, {2026, 12, 18});
    st.trigger_habit_primary(h3, {2026, 12, 22}); // Tuesday of current week
    HabitMetrics m3 = analytics::compute_habit_metrics(*st.find_habit(h3), st.logs, {2026, 12, 22});
    assert(m3.current_streak == 4 && m3.consistency_pct >= 90);
}

static void test_markdown_obsidian_roundtrip() {
    std::string md =
        "---\n"
        "title: Klinik Günlük Notu\n"
        "date: 2026-12-22\n"
        "folder: Staj\n"
        "tags: [klinik, özet]\n"
        "pinned: true\n"
        "---\n\n"
        "# Sabah Viziti\n"
        "## Yapılacaklar\n"
        "- [x] EKG kontrolü\n"
        "- [ ] İlaç dozlarını gözden geçir\n"
        "- Kısa madde\n"
        "> Kritik klinik not: ğüşiöç ĞÜŞİÖÇ\n"
        "---\n"
        "Serbest paragraf metni.\n";

    NoteDocument doc = markdown::parse(md, "2026-12-22", NoteScope::Daily);
    assert(doc.title == "Klinik Günlük Notu");
    assert(doc.linked_date.has_value() && *doc.linked_date == (Date{2026, 12, 22}));
    assert(doc.folder == "Staj" && doc.pinned);
    assert(doc.tags.size() == 2 && doc.tags[0] == "klinik" && doc.tags[1] == "özet");
    assert(doc.blocks.size() == 8);
    assert(doc.count_checklist_total() == 2 && doc.count_checklist_done() == 1);

    std::string out = markdown::serialize(doc);
    NoteDocument doc2 = markdown::parse(out, "2026-12-22", NoteScope::Daily);
    assert(doc2.title == doc.title && doc2.pinned == doc.pinned && doc2.blocks.size() == doc.blocks.size());
    assert(doc2.blocks[2].kind == BlockKind::Checklist && doc2.blocks[2].checked);
    assert(doc2.blocks[5].kind == BlockKind::Quote && doc2.blocks[5].text.find("ğüşiöç") != std::string::npos);
}

static void test_undo_rollover_and_atomic_storage() {
    std::string root = "/tmp/habit3ds_test_sd";
    AppState st{};
    st.today = {2026, 12, 22};
    st.selected_date = st.today;
    st.config.theme = ThemeMode::Slate;
    st.config.primary_accent = 2;
    st.config.day_cutoff_hour = 4;

    uint32_t hid = st.add_habit("Ders", HabitKind::Quant, ScheduleKind::Daily, kDaysAll, 7, 2, 1800, 300, "dk");
    st.trigger_habit_primary(hid, st.today);
    assert(analytics::find_log(st.logs, hid, st.today)->value_x10 == 300);

    // Undo reverts step cleanly
    assert(st.undo());
    assert(analytics::find_log(st.logs, hid, st.today) == nullptr ||
           analytics::find_log(st.logs, hid, st.today)->value_x10 == 0);
    st.trigger_habit_primary(hid, st.today);

    // Overdue task rollover + recurring task spawn
    uint32_t t_old = st.add_agenda_item("Dünkü özet", {2026, 12, 21});
    uint32_t t_rec = st.add_agenda_item("Günlük kontrol", {2026, 12, 22}, TimeOfDay{9, 0}, 30, Priority::High, Recurrence::Daily, "Rutin");
    assert(st.rollover_overdue_to_today() == 1);
    assert(st.find_agenda_item(t_old)->date == st.today && st.find_agenda_item(t_old)->rollover_count == 1);
    st.toggle_agenda_done(t_rec);
    assert(st.agenda_for_date({2026, 12, 23}).size() == 1); // Next day's recurring copy spawned!

    // Daily note creation & checklist toggle
    st.append_daily_note_block(st.today, BlockKind::Checklist, "Makale oku");
    NoteDocument& dn = st.ensure_daily_note(st.today);
    assert(st.toggle_note_checklist(dn.slug, NoteScope::Daily, dn.blocks[0].id));
    assert(st.ensure_daily_note(st.today).count_checklist_done() == 1);

    // Atomic save & manual backup
    assert(storage::save_all(st, root, true));
    assert(storage::create_manual_backup(st, root));

    // Corrupt main data.json and verify automatic recovery from backups/!
    {
        std::ofstream corrupt(root + "/data.json", std::ios::binary | std::ios::trunc);
        corrupt << "{CORRUPTED_JSON";
    }
    AppState recovered{};
    recovered.today = st.today;
    assert(storage::load_all(recovered, root));
    assert(recovered.config.theme == ThemeMode::Slate && recovered.config.primary_accent == 2);
    assert(recovered.habits.size() == 1 && recovered.habits[0].name == "Ders");
    assert(recovered.agenda.size() == 3);
    assert(recovered.notes.size() >= 1 && recovered.notes[0].count_checklist_done() == 1);
}


static void test_v2_agenda_calendar_recurrence_and_rollover() {
    // 1. Week strip, time ranges & due badges
    WeekStrip ws = calendar::build_week_strip({2026, 12, 22}); // Tuesday
    assert(ws.week_start == (Date{2026, 12, 21}));
    assert(ws.days[0] == (Date{2026, 12, 21}) && ws.days[6] == (Date{2026, 12, 27}));

    assert(calendar::format_time_range({14, 0}, 90) == "14:00–15:30");
    assert(calendar::format_time_range({23, 30}, 60) == "23:30–00:30");
    assert(calendar::format_time_range({9, 0}, 0) == "09:00");
    TimeOfDay parsed{};
    assert(calendar::parse_time_hhmm("14:45", parsed) && parsed.hour == 14 && parsed.minute == 45);
    assert(!calendar::parse_time_hhmm("25:00", parsed));

    Date today{2026, 12, 22};
    assert(calendar::format_due_badge_tr({2026, 12, 21}, today) == "Dün");
    assert(calendar::format_due_badge_tr({2026, 12, 19}, today) == "3g gecikti");
    assert(calendar::format_due_badge_tr({2026, 12, 22}, today) == "Bugün");
    assert(calendar::format_due_badge_tr({2026, 12, 23}, today) == "Yarın");
    assert(calendar::format_due_badge_tr({2026, 12, 25}, today) == "+3 gün");

    // 2. Full Agenda CRUD, chronological timeline sorting, monthly recurrence clamping & smart rollover
    AppState st{};
    st.today = today;
    st.selected_date = today;

    uint32_t t_late  = st.add_agenda_item("Akşam tekrar", today, TimeOfDay{19, 0}, 60, Priority::Normal, Recurrence::None, "Sınav");
    uint32_t t_early = st.add_agenda_item("Sabah viziti", today, TimeOfDay{8, 30}, 90, Priority::High, Recurrence::Weekly, "Klinik");
    uint32_t t_pure  = st.add_agenda_item("Makale indir", today, std::nullopt, 0, Priority::High);
    uint32_t t_past1 = st.add_agenda_item("Dünkü ödev", {2026, 12, 21}, std::nullopt, 0, Priority::High);
    uint32_t t_past2 = st.add_agenda_item("Eski görev", {2026, 12, 19});
    uint32_t t_month = st.add_agenda_item("Kira öde", {2026, 1, 31}, std::nullopt, 0, Priority::Normal, Recurrence::Monthly);
    uint32_t t_up    = st.add_agenda_item("Sınav günü", {2026, 12, 26}, TimeOfDay{10, 0}, 120, Priority::High, Recurrence::None, "Sınav");

    // Timeline order: timed chronological first (08:30 -> 19:00), then untimed tasks
    auto day_ids = st.agenda_for_date(today);
    assert(day_ids.size() == 3 && day_ids[0] == t_early && day_ids[1] == t_late && day_ids[2] == t_pure);

    // Day stats distinguish timed, untimed, high-priority
    DayAgendaStats ds = st.day_agenda_stats(today);
    assert(ds.open_timed == 2 && ds.open_tasks == 1 && ds.high_prio_open == 2 && ds.done_count == 0);

    // Edit existing item + Undo safety
    assert(st.edit_agenda_item(t_late, "Gece tekrar", today, TimeOfDay{20, 0}, 45, Priority::High, Recurrence::Daily, "Sınav"));
    assert(st.find_agenda_item(t_late)->title == "Gece tekrar" && st.find_agenda_item(t_late)->duration_min == 45);
    assert(st.undo());
    assert(st.find_agenda_item(t_late)->title == "Akşam tekrar");

    // Weekly & Monthly recurrence spawning (Jan 31 -> Feb 28!)
    st.toggle_agenda_done(t_early);
    assert(st.agenda_for_date({2026, 12, 29}).size() == 1);
    st.toggle_agenda_done(t_month);
    assert(st.agenda_for_date({2026, 2, 28}).size() == 1);

    // Overdue & Upcoming queries + selective cancel/reschedule
    auto ov = st.overdue_agenda_items();
    assert(ov.size() == 3 && ov[0] == t_past1); // High-priority overdue first
    assert(st.cancel_agenda_item(t_past2));
    assert(st.overdue_agenda_items().size() == 2);
    assert(st.reschedule_agenda_item(t_past1, today));
    assert(st.find_agenda_item(t_past1)->date == today && st.find_agenda_item(t_past1)->rollover_count == 1);
    auto up = st.upcoming_agenda_items(today, 14);
    assert(up.size() == 2 && up[0] == t_up); // Dec 26 before Dec 29!
}


static void test_v3_notes_vault_blocks_and_obsidian_sync() {
    // 1. Turkish slugify & tag CSV parsing
    assert(markdown::slugify_turkish("Kardiyoloji Özeti & Şok!") == "kardiyoloji-ozeti-sok");
    assert(markdown::slugify_turkish("İstanbul Çağrı Işığı") == "istanbul-cagri-isigi");
    auto parsed_tags = markdown::parse_tags_csv("#klinik, özet; #klinik  sınav");
    assert(parsed_tags.size() == 3 && parsed_tags[0] == "klinik" && parsed_tags[1] == "özet" && parsed_tags[2] == "sınav");

    // 2. Standalone note creation, duplicate slug dedup, pin, folder/tag filtering
    std::string root = "/tmp/habit3ds_v3_vault";
    AppState st{};
    st.today = {2026, 12, 22};
    st.selected_date = st.today;

    std::string s1 = st.create_standalone_note("Klinik Özet", "Staj", {"klinik", "özet"});
    std::string s2 = st.create_standalone_note("Klinik Özet", "Ders", {"ders"});
    assert(s1 == "klinik-ozet" && s2 == "klinik-ozet-2");
    assert(st.toggle_note_pin(s2, NoteScope::Standalone));

    // Pinned note sorts first in All mode
    auto all_list = st.filtered_notes(NotesFilterMode::All, "", "");
    assert(all_list.size() == 2 && all_list[0].slug == s2);

    // Filter by tag & folder
    assert(st.filtered_notes(NotesFilterMode::All, "klinik", "").size() == 1);
    assert(st.filtered_notes(NotesFilterMode::All, "", "Ders").size() == 1);
    assert(st.collect_all_note_tags().size() == 3);
    assert(st.collect_all_note_folders().size() == 2);

    // 3. Block CRUD, 1-tap checklist toggle, D-Pad reorder (move_note_block), word count
    uint32_t b1 = st.append_note_block(s1, NoteScope::Standalone, BlockKind::Heading1, "Giriş");
    uint32_t b2 = st.append_note_block(s1, NoteScope::Standalone, BlockKind::Checklist, "EKG bak");
    uint32_t b3 = st.insert_note_block_after(s1, NoteScope::Standalone, 1, BlockKind::Quote, "Klinik not");
    assert(b1 && b2 && b3);
    assert(st.toggle_note_checklist(s1, NoteScope::Standalone, b2));
    assert(st.move_note_block(s1, NoteScope::Standalone, b3, -1)); // Move Quote above Checklist
    {
        const NoteDocument* doc = st.find_note(s1, NoteScope::Standalone);
        assert(doc && doc->blocks.size() == 3 && doc->blocks[1].id == b3 && doc->blocks[2].id == b2);
        assert(doc->blocks[2].checked && markdown::count_words(*doc) == 5);
    }
    assert(st.edit_note_block(s1, NoteScope::Standalone, b1, "Klinik Giriş"));
    assert(st.set_note_block_kind(s1, NoteScope::Standalone, b3, BlockKind::Bullet));
    assert(st.delete_note_block(s1, NoteScope::Standalone, b3));
    assert(st.find_note(s1, NoteScope::Standalone)->blocks.size() == 2);

    // 4. Quick Capture to Inbox (notes/inbox.md)
    st.quick_capture_to_inbox("- [ ] Doz tablosunu kontrol et");
    const NoteDocument* inbox = st.find_note("inbox", NoteScope::Inbox);
    assert(inbox && inbox->blocks.size() == 1 && inbox->blocks[0].kind == BlockKind::Checklist);

    // 5. Sync to SD (.md files), delete s2 from disk, verify reload & undo restoration!
    assert(storage::save_all(st, root, false));
    assert(st.delete_note(s2, NoteScope::Standalone));
    assert(storage::save_all(st, root, false));

    // Reload from fresh AppState -> s1 & inbox exist, s2 physically deleted!
    AppState reloaded{};
    reloaded.today = st.today;
    assert(storage::load_all(reloaded, root));
    assert(reloaded.find_note(s1, NoteScope::Standalone) != nullptr);
    assert(reloaded.find_note("inbox", NoteScope::Inbox) != nullptr);
    assert(reloaded.find_note(s2, NoteScope::Standalone) == nullptr);
    assert(reloaded.find_note(s1, NoteScope::Standalone)->count_checklist_done() == 1);

    // Undo deletion in original state restores s2 and writes it back to disk!
    assert(st.undo());
    assert(st.find_note(s2, NoteScope::Standalone) != nullptr);
    assert(storage::save_all(st, root, false));
    AppState reloaded2{};
    reloaded2.today = st.today;
    assert(storage::load_all(reloaded2, root));
    assert(reloaded2.find_note(s2, NoteScope::Standalone) != nullptr);
}


static void test_v4_deep_analytics_avoidance_and_focus_timer() {
    AppState st{};
    Date today{2026, 12, 22}; // Tuesday
    st.today = today;
    st.selected_date = today;

    // 1. Avoidance habit: completed preserves streak, explicit Failed breaks streak immediately!
    uint32_t h_avoid = st.add_habit("Şeker yok", HabitKind::Avoidance, ScheduleKind::Daily, kDaysAll, 7, 1, 10, 10, "");
    st.find_habit(h_avoid)->created_date = {2026, 12, 18};
    st.trigger_habit_primary(h_avoid, {2026, 12, 19});
    st.trigger_habit_primary(h_avoid, {2026, 12, 20});
    st.trigger_habit_primary(h_avoid, {2026, 12, 21});
    assert(analytics::compute_habit_metrics(*st.find_habit(h_avoid), st.logs, today).current_streak == 3);
    // Explicit slip on today via secondary action -> breaks streak immediately to 0!
    st.trigger_habit_secondary(h_avoid, today);
    assert(analytics::find_log(st.logs, h_avoid, today)->status == HabitEntryStatus::Failed);
    assert(analytics::compute_habit_metrics(*st.find_habit(h_avoid), st.logs, today).current_streak == 0);
    // Another secondary cycles Failed -> Skipped (restores honest streak = 3)
    st.trigger_habit_secondary(h_avoid, today);
    assert(analytics::find_log(st.logs, h_avoid, today)->status == HabitEntryStatus::Skipped);
    assert(analytics::compute_habit_metrics(*st.find_habit(h_avoid), st.logs, today).current_streak == 3);

    // 2. Edit habit + 16-week contribution grid + weekday breakdown + honest correlations
    uint32_t h_study = st.add_habit("Ders", HabitKind::Quant, ScheduleKind::Daily, kDaysAll, 7, 2, 600, 150, "dk");
    uint32_t h_sleep = st.add_habit("Uyku", HabitKind::Quant, ScheduleKind::Daily, kDaysAll, 7, 4, 75, 5, "sa");
    assert(st.edit_habit(h_study, "Klinik Ders", HabitKind::Quant, ScheduleKind::Daily, kDaysAll, 7, 2, 600, 150, "dk"));
    assert(st.find_habit(h_study)->name == "Klinik Ders");

    // Seed 6 days: 3 days where study is done + tasks done (100%), 3 days where study missed + tasks missed (0%)
    for (int i = 1; i <= 3; ++i) {
        Date d = calendar::add_days(today, -i);
        st.log_habit_minutes(h_study, d, 60);
        uint32_t aid = st.add_agenda_item("Görev " + std::to_string(i), d);
        st.toggle_agenda_done(aid);
    }
    for (int i = 4; i <= 6; ++i) {
        Date d = calendar::add_days(today, -i);
        st.add_agenda_item("Görev " + std::to_string(i), d); // Left pending
    }

    ContributionGrid16w g16 = analytics::compute_16week_grid(st.habits, st.logs, today, h_study);
    assert(g16.active_days == 3);
    // Today is Tuesday (row 1) of last column (col 15) -> Wednesday (row 2) must be future (255)!
    assert(g16.levels[15 * 7 + 2] == 255u);

    WeekdayBreakdown wb = analytics::compute_weekday_breakdown(st.habits, st.logs, today, h_study, 28);
    assert(wb.done_cnt[0] >= 1); // Monday Dec 21 completed

    auto corrs = analytics::compute_correlations(st.habits, st.logs, st.agenda, today, h_study);
    assert(!corrs.empty() && corrs[0].label == "Ajanda görevleri" && corrs[0].delta_pct == 100);

    // 3. FocusTimer (Pomodoro 25/5 + Stopwatch + dim-mode + smart dk/sa auto-logging)
    FocusTimer ft{};
    ft.configure_preset(0); // 25 / 5
    ft.bind_habit(h_study, "Klinik Ders");
    assert(ft.format_display_clock() == "25:00");
    ft.start_or_pause();
    assert(!ft.tick_seconds(1000));
    assert(ft.tick_seconds(500)); // Reaches 0 -> finishes work session!
    assert(ft.cycles_completed == 1 && ft.phase == FocusPhase::Break && ft.focused_minutes() == 25);

    // Log 25 min to "dk" habit (+250 in x10) and 30 min to "sa" habit (+5 = 0.5 sa in x10)!
    assert(st.log_habit_minutes(h_study, today, ft.focused_minutes()));
    assert(analytics::find_log(st.logs, h_study, today)->value_x10 == 250);
    assert(st.log_habit_minutes(h_sleep, today, 30));
    assert(analytics::find_log(st.logs, h_sleep, today)->value_x10 == 5);

    // Battery-dim auto activation after 900 idle frames while running
    ft.set_mode(FocusMode::Stopwatch);
    ft.start_or_pause();
    ft.tick_seconds(3665); // 1:01:05
    assert(ft.format_display_clock() == "1:01:05");
    for (int f = 0; f < 900; ++f) ft.tick_frame_idle();
    assert(ft.dim_active);
    ft.notify_user_activity();
    assert(!ft.dim_active);
}


static void test_v5_global_search_export_restore_and_themes() {
    // 1. All 4 architectural themes produce distinct, valid tokens & 5-step ramps
    for (uint8_t m = 0; m < kThemeModeCount; ++m) {
        auto tm = static_cast<ThemeMode>(m);
        ThemeTokens tok = theme::make_tokens(tm, 2);
        HeatmapRamp rmp = theme::build_heatmap_ramp(tm, 2);
        assert(tok.bg != tok.text_primary);
        assert(rmp[0] == tok.heat_empty && rmp[4] != rmp[0]);
    }
    assert(theme::make_tokens(ThemeMode::HighContrast, 0).bg == Color::hex(0x000000));
    assert(theme::make_tokens(ThemeMode::RetroMono, 0).bg == Color::hex(0xCAD4B4));

    // 2. Turkish-aware case-insensitive Global Search across Habits, Agenda & Notes
    std::string root = "/tmp/habit3ds_v5_suite";
    AppState st{};
    st.today = {2026, 12, 22};
    st.selected_date = st.today;
    st.config.theme = ThemeMode::RetroMono;
    st.config.depth_3d = true;

    uint32_t h1 = st.add_habit("İngilizce Okuma", HabitKind::Boolean, ScheduleKind::Daily, kDaysAll, 7, 0, 10, 10, "");
    st.trigger_habit_primary(h1, st.today);
    uint32_t a1 = st.add_agenda_item("Şubat staj hazırlığı", st.today, TimeOfDay{15, 0}, 60, Priority::High, Recurrence::None, "Klinik");
    std::string slug = st.create_standalone_note("Kardiyoloji Özeti", "Staj", {"ekg", "klinik"});
    st.append_note_block(slug, NoteScope::Standalone, BlockKind::Paragraph, "Atriyal fibrilasyon şok protokolü");

    // Search "İNGİLİZCE" with ASCII lowercase "ingilizce" -> matches Turkish İ!
    auto q1 = search::query_all(st, "ingilizce");
    assert(q1.size() == 1 && q1[0].kind == SearchHitKind::Habit && q1[0].id == h1);

    // Search "ŞUBAT" with lowercase "şubat" -> matches Agenda item!
    auto q2 = search::query_all(st, "şubat");
    assert(q2.size() == 1 && q2[0].kind == SearchHitKind::Agenda && q2[0].id == a1);

    // Search inside Note block body ("fibrilasyon") & tag ("EKG")!
    auto q3 = search::query_all(st, "fibrilasyon");
    assert(q3.size() == 1 && q3[0].kind == SearchHitKind::Note && q3[0].note_ref.slug == slug);
    auto q4 = search::query_all(st, "EKG");
    assert(q4.size() == 1 && q4[0].kind == SearchHitKind::Note);

    // 3. Full CSV + Markdown Export
    ExportReport rep = storage::export_all(st, root);
    assert(rep.ok && rep.habit_rows == 1 && rep.agenda_rows == 1 && rep.note_count == 1);
    {
        std::ifstream ifs(root + "/export/habit3ds_ozet.md");
        assert(ifs.is_open());
        std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        assert(content.find("İngilizce Okuma") != std::string::npos);
        assert(content.find("Şubat staj hazırlığı") != std::string::npos);
    }

    // 4. Backup Listing & In-App Safe Restore (plus Undo)
    assert(storage::save_all(st, root, false));
    assert(storage::create_manual_backup(st, root));
    auto bks = storage::list_backups(root);
    assert(!bks.empty() && bks[0].filename == "data_2026-12-22.json");

    // Mutate state heavily, then restore from backup!
    st.add_habit("Geçici", HabitKind::Boolean, ScheduleKind::Daily, kDaysAll, 7, 1, 10, 10, "");
    assert(st.habits.size() == 2);
    assert(storage::restore_backup(st, root, bks[0].filename));
    assert(st.habits.size() == 1 && st.habits[0].name == "İngilizce Okuma");

    // Verify RetroMono theme + depth_3d persist cleanly in config.json!
    st.config_dirty = true;
    assert(storage::save_all(st, root, false));
    AppState loaded{};
    loaded.today = st.today;
    assert(storage::load_all(loaded, root));
    assert(loaded.config.theme == ThemeMode::RetroMono && loaded.config.depth_3d == true);
}

int main() {
    RUN_TEST(test_calendar_and_theme);
    RUN_TEST(test_honest_streaks_skip_and_weekly_quota);
    RUN_TEST(test_markdown_obsidian_roundtrip);
    RUN_TEST(test_undo_rollover_and_atomic_storage);
    RUN_TEST(test_v2_agenda_calendar_recurrence_and_rollover);
    RUN_TEST(test_v3_notes_vault_blocks_and_obsidian_sync);
    RUN_TEST(test_v4_deep_analytics_avoidance_and_focus_timer);
    RUN_TEST(test_v5_global_search_export_restore_and_themes);
    std::printf("All %d Habit3DS v5.0 complete core + search + export + storage unit tests passed.\n", g_tests_run);
    return 0;
}
