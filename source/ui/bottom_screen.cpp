#include "app_ui.hpp"

#include <algorithm>
#include <cstdio>
#include <ctime>

#ifdef __3DS__
#include <3ds.h>
#else
#define KEY_A      (1u << 0)
#define KEY_B      (1u << 1)
#define KEY_SELECT (1u << 2)
#define KEY_START  (1u << 3)
#define KEY_DRIGHT (1u << 4)
#define KEY_DLEFT  (1u << 5)
#define KEY_DUP    (1u << 6)
#define KEY_DDOWN  (1u << 7)
#define KEY_R      (1u << 8)
#define KEY_L      (1u << 9)
#define KEY_X      (1u << 10)
#define KEY_Y      (1u << 11)
#define KEY_ZL     (1u << 14)
#define KEY_ZR     (1u << 15)
#endif

namespace habit3ds {
namespace app_ui {

namespace {

constexpr int kRowH        = 36;
constexpr int kListY       = 32;
constexpr int kVisRows     = 4;
constexpr int kRowStep     = 38;
constexpr int kSubListY    = 54;
constexpr int kSubVisRows  = 3;
constexpr int kRollVis     = 4;

void poll_telemetry(UiContext& ctx) {
    std::time_t now = std::time(nullptr);
    std::tm* lt = std::localtime(&now);
    if (lt) {
        ctx.clock_hour = lt->tm_hour;
        ctx.clock_min  = lt->tm_min;
        Date wall{
            static_cast<int16_t>(lt->tm_year + 1900),
            static_cast<uint8_t>(lt->tm_mon + 1),
            static_cast<uint8_t>(lt->tm_mday)
        };
        if (calendar::is_valid_date(wall)) {
            Date logical = calendar::resolve_logical_date(
                wall, static_cast<uint8_t>(lt->tm_hour), ctx.state.config.day_cutoff_hour);
            bool follow_today = (ctx.state.selected_date == ctx.state.today);
            ctx.state.today = logical;
            if (follow_today) ctx.state.selected_date = logical;
        }
    }
#ifdef __3DS__
    if (ctx.ptmu_ready) {
        u8 lvl = 5, chg = 0;
        if (R_SUCCEEDED(PTMU_GetBatteryLevel(&lvl))) ctx.battery_level = lvl;
        if (R_SUCCEEDED(PTMU_GetBatteryChargeState(&chg))) ctx.charging = (chg != 0);
    }
#endif
}

void save_if_dirty(UiContext& ctx, bool rotate_daily = false) {
    if (ctx.state.data_dirty || ctx.state.config_dirty ||
        !ctx.state.dirty_notes.empty() || !ctx.state.deleted_notes.empty()) {
        storage::save_all(ctx.state, ctx.storage_root, rotate_daily);
    }
}

void open_note_in_editor(UiContext& ctx, const NoteRef& ref) {
    ctx.state.active_note   = ref;
    ctx.state.notes_editing = true;
    ctx.state.block_cursor  = 0;
    ctx.state.block_scroll  = 0;
    ctx.state.top_scroll_y  = 0.0f;
}

void open_habit_editor(UiContext& ctx, uint32_t edit_id) {
    HabitDraft d{};
    if (edit_id != 0) {
        const Habit* h = ctx.state.find_habit(edit_id);
        if (h) {
            d.edit_id      = h->id;
            d.name         = h->name;
            d.kind         = h->kind;
            d.schedule     = h->schedule;
            d.weekday_mask = h->weekday_mask;
            d.weekly_quota = h->weekly_quota;
            d.accent_index = h->accent_index;
            d.target_x10   = h->target_x10;
            d.step_x10     = h->step_x10;
            d.unit         = h->unit;
        }
    }
    if (d.edit_id == 0) {
        d.accent_index = static_cast<uint8_t>(ctx.state.habits.size() % kAccentCount);
    }
    ctx.habit_draft  = std::move(d);
    ctx.modal        = UiModal::HabitEditor;
    ctx.modal_cursor = 0;
}

void open_focus_timer(UiContext& ctx, FocusLinkKind link_kind, uint32_t link_id) {
    if (link_kind == FocusLinkKind::Habit) {
        if (const Habit* h = ctx.state.find_habit(link_id)) {
            ctx.focus_timer.bind_habit(h->id, h->name);
        } else {
            ctx.focus_timer.bind_free();
        }
    } else if (link_kind == FocusLinkKind::Agenda) {
        if (const AgendaItem* a = ctx.state.find_agenda_item(link_id)) {
            ctx.focus_timer.bind_agenda(a->id, a->title);
        } else {
            ctx.focus_timer.bind_free();
        }
    } else if (ctx.focus_timer.link_label.empty()) {
        ctx.focus_timer.bind_free();
    }
    ctx.focus_timer.notify_user_activity();
    ctx.last_timer_epoch = static_cast<int64_t>(std::time(nullptr));
    ctx.modal = UiModal::FocusTimer;
    ctx.modal_cursor = 0;
}

void commit_focus_session(UiContext& ctx) {
    FocusTimer& ft = ctx.focus_timer;
    uint32_t mins = ft.focused_minutes();
    if (ft.link_kind == FocusLinkKind::Habit && ft.link_id != 0) {
        uint32_t to_log = (mins > 0) ? mins : 1u;
        if (ctx.state.log_habit_minutes(ft.link_id, ctx.state.selected_date, to_log)) {
            save_if_dirty(ctx);
            char msg[48];
            std::snprintf(msg, sizeof(msg), "%u dk alışkanlığa işlendi.", static_cast<unsigned>(to_log));
            ctx.state.show_toast(msg);
        }
    } else if (ft.link_kind == FocusLinkKind::Agenda && ft.link_id != 0) {
        const AgendaItem* a = ctx.state.find_agenda_item(ft.link_id);
        if (a && a->status == AgendaStatus::Pending) {
            ctx.state.toggle_agenda_done(ft.link_id);
            save_if_dirty(ctx);
            ctx.state.show_toast("Odak bitti • Görev tamamlandı.");
        }
    } else if (mins > 0) {
        char msg[48];
        std::snprintf(msg, sizeof(msg), "%u dk odak tamamlandı.", static_cast<unsigned>(mins));
        ctx.state.show_toast(msg);
    }
    ft.work_elapsed_sec = 0;
    ft.finished_session = false;
}

void cycle_focus_target(UiContext& ctx, int dir) {
    struct Target { FocusLinkKind k; uint32_t id; std::string lbl; };
    std::vector<Target> targets;
    targets.push_back({FocusLinkKind::Free, 0, "Serbest Odak"});
    for (const auto& h : ctx.state.habits) {
        if (!h.archived) targets.push_back({FocusLinkKind::Habit, h.id, h.name});
    }
    for (uint32_t aid : ctx.state.agenda_for_date(ctx.state.selected_date)) {
        const AgendaItem* a = ctx.state.find_agenda_item(aid);
        if (a && a->status == AgendaStatus::Pending) {
            targets.push_back({FocusLinkKind::Agenda, a->id, a->title});
        }
    }
    int cur = 0;
    for (size_t i = 0; i < targets.size(); ++i) {
        if (targets[i].k == ctx.focus_timer.link_kind && targets[i].id == ctx.focus_timer.link_id) {
            cur = static_cast<int>(i);
            break;
        }
    }
    int n = static_cast<int>(targets.size());
    int nxt = (cur + dir + n) % n;
    const auto& t = targets[static_cast<size_t>(nxt)];
    if (t.k == FocusLinkKind::Free) ctx.focus_timer.bind_free();
    else if (t.k == FocusLinkKind::Habit) ctx.focus_timer.bind_habit(t.id, t.lbl);
    else ctx.focus_timer.bind_agenda(t.id, t.lbl);
}

void open_agenda_editor(UiContext& ctx, uint32_t edit_id) {
    AgendaDraft d{};
    if (edit_id != 0) {
        const AgendaItem* it = ctx.state.find_agenda_item(edit_id);
        if (it) {
            d.edit_id      = it->id;
            d.title        = it->title;
            d.date         = it->date;
            d.has_time     = it->start_time.has_value();
            d.start_time   = it->start_time.value_or(TimeOfDay{9, 0});
            d.duration_min = it->duration_min > 0 ? it->duration_min : 60;
            d.priority     = it->priority;
            d.recurrence   = it->recurrence;
            d.category     = it->category;
        }
    }
    if (d.edit_id == 0) {
        d.date = ctx.state.selected_date;
        d.has_time = false;
        d.start_time = TimeOfDay{9, 0};
        d.duration_min = 60;
    }
    ctx.agenda_draft = std::move(d);
    ctx.modal = UiModal::AgendaEditor;
    ctx.modal_cursor = 0;
}

void open_note_meta_modal(UiContext& ctx, bool create_new, const NoteRef& existing_ref = {}) {
    NoteMetaDraft d{};
    d.is_new = create_new;
    if (!create_new) {
        const NoteDocument* doc = ctx.state.find_note(existing_ref.slug, existing_ref.scope);
        if (!doc) return;
        d.ref      = existing_ref;
        d.title    = doc->title;
        d.folder   = doc->folder;
        d.tags_csv = markdown::format_tags_csv(doc->tags);
        d.pinned   = doc->pinned;
    }
    ctx.note_meta    = std::move(d);
    ctx.modal        = UiModal::NoteMeta;
    ctx.modal_cursor = 0;
}

void open_rollover_modal(UiContext& ctx) {
    ctx.modal = UiModal::Rollover;
    ctx.modal_cursor = 0;
    ctx.rollover_scroll = 0;
}

void prompt_quick_task(UiContext& ctx) {
    std::string title;
    if (input::swkbd_prompt("Hızlı görev (örn. Özet çıkar)", "", title, 80) && !title.empty()) {
        ctx.state.add_agenda_item(title, ctx.state.selected_date);
        save_if_dirty(ctx);
        ctx.state.show_toast("Görev eklendi.");
    }
}

void prompt_quick_inbox(UiContext& ctx) {
    std::string text;
    if (input::swkbd_prompt("Hızlı yakalama (Gelen Kutusu)...", "", text, 200) && !text.empty()) {
        ctx.state.quick_capture_to_inbox(text);
        save_if_dirty(ctx);
    }
}

void prompt_quick_daily_note(UiContext& ctx) {
    std::string text;
    if (input::swkbd_prompt("Günlük not bloğu...", "", text, 200) && !text.empty()) {
        BlockKind bk = BlockKind::Paragraph;
        std::string clean = text;
        if (text.rfind("# ", 0) == 0)          { bk = BlockKind::Heading1;  clean = text.substr(2); }
        else if (text.rfind("## ", 0) == 0)    { bk = BlockKind::Heading2;  clean = text.substr(3); }
        else if (text.rfind("- [ ] ", 0) == 0) { bk = BlockKind::Checklist; clean = text.substr(6); }
        else if (text.rfind("- ", 0) == 0)     { bk = BlockKind::Bullet;    clean = text.substr(2); }
        else if (text.rfind("> ", 0) == 0)     { bk = BlockKind::Quote;     clean = text.substr(2); }
        ctx.state.append_daily_note_block(ctx.state.selected_date, bk, clean);
        save_if_dirty(ctx);
        ctx.state.show_toast("Günlük nota eklendi.");
    }
}

void trigger_today_row_primary(UiContext& ctx, int idx) {
    if (idx < 0 || idx >= static_cast<int>(ctx.today_rows.size())) return;
    const TodayRow& r = ctx.today_rows[static_cast<size_t>(idx)];
    audio::play_tick(ctx.state.config.sound_enabled);
    switch (r.kind) {
        case TodayRowKind::Rollover:
            open_rollover_modal(ctx);
            break;
        case TodayRowKind::Habit:
            ctx.state.trigger_habit_primary(r.id, ctx.state.selected_date);
            audio::play_confirm(ctx.state.config.sound_enabled);
            save_if_dirty(ctx);
            break;
        case TodayRowKind::Task:
            ctx.state.toggle_agenda_done(r.id);
            audio::play_confirm(ctx.state.config.sound_enabled);
            save_if_dirty(ctx);
            break;
        case TodayRowKind::DailyNote: {
            NoteDocument& dn = ctx.state.ensure_daily_note(ctx.state.selected_date);
            ctx.state.active_tab = MainTab::Notes;
            ctx.state.notes_filter = NotesFilterMode::Daily;
            open_note_in_editor(ctx, NoteRef{dn.slug, NoteScope::Daily});
            save_if_dirty(ctx);
            break;
        }
    }
}

void trigger_today_row_secondary(UiContext& ctx, int idx) {
    if (idx < 0 || idx >= static_cast<int>(ctx.today_rows.size())) return;
    const TodayRow& r = ctx.today_rows[static_cast<size_t>(idx)];
    audio::play_tick(ctx.state.config.sound_enabled);
    if (r.kind == TodayRowKind::Habit) {
        ctx.state.trigger_habit_secondary(r.id, ctx.state.selected_date);
        save_if_dirty(ctx);
    } else if (r.kind == TodayRowKind::Task) {
        ctx.state.defer_agenda_to_tomorrow(r.id);
        save_if_dirty(ctx);
    } else if (r.kind == TodayRowKind::Rollover) {
        ctx.state.rollover_overdue_to_today();
        save_if_dirty(ctx);
    } else if (r.kind == TodayRowKind::DailyNote) {
        prompt_quick_daily_note(ctx);
    }
}

std::vector<uint32_t> active_habit_ids(const AppState& st) {
    std::vector<uint32_t> out;
    for (const auto& h : st.habits) if (!h.archived) out.push_back(h.id);
    return out;
}

// ---- Modal Updaters ----
void update_add_modal(UiContext& ctx) {
    const InputState& in = ctx.input;
    if (in.down & KEY_B) { ctx.modal = UiModal::None; return; }
    if (in.repeat & KEY_DDOWN) ctx.modal_cursor = (ctx.modal_cursor + 1) % 5;
    if (in.repeat & KEY_DUP)   ctx.modal_cursor = (ctx.modal_cursor + 4) % 5;

    int picked = (in.down & KEY_A) ? ctx.modal_cursor : -1;
    if (in.touch_up) {
        for (int i = 0; i < 5; ++i) {
            Rect rr{16, 36 + i * 38, 288, 32};
            if (rr.contains(in.last_tx, in.last_ty)) { picked = i; break; }
        }
    }
    if (picked >= 0) {
        audio::play_tick(ctx.state.config.sound_enabled);
        ctx.modal = UiModal::None;
        if (picked == 0) open_habit_editor(ctx, 0);
        else if (picked == 1) open_agenda_editor(ctx, 0);
        else if (picked == 2) open_note_meta_modal(ctx, true);
        else if (picked == 3) {
            if (ctx.focused_habit_id != 0) open_focus_timer(ctx, FocusLinkKind::Habit, ctx.focused_habit_id);
            else open_focus_timer(ctx, FocusLinkKind::Free, 0);
        }
    }
}

void update_habit_editor_modal(UiContext& ctx) {
    const InputState& in = ctx.input;
    HabitDraft& d = ctx.habit_draft;
    if (in.down & KEY_B) { ctx.modal = UiModal::None; return; }

    constexpr int kRows = 7; // 0:Ad, 1:Tür, 2:Plan, 3:Kural, 4:Hedef/Adım, 5:Birim, 6:Renk
    if (in.repeat & KEY_DDOWN) ctx.modal_cursor = (ctx.modal_cursor + 1) % (kRows + 1);
    if (in.repeat & KEY_DUP)   ctx.modal_cursor = (ctx.modal_cursor + kRows) % (kRows + 1);

    bool press_a = (in.down & KEY_A) != 0;
    int dir = (in.down & KEY_DRIGHT) ? 1 : ((in.down & KEY_DLEFT) ? -1 : 0);

    if (in.touch_up) {
        Rect r_save{12, 206, d.edit_id ? 196 : 200, 28};
        Rect r_arch{216, 206, 92, 28};
        if (r_save.contains(in.last_tx, in.last_ty)) {
            ctx.modal_cursor = kRows;
            press_a = true;
        } else if (r_arch.contains(in.last_tx, in.last_ty)) {
            audio::play_tick(ctx.state.config.sound_enabled);
            if (d.edit_id == 0) { ctx.modal = UiModal::None; return; }
            if (!d.archive_armed) {
                d.archive_armed = true;
                ctx.state.show_toast("Arşivlemek için tekrar bas.");
            } else {
                ctx.state.archive_habit(d.edit_id);
                save_if_dirty(ctx);
                ctx.state.show_toast("Alışkanlık arşivlendi.");
                ctx.modal = UiModal::None;
            }
            return;
        } else {
            for (int i = 0; i < kRows; ++i) {
                Rect rr{12, 28 + i * 25, 296, 22};
                if (rr.contains(in.last_tx, in.last_ty)) {
                    ctx.modal_cursor = i;
                    // Individual 7-day bitmask pills when schedule == SpecificDays on row 3
                    if (i == 3 && d.schedule == ScheduleKind::SpecificDays && in.last_tx >= 92) {
                        int wd = (in.last_tx - 92) / 30;
                        if (wd >= 0 && wd < 7) {
                            uint8_t bit = static_cast<uint8_t>(1u << wd);
                            uint8_t next_mask = d.weekday_mask ^ bit;
                            if (next_mask != 0) d.weekday_mask = next_mask;
                            audio::play_tick(ctx.state.config.sound_enabled);
                            return;
                        }
                    }
                    press_a = true;
                    break;
                }
            }
        }
    }

    if (press_a || dir != 0) {
        audio::play_tick(ctx.state.config.sound_enabled);
        if (ctx.modal_cursor == 0 && press_a) {
            std::string n_in;
            if (input::swkbd_prompt("Alışkanlık adı", d.name, n_in, 48)) d.name = n_in;
        } else if (ctx.modal_cursor == 1) {
            int k = (static_cast<int>(d.kind) + ((dir != 0) ? dir : 1) + 3) % 3;
            d.kind = static_cast<HabitKind>(k);
        } else if (ctx.modal_cursor == 2) {
            int s = (static_cast<int>(d.schedule) + ((dir != 0) ? dir : 1) + 3) % 3;
            d.schedule = static_cast<ScheduleKind>(s);
            if (d.schedule == ScheduleKind::SpecificDays && d.weekday_mask == 0) d.weekday_mask = kDaysWeekdays;
        } else if (ctx.modal_cursor == 3) {
            if (d.schedule == ScheduleKind::TimesPerWeek) {
                int q = static_cast<int>(d.weekly_quota) + ((dir != 0) ? dir : 1);
                if (q < 1) q = 7;
                if (q > 7) q = 1;
                d.weekly_quota = static_cast<uint8_t>(q);
            } else if (d.schedule == ScheduleKind::SpecificDays) {
                static constexpr uint8_t kMasks[4] = {
                    kDaysWeekdays,
                    static_cast<uint8_t>(kDayMon | kDayWed | kDayFri),
                    static_cast<uint8_t>(kDayTue | kDayThu | kDaySat),
                    kDaysAll
                };
                int cur = 0;
                for (int k = 0; k < 4; ++k) if (d.weekday_mask == kMasks[k]) cur = k;
                d.weekday_mask = kMasks[(cur + ((dir != 0) ? dir : 1) + 4) % 4];
            }
        } else if (ctx.modal_cursor == 4 && d.kind == HabitKind::Quant) {
            if (press_a) {
                std::string ts, ss;
                if (input::swkbd_prompt("Günlük hedef (örn. 60 veya 2500)", format_x10(d.target_x10), ts, 12)) {
                    int v = std::atoi(ts.c_str());
                    if (v > 0) d.target_x10 = v * 10;
                }
                if (input::swkbd_prompt("Artış adımı (örn. 15 veya 250)", format_x10(d.step_x10), ss, 12)) {
                    int v = std::atoi(ss.c_str());
                    if (v > 0) d.step_x10 = v * 10;
                }
            } else {
                d.target_x10 = std::max<int32_t>(10, d.target_x10 + dir * d.step_x10);
            }
        } else if (ctx.modal_cursor == 5 && d.kind == HabitKind::Quant) {
            if (press_a) {
                std::string u_in;
                if (input::swkbd_prompt("Birim (dk, sa, ml, sayfa)", d.unit, u_in, 16)) d.unit = u_in;
            } else {
                static constexpr const char* kUnits[5] = {"dk", "sa", "ml", "sayfa", "adet"};
                int cur = 0;
                for (int k = 0; k < 5; ++k) if (d.unit == kUnits[k]) cur = k;
                d.unit = kUnits[(cur + dir + 5) % 5];
            }
        } else if (ctx.modal_cursor == 6) {
            d.accent_index = static_cast<uint8_t>((d.accent_index + ((dir != 0) ? dir : 1) + kAccentCount) % kAccentCount);
        } else if (ctx.modal_cursor == kRows && press_a) {
            if (d.name.empty()) {
                std::string n_in;
                if (input::swkbd_prompt("Alışkanlık adı", "", n_in, 48)) d.name = n_in;
            }
            if (d.name.empty()) { ctx.state.show_toast("Ad gerekli."); return; }
            int32_t tgt = (d.kind == HabitKind::Quant) ? d.target_x10 : 10;
            int32_t stp = (d.kind == HabitKind::Quant) ? d.step_x10   : 10;
            std::string unt = (d.kind == HabitKind::Quant) ? d.unit : "";
            if (d.edit_id != 0) {
                ctx.state.edit_habit(d.edit_id, d.name, d.kind, d.schedule, d.weekday_mask, d.weekly_quota, d.accent_index, tgt, stp, unt);
                ctx.state.show_toast("Alışkanlık güncellendi.");
            } else {
                ctx.state.add_habit(d.name, d.kind, d.schedule, d.weekday_mask, d.weekly_quota, d.accent_index, tgt, stp, unt);
                ctx.state.show_toast("Alışkanlık eklendi.");
            }
            save_if_dirty(ctx);
            ctx.modal = UiModal::None;
        }
    }
}

void update_focus_timer_modal(UiContext& ctx) {
    const InputState& in = ctx.input;
    FocusTimer& ft = ctx.focus_timer;

    // Advance wall-clock seconds deterministically
    int64_t now_epoch = static_cast<int64_t>(std::time(nullptr));
    if (ctx.last_timer_epoch > 0 && now_epoch > ctx.last_timer_epoch) {
        uint32_t dt = static_cast<uint32_t>(std::min<int64_t>(now_epoch - ctx.last_timer_epoch, 60));
        if (ft.tick_seconds(dt)) {
            audio::play_chime(ctx.state.config.sound_enabled);
            commit_focus_session(ctx);
        }
    }
    ctx.last_timer_epoch = now_epoch;

    // Wake from battery-saving dim screen on any touch or button press without executing accidental action
    bool any_input = (in.down != 0) || in.touch_down || in.touch_up;
    if (ft.dim_active) {
        if (any_input) {
            ft.notify_user_activity();
            audio::play_tick(ctx.state.config.sound_enabled);
        }
        return;
    }

    if (any_input) ft.notify_user_activity();
    else ft.tick_frame_idle();

    if (in.down & KEY_B) {
        ft.running = false;
        ctx.modal = UiModal::None;
        return;
    }
    if (in.down & KEY_A) {
        audio::play_tick(ctx.state.config.sound_enabled);
        ft.start_or_pause();
        return;
    }
    if (in.down & KEY_Y) {
        audio::play_tick(ctx.state.config.sound_enabled);
        ft.reset();
        return;
    }
    if (in.down & KEY_X) {
        audio::play_tick(ctx.state.config.sound_enabled);
        ft.running = false;
        commit_focus_session(ctx);
        ft.reset();
        return;
    }
    if (in.down & (KEY_DLEFT | KEY_DRIGHT)) {
        int dir = (in.down & KEY_DRIGHT) ? 1 : -1;
        audio::play_tick(ctx.state.config.sound_enabled);
        if (ft.mode == FocusMode::Pomodoro && !ft.running) {
            ft.configure_preset(static_cast<uint8_t>((ft.preset_idx + dir + 4) % 4));
        } else {
            cycle_focus_target(ctx, dir);
        }
        return;
    }

    if (in.touch_up) {
        Rect r_pom{10,  10, 96, 24};
        Rect r_sw{110,  10, 96, 24};
        Rect r_dim{212, 10, 98, 24};
        Rect r_lnk{10,  42, 300, 30};
        Rect r_pre{10,  80, 300, 30};
        Rect r_run{10,  122, 196, 46};
        Rect r_rst{214, 122, 96,  46};
        Rect r_log{10,  178, 196, 36};
        Rect r_cls{214, 178, 96,  36};

        if (r_pom.contains(in.last_tx, in.last_ty)) { audio::play_tick(ctx.state.config.sound_enabled); ft.set_mode(FocusMode::Pomodoro); return; }
        if (r_sw.contains(in.last_tx, in.last_ty))  { audio::play_tick(ctx.state.config.sound_enabled); ft.set_mode(FocusMode::Stopwatch); return; }
        if (r_dim.contains(in.last_tx, in.last_ty)) {
            audio::play_tick(ctx.state.config.sound_enabled);
            if (ft.running) ft.dim_active = true;
            else ft.dim_enabled = !ft.dim_enabled;
            return;
        }
        if (r_lnk.contains(in.last_tx, in.last_ty)) { audio::play_tick(ctx.state.config.sound_enabled); cycle_focus_target(ctx, 1); return; }
        if (ft.mode == FocusMode::Pomodoro && r_pre.contains(in.last_tx, in.last_ty)) {
            audio::play_tick(ctx.state.config.sound_enabled);
            ft.configure_preset(static_cast<uint8_t>((ft.preset_idx + 1) % 4));
            return;
        }
        if (r_run.contains(in.last_tx, in.last_ty)) { audio::play_tick(ctx.state.config.sound_enabled); ft.start_or_pause(); return; }
        if (r_rst.contains(in.last_tx, in.last_ty)) { audio::play_tick(ctx.state.config.sound_enabled); ft.reset(); return; }
        if (r_log.contains(in.last_tx, in.last_ty)) { audio::play_tick(ctx.state.config.sound_enabled); ft.running = false; commit_focus_session(ctx); ft.reset(); return; }
        if (r_cls.contains(in.last_tx, in.last_ty)) { ft.running = false; ctx.modal = UiModal::None; return; }
    }
}

void update_block_picker_modal(UiContext& ctx) {
    const InputState& in = ctx.input;
    if (in.down & KEY_B) { ctx.modal = UiModal::None; return; }
    if (in.repeat & KEY_DDOWN) ctx.modal_cursor = (ctx.modal_cursor + 1) % 7;
    if (in.repeat & KEY_DUP)   ctx.modal_cursor = (ctx.modal_cursor + 6) % 7;

    int picked = (in.down & KEY_A) ? ctx.modal_cursor : -1;
    if (in.touch_up) {
        for (int i = 0; i < 7; ++i) {
            Rect rr{16, 30 + i * 28, 288, 24};
            if (rr.contains(in.last_tx, in.last_ty)) { picked = i; break; }
        }
    }
    if (picked >= 0) {
        audio::play_tick(ctx.state.config.sound_enabled);
        ctx.modal = UiModal::None;
        BlockKind bk = static_cast<BlockKind>(picked);
        std::string txt;
        if (bk != BlockKind::Divider) {
            if (!input::swkbd_prompt(block_kind_name_tr(bk), "", txt, 240) || txt.empty()) return;
        }
        const NoteDocument* doc = ctx.state.find_note(ctx.state.active_note.slug, ctx.state.active_note.scope);
        int after = (doc && !doc->blocks.empty()) ? ctx.state.block_cursor : -1;
        uint32_t bid = ctx.state.insert_note_block_after(ctx.state.active_note.slug, ctx.state.active_note.scope, after, bk, txt);
        if (bid != 0) {
            ctx.state.block_cursor = (after >= 0) ? (after + 1) : 0;
            save_if_dirty(ctx);
        }
    }
}

void update_block_actions_modal(UiContext& ctx) {
    const InputState& in = ctx.input;
    if (in.down & KEY_B) { ctx.modal = UiModal::None; return; }
    if (in.repeat & KEY_DDOWN) ctx.modal_cursor = (ctx.modal_cursor + 1) % 6;
    if (in.repeat & KEY_DUP)   ctx.modal_cursor = (ctx.modal_cursor + 5) % 6;

    int picked = (in.down & KEY_A) ? ctx.modal_cursor : -1;
    if (in.touch_up) {
        for (int i = 0; i < 6; ++i) {
            Rect rr{16, 34 + i * 32, 288, 28};
            if (rr.contains(in.last_tx, in.last_ty)) { picked = i; break; }
        }
    }
    if (picked < 0) return;

    audio::play_tick(ctx.state.config.sound_enabled);
    ctx.modal = UiModal::None;
    const NoteRef& ref = ctx.state.active_note;
    const NoteDocument* doc = ctx.state.find_note(ref.slug, ref.scope);
    if (!doc) return;
    const NoteBlock* blk = nullptr;
    for (const auto& b : doc->blocks) if (b.id == ctx.action_block_id) { blk = &b; break; }
    if (!blk) return;

    if (picked == 0 && blk->kind != BlockKind::Divider) {
        std::string edited;
        if (input::swkbd_prompt("Bloğu düzenle", blk->text, edited, 240)) {
            ctx.state.edit_note_block(ref.slug, ref.scope, blk->id, edited);
            save_if_dirty(ctx);
        }
    } else if (picked == 1) {
        BlockKind next_k = static_cast<BlockKind>((static_cast<int>(blk->kind) + 1) % 7);
        ctx.state.set_note_block_kind(ref.slug, ref.scope, blk->id, next_k);
        save_if_dirty(ctx);
    } else if (picked == 2) {
        if (ctx.state.move_note_block(ref.slug, ref.scope, blk->id, -1) && ctx.state.block_cursor > 0) { --ctx.state.block_cursor; save_if_dirty(ctx); }
    } else if (picked == 3) {
        if (ctx.state.move_note_block(ref.slug, ref.scope, blk->id, 1)) { ++ctx.state.block_cursor; save_if_dirty(ctx); }
    } else if (picked == 4) {
        ctx.state.delete_note_block(ref.slug, ref.scope, blk->id);
        save_if_dirty(ctx);
        ctx.state.show_toast("Blok silindi.");
    }
}

void update_note_meta_modal(UiContext& ctx) {
    const InputState& in = ctx.input;
    NoteMetaDraft& d = ctx.note_meta;
    if (in.down & KEY_B) { ctx.modal = UiModal::None; return; }

    constexpr int kRows = 4;
    if (in.repeat & KEY_DDOWN) ctx.modal_cursor = (ctx.modal_cursor + 1) % (kRows + 1);
    if (in.repeat & KEY_DUP)   ctx.modal_cursor = (ctx.modal_cursor + kRows) % (kRows + 1);

    bool press_a = (in.down & KEY_A) != 0;
    int dir = (in.down & KEY_DRIGHT) ? 1 : ((in.down & KEY_DLEFT) ? -1 : 0);

    if (in.touch_up) {
        bool can_del = (!d.is_new && d.ref.scope != NoteScope::Inbox);
        Rect r_save{12, 198, can_del ? 196 : 200, 30};
        Rect r_del{216, 198, 92, 30};
        if (r_save.contains(in.last_tx, in.last_ty)) { ctx.modal_cursor = kRows; press_a = true; }
        else if (r_del.contains(in.last_tx, in.last_ty)) {
            audio::play_tick(ctx.state.config.sound_enabled);
            if (!can_del) { ctx.modal = UiModal::None; return; }
            if (!d.delete_armed) { d.delete_armed = true; ctx.state.show_toast("Silmek için tekrar bas."); }
            else { ctx.state.delete_note(d.ref.slug, d.ref.scope); ctx.state.notes_editing = false; save_if_dirty(ctx); ctx.modal = UiModal::None; }
            return;
        } else {
            for (int i = 0; i < kRows; ++i) {
                Rect rr{12, 34 + i * 36, 296, 30};
                if (rr.contains(in.last_tx, in.last_ty)) { ctx.modal_cursor = i; press_a = true; break; }
            }
        }
    }

    if (press_a || dir != 0) {
        audio::play_tick(ctx.state.config.sound_enabled);
        if (ctx.modal_cursor == 0 && press_a) {
            std::string t_in;
            if (input::swkbd_prompt("Not başlığı", d.title, t_in, 64)) d.title = t_in;
        } else if (ctx.modal_cursor == 1) {
            if (press_a) {
                std::string f_in;
                if (input::swkbd_prompt("Klasör (örn. Ders, Kitap, Proje)", d.folder, f_in, 24)) d.folder = f_in;
            } else {
                static constexpr const char* kF[5] = {"", "Ders", "Klinik", "Kitap", "Fikir"};
                int cur = 0;
                for (int k = 0; k < 5; ++k) if (d.folder == kF[k]) cur = k;
                d.folder = kF[(cur + dir + 5) % 5];
            }
        } else if (ctx.modal_cursor == 2 && press_a) {
            std::string tg_in;
            if (input::swkbd_prompt("Etiketler (virgülle)", d.tags_csv, tg_in, 80)) d.tags_csv = tg_in;
        } else if (ctx.modal_cursor == 3) {
            d.pinned = !d.pinned;
        } else if (ctx.modal_cursor == kRows && press_a) {
            if (d.title.empty()) {
                std::string t_in;
                if (input::swkbd_prompt("Not başlığı", "", t_in, 64)) d.title = t_in;
            }
            if (d.title.empty()) { ctx.state.show_toast("Başlık gerekli."); return; }
            auto tags = markdown::parse_tags_csv(d.tags_csv);
            if (d.is_new) {
                std::string slug = ctx.state.create_standalone_note(d.title, d.folder, tags);
                if (!slug.empty()) {
                    if (d.pinned) ctx.state.toggle_note_pin(slug, NoteScope::Standalone);
                    ctx.state.active_tab = MainTab::Notes;
                    ctx.state.notes_filter = NotesFilterMode::All;
                    open_note_in_editor(ctx, NoteRef{slug, NoteScope::Standalone});
                    save_if_dirty(ctx);
                    ctx.state.show_toast("Not oluşturuldu.");
                }
            } else {
                ctx.state.update_note_meta(d.ref.slug, d.ref.scope, d.title, d.folder, tags, d.pinned);
                save_if_dirty(ctx);
                ctx.state.show_toast("Not güncellendi.");
            }
            ctx.modal = UiModal::None;
        }
    }
}

void update_agenda_editor_modal(UiContext& ctx) {
    const InputState& in = ctx.input;
    AgendaDraft& d = ctx.agenda_draft;
    if (in.down & KEY_B) { ctx.modal = UiModal::None; return; }

    constexpr int kRows = 7;
    if (in.repeat & KEY_DDOWN) ctx.modal_cursor = (ctx.modal_cursor + 1) % (kRows + 1);
    if (in.repeat & KEY_DUP)   ctx.modal_cursor = (ctx.modal_cursor + kRows) % (kRows + 1);

    int dir = (in.down & KEY_DRIGHT) ? 1 : ((in.down & KEY_DLEFT) ? -1 : 0);
    bool press_a = (in.down & KEY_A) != 0;

    if (in.touch_up) {
        Rect r_save{12, 206, d.edit_id ? 116 : 200, 28};
        Rect r_defer{134, 206, 86, 28};
        Rect r_cancel{d.edit_id ? 226 : 220, 206, d.edit_id ? 82 : 88, 28};
        if (r_save.contains(in.last_tx, in.last_ty)) { ctx.modal_cursor = kRows; press_a = true; }
        else if (d.edit_id != 0 && r_defer.contains(in.last_tx, in.last_ty)) {
            audio::play_tick(ctx.state.config.sound_enabled);
            ctx.state.defer_agenda_to_tomorrow(d.edit_id);
            save_if_dirty(ctx);
            ctx.modal = UiModal::None;
            return;
        } else if (r_cancel.contains(in.last_tx, in.last_ty)) {
            audio::play_tick(ctx.state.config.sound_enabled);
            if (d.edit_id != 0) { ctx.state.cancel_agenda_item(d.edit_id); save_if_dirty(ctx); }
            ctx.modal = UiModal::None;
            return;
        } else {
            for (int i = 0; i < kRows; ++i) {
                Rect rr{12, 28 + i * 25, 296, 22};
                if (rr.contains(in.last_tx, in.last_ty)) { ctx.modal_cursor = i; press_a = true; break; }
            }
        }
    }

    if (press_a || dir != 0) {
        audio::play_tick(ctx.state.config.sound_enabled);
        if (ctx.modal_cursor == 0 && press_a) {
            std::string t_in;
            if (input::swkbd_prompt("Görev veya etkinlik başlığı", d.title, t_in, 80)) d.title = t_in;
        } else if (ctx.modal_cursor == 1) {
            d.date = calendar::add_days(d.date, (dir != 0) ? dir : 1);
        } else if (ctx.modal_cursor == 2) {
            if (press_a) {
                if (!d.has_time) { d.has_time = true; d.start_time = TimeOfDay{9, 0}; }
                else {
                    std::string tin;
                    if (input::swkbd_prompt("Saat (SS:DD, boş = saatsiz)", calendar::format_time(d.start_time), tin, 8)) {
                        if (tin.empty()) d.has_time = false;
                        else {
                            TimeOfDay parsed{};
                            if (calendar::parse_time_hhmm(tin, parsed)) { d.start_time = parsed; d.has_time = true; }
                            else ctx.state.show_toast("Geçersiz saat (SS:DD).");
                        }
                    }
                }
            } else {
                if (!d.has_time) { d.has_time = true; d.start_time = TimeOfDay{9, 0}; }
                else {
                    int m = static_cast<int>(d.start_time.to_minutes()) + dir * 30;
                    if (m < 0 || m >= 1440) d.has_time = false;
                    else d.start_time = TimeOfDay{static_cast<uint8_t>(m / 60), static_cast<uint8_t>(m % 60)};
                }
            }
        } else if (ctx.modal_cursor == 3) {
            static constexpr uint16_t kDurs[6] = {0, 30, 45, 60, 90, 120};
            int cur = 3;
            for (int k = 0; k < 6; ++k) if (kDurs[k] == d.duration_min) cur = k;
            d.duration_min = kDurs[(cur + ((dir != 0) ? dir : 1) + 6) % 6];
            if (d.duration_min > 0 && !d.has_time) d.has_time = true;
        } else if (ctx.modal_cursor == 4) {
            d.priority = (d.priority == Priority::High) ? Priority::Normal : Priority::High;
        } else if (ctx.modal_cursor == 5) {
            int r = (static_cast<int>(d.recurrence) + ((dir != 0) ? dir : 1) + 4) % 4;
            d.recurrence = static_cast<Recurrence>(r);
        } else if (ctx.modal_cursor == 6) {
            if (press_a) {
                std::string cat;
                if (input::swkbd_prompt("Kategori (örn. Klinik, Sınav, Kişisel)", d.category, cat, 20)) d.category = cat;
            } else {
                static constexpr const char* kPresets[5] = {"", "Klinik", "Sınav", "Kişisel", "Proje"};
                int cur = 0;
                for (int k = 0; k < 5; ++k) if (d.category == kPresets[k]) cur = k;
                d.category = kPresets[(cur + dir + 5) % 5];
            }
        } else if (ctx.modal_cursor == kRows && press_a) {
            if (d.title.empty()) {
                std::string t_in;
                if (input::swkbd_prompt("Görev başlığı", "", t_in, 80)) d.title = t_in;
            }
            if (d.title.empty()) { ctx.state.show_toast("Başlık gerekli."); return; }
            std::optional<TimeOfDay> st = d.has_time ? std::optional<TimeOfDay>(d.start_time) : std::nullopt;
            if (d.edit_id != 0) {
                ctx.state.edit_agenda_item(d.edit_id, d.title, d.date, st, d.duration_min, d.priority, d.recurrence, d.category);
                ctx.state.show_toast("Görev güncellendi.");
            } else {
                ctx.state.add_agenda_item(d.title, d.date, st, d.duration_min, d.priority, d.recurrence, d.category);
                ctx.state.show_toast("Ajandaya eklendi.");
            }
            ctx.state.selected_date = d.date;
            save_if_dirty(ctx);
            ctx.modal = UiModal::None;
        }
    }
}

void update_rollover_modal(UiContext& ctx) {
    const InputState& in = ctx.input;
    auto overdue = ctx.state.overdue_agenda_items();
    if (overdue.empty() || (in.down & KEY_B)) { ctx.modal = UiModal::None; return; }

    int cnt = static_cast<int>(overdue.size());
    if (ctx.modal_cursor >= cnt) ctx.modal_cursor = cnt - 1;
    if ((in.repeat & KEY_DDOWN) && ctx.modal_cursor + 1 < cnt) ++ctx.modal_cursor;
    if ((in.repeat & KEY_DUP)   && ctx.modal_cursor > 0) --ctx.modal_cursor;
    if (ctx.modal_cursor < ctx.rollover_scroll) ctx.rollover_scroll = ctx.modal_cursor;
    if (ctx.modal_cursor >= ctx.rollover_scroll + kRollVis) ctx.rollover_scroll = ctx.modal_cursor - (kRollVis - 1);

    uint32_t cur_id = overdue[static_cast<size_t>(ctx.modal_cursor)];
    if (in.down & KEY_A) {
        audio::play_tick(ctx.state.config.sound_enabled);
        ctx.state.reschedule_agenda_item(cur_id, ctx.state.today);
        ctx.state.show_toast("Bugüne alındı.");
        save_if_dirty(ctx);
    } else if (in.down & KEY_Y) {
        audio::play_tick(ctx.state.config.sound_enabled);
        ctx.state.defer_agenda_to_tomorrow(cur_id);
        save_if_dirty(ctx);
    } else if (in.down & KEY_X) {
        audio::play_tick(ctx.state.config.sound_enabled);
        ctx.state.cancel_agenda_item(cur_id);
        save_if_dirty(ctx);
    } else if (in.touch_up) {
        Rect r_back{8, 4, 52, 22};
        Rect r_all{176, 4, 136, 22};
        if (r_back.contains(in.last_tx, in.last_ty)) { ctx.modal = UiModal::None; return; }
        if (r_all.contains(in.last_tx, in.last_ty)) {
            audio::play_tick(ctx.state.config.sound_enabled);
            ctx.state.rollover_overdue_to_today();
            save_if_dirty(ctx);
            ctx.modal = UiModal::None;
            return;
        }
        for (int vis = 0; vis < kRollVis; ++vis) {
            int idx = ctx.rollover_scroll + vis;
            if (idx >= cnt) break;
            Rect rr{10, 34 + vis * 42, 300, 36};
            if (rr.contains(in.last_tx, in.last_ty)) {
                ctx.modal_cursor = idx;
                uint32_t id = overdue[static_cast<size_t>(idx)];
                audio::play_tick(ctx.state.config.sound_enabled);
                if (in.last_tx >= 254) ctx.state.cancel_agenda_item(id);
                else if (in.last_tx >= 200) ctx.state.defer_agenda_to_tomorrow(id);
                else { ctx.state.reschedule_agenda_item(id, ctx.state.today); ctx.state.show_toast("Bugüne alındı."); }
                save_if_dirty(ctx);
                break;
            }
        }
    }
    if (ctx.state.overdue_agenda_items().empty()) ctx.modal = UiModal::None;
}


void open_global_search(UiContext& ctx, bool prompt_immediately) {
    ctx.modal        = UiModal::GlobalSearch;
    ctx.modal_cursor = 0;
    ctx.modal_scroll = 0;
    if (prompt_immediately) {
        std::string q;
        if (input::swkbd_prompt("Alışkanlık, görev veya not ara...", ctx.search_query, q, 64)) {
            ctx.search_query = q;
        }
    }
    ctx.search_hits = search::query_all(ctx.state, ctx.search_query, 40);
}

void open_backup_restore_modal(UiContext& ctx) {
    ctx.backups       = storage::list_backups(ctx.storage_root);
    ctx.modal         = UiModal::BackupRestore;
    ctx.modal_cursor  = 0;
    ctx.modal_scroll  = 0;
    ctx.restore_armed = false;
}

void jump_to_search_hit(UiContext& ctx, const SearchHit& hit) {
    ctx.modal = UiModal::None;
    ctx.state.top_scroll_y = 0.0f;
    if (hit.kind == SearchHitKind::Habit) {
        ctx.state.active_tab = MainTab::Analysis;
        auto hids = active_habit_ids(ctx.state);
        for (size_t i = 0; i < hids.size(); ++i) {
            if (hids[i] == hit.id) { ctx.state.analysis_cursor = static_cast<int>(i); break; }
        }
    } else if (hit.kind == SearchHitKind::Agenda) {
        ctx.state.active_tab    = MainTab::Agenda;
        ctx.state.selected_date = hit.date;
        auto aids = ctx.state.agenda_for_date(hit.date);
        for (size_t i = 0; i < aids.size(); ++i) {
            if (aids[i] == hit.id) { ctx.state.agenda_cursor = static_cast<int>(i); break; }
        }
    } else if (hit.kind == SearchHitKind::Note) {
        ctx.state.active_tab = MainTab::Notes;
        if (hit.note_ref.scope == NoteScope::Daily) ctx.state.notes_filter = NotesFilterMode::Daily;
        else if (hit.note_ref.scope == NoteScope::Inbox) ctx.state.notes_filter = NotesFilterMode::Inbox;
        else ctx.state.notes_filter = NotesFilterMode::All;
        open_note_in_editor(ctx, hit.note_ref);
    }
    rebuild_today_rows(ctx);
}

void update_global_search_modal(UiContext& ctx) {
    const InputState& in = ctx.input;
    if (in.down & KEY_B) { ctx.modal = UiModal::None; return; }
    if (in.down & KEY_X) {
        audio::play_tick(ctx.state.config.sound_enabled);
        std::string q;
        if (input::swkbd_prompt("Alışkanlık, görev veya not ara...", ctx.search_query, q, 64)) {
            ctx.search_query = q;
            ctx.search_hits  = search::query_all(ctx.state, ctx.search_query, 40);
            ctx.modal_cursor = 0;
            ctx.modal_scroll = 0;
        }
        return;
    }

    int cnt = static_cast<int>(ctx.search_hits.size());
    if (ctx.modal_cursor >= cnt) ctx.modal_cursor = std::max(0, cnt - 1);
    if ((in.repeat & KEY_DDOWN) && ctx.modal_cursor + 1 < cnt) { ++ctx.modal_cursor; audio::play_tick(ctx.state.config.sound_enabled); }
    if ((in.repeat & KEY_DUP)   && ctx.modal_cursor > 0)       { --ctx.modal_cursor; audio::play_tick(ctx.state.config.sound_enabled); }
    if (ctx.modal_cursor < ctx.modal_scroll) ctx.modal_scroll = ctx.modal_cursor;
    if (ctx.modal_cursor >= ctx.modal_scroll + kRollVis) ctx.modal_scroll = ctx.modal_cursor - (kRollVis - 1);
    if (ctx.modal_scroll < 0) ctx.modal_scroll = 0;

    if ((in.down & KEY_A) && cnt > 0) {
        audio::play_confirm(ctx.state.config.sound_enabled);
        jump_to_search_hit(ctx, ctx.search_hits[static_cast<size_t>(ctx.modal_cursor)]);
        return;
    }

    if (in.touch_up) {
        Rect r_back{8, 4, 52, 22};
        Rect r_box{64, 4, 248, 22};
        if (r_back.contains(in.last_tx, in.last_ty)) { ctx.modal = UiModal::None; return; }
        if (r_box.contains(in.last_tx, in.last_ty)) {
            audio::play_tick(ctx.state.config.sound_enabled);
            std::string q;
            if (input::swkbd_prompt("Alışkanlık, görev veya not ara...", ctx.search_query, q, 64)) {
                ctx.search_query = q;
                ctx.search_hits  = search::query_all(ctx.state, ctx.search_query, 40);
                ctx.modal_cursor = 0;
                ctx.modal_scroll = 0;
            }
            return;
        }
        for (int vis = 0; vis < kRollVis; ++vis) {
            int idx = ctx.modal_scroll + vis;
            if (idx >= cnt) break;
            Rect rr{10, 34 + vis * 42, 300, 36};
            if (rr.contains(in.last_tx, in.last_ty)) {
                if (ctx.modal_cursor == idx) {
                    audio::play_confirm(ctx.state.config.sound_enabled);
                    jump_to_search_hit(ctx, ctx.search_hits[static_cast<size_t>(idx)]);
                } else {
                    ctx.modal_cursor = idx;
                    audio::play_tick(ctx.state.config.sound_enabled);
                }
                break;
            }
        }
    }
}

void update_backup_restore_modal(UiContext& ctx) {
    const InputState& in = ctx.input;
    if (in.down & KEY_B) { ctx.modal = UiModal::Settings; ctx.modal_cursor = 0; ctx.modal_scroll = 0; return; }

    int cnt = static_cast<int>(ctx.backups.size());
    if (ctx.modal_cursor >= cnt) ctx.modal_cursor = std::max(0, cnt - 1);
    if ((in.repeat & KEY_DDOWN) && ctx.modal_cursor + 1 < cnt) { ++ctx.modal_cursor; ctx.restore_armed = false; audio::play_tick(ctx.state.config.sound_enabled); }
    if ((in.repeat & KEY_DUP)   && ctx.modal_cursor > 0)       { --ctx.modal_cursor; ctx.restore_armed = false; audio::play_tick(ctx.state.config.sound_enabled); }
    if (ctx.modal_cursor < ctx.modal_scroll) ctx.modal_scroll = ctx.modal_cursor;
    if (ctx.modal_cursor >= ctx.modal_scroll + kRollVis) ctx.modal_scroll = ctx.modal_cursor - (kRollVis - 1);
    if (ctx.modal_scroll < 0) ctx.modal_scroll = 0;

    bool do_restore = (in.down & KEY_A) != 0 && cnt > 0;
    if (in.touch_up) {
        Rect r_back{8, 4, 52, 22};
        if (r_back.contains(in.last_tx, in.last_ty)) { ctx.modal = UiModal::Settings; ctx.modal_cursor = 0; ctx.modal_scroll = 0; return; }
        for (int vis = 0; vis < kRollVis; ++vis) {
            int idx = ctx.modal_scroll + vis;
            if (idx >= cnt) break;
            Rect rr{10, 34 + vis * 42, 300, 36};
            if (rr.contains(in.last_tx, in.last_ty)) {
                if (ctx.modal_cursor != idx) { ctx.modal_cursor = idx; ctx.restore_armed = false; audio::play_tick(ctx.state.config.sound_enabled); }
                else do_restore = true;
                break;
            }
        }
    }

    if (do_restore && cnt > 0) {
        if (!ctx.restore_armed) {
            ctx.restore_armed = true;
            audio::play_tick(ctx.state.config.sound_enabled);
            ctx.state.show_toast("Geri yüklemek için tekrar bas.");
        } else {
            const auto& be = ctx.backups[static_cast<size_t>(ctx.modal_cursor)];
            if (storage::restore_backup(ctx.state, ctx.storage_root, be.filename)) {
                audio::play_confirm(ctx.state.config.sound_enabled);
                ctx.state.show_toast("Yedek geri yüklendi.");
                ctx.modal = UiModal::None;
                rebuild_today_rows(ctx);
            } else {
                ctx.state.show_toast("Yedek okunamadı.");
            }
            ctx.restore_armed = false;
        }
    }
}

void render_global_search_modal(const UiContext& ctx, const ThemeTokens& t) {
    ui::fill_rect(0, 0, theme::kBottomWidth, theme::kBottomHeight, t.bg);
    ui::fill_rect(0, 0, theme::kBottomWidth, 30, t.surface);
    ui::hline(0, 29, theme::kBottomWidth, t.border);

    ui::outline_rect(8, 4, 52, 22, t.border, t.bg);
    font::draw_line("← Geri", 34.0f, 8.0f, 0.58f, true, t.text_primary, font::Align::Center, 46.0f);

    ui::outline_rect(64, 4, 248, 22, t.accent, t.bg);
    const char* qtxt = ctx.search_query.empty() ? "Ara (X veya dokun)..." : ctx.search_query.c_str();
    font::draw_line(qtxt, 72.0f, 8.0f, 0.60f, !ctx.search_query.empty(),
                    ctx.search_query.empty() ? t.text_muted : t.text_primary, font::Align::Left, 232.0f);

    int cnt = static_cast<int>(ctx.search_hits.size());
    if (cnt == 0) {
        font::draw_line(ctx.search_query.empty() ? "Aramak için yukarıdaki kutuya dokun veya X'e bas." : "Sonuç bulunamadı.",
                        160.0f, 114.0f, 0.62f, false, t.text_muted, font::Align::Center, 290.0f);
        font::draw_line("X: Ara   B: Kapat", 160.0f, 222.0f, 0.52f, false, t.text_muted, font::Align::Center, 300.0f);
        return;
    }

    for (int vis = 0; vis < kRollVis; ++vis) {
        int idx = ctx.modal_scroll + vis;
        if (idx >= cnt) break;
        const SearchHit& h = ctx.search_hits[static_cast<size_t>(idx)];
        int y = 34 + vis * 42;
        bool sel = (idx == ctx.modal_cursor);
        ui::outline_rect(10, y, 300, 36, sel ? t.accent : t.border, sel ? t.surface_alt : t.surface);

        const char* tag = (h.kind == SearchHitKind::Habit) ? "A" : ((h.kind == SearchHitKind::Agenda) ? "T" : "N");
        ui::outline_rect(16, y + 9, 18, 18, t.accent, t.accent_subtle);
        font::draw_line(tag, 25.0f, static_cast<float>(y + 12), 0.56f, true, t.accent, font::Align::Center, 16.0f);

        font::draw_line(h.title.c_str(), 40.0f, static_cast<float>(y + 4), 0.66f, sel, t.text_primary, font::Align::Left, 260.0f);
        font::draw_line(h.subtitle.c_str(), 40.0f, static_cast<float>(y + 20), 0.52f, false, t.text_muted, font::Align::Left, 260.0f);
    }

    font::draw_line("A: Kayda git   X: Yeni arama   B: Kapat", 160.0f, 222.0f, 0.50f, false, t.text_muted, font::Align::Center, 308.0f);
}

void render_backup_restore_modal(const UiContext& ctx, const ThemeTokens& t) {
    ui::fill_rect(0, 0, theme::kBottomWidth, theme::kBottomHeight, t.bg);
    ui::fill_rect(0, 0, theme::kBottomWidth, 30, t.surface);
    ui::hline(0, 29, theme::kBottomWidth, t.border);

    ui::outline_rect(8, 4, 52, 22, t.border, t.bg);
    font::draw_line("← Geri", 34.0f, 8.0f, 0.58f, true, t.text_primary, font::Align::Center, 46.0f);
    font::draw_line("Yedekten Geri Yükle", 184.0f, 8.0f, 0.68f, true, t.text_primary, font::Align::Center, 220.0f);

    int cnt = static_cast<int>(ctx.backups.size());
    if (cnt == 0) {
        font::draw_line("Henüz yedek dosyası yok.", 160.0f, 114.0f, 0.66f, false, t.text_muted, font::Align::Center, 280.0f);
        return;
    }

    for (int vis = 0; vis < kRollVis; ++vis) {
        int idx = ctx.modal_scroll + vis;
        if (idx >= cnt) break;
        const auto& b = ctx.backups[static_cast<size_t>(idx)];
        int y = 34 + vis * 42;
        bool sel = (idx == ctx.modal_cursor);
        ui::outline_rect(10, y, 300, 36, sel ? t.accent : t.border, sel ? t.surface_alt : t.surface);
        font::draw_line(b.label.c_str(), 18.0f, static_cast<float>(y + 5), 0.68f, sel, t.text_primary, font::Align::Left, 180.0f);
        char sz[32];
        std::snprintf(sz, sizeof(sz), "%u bayt", static_cast<unsigned>(b.size_bytes));
        font::draw_line(sz, 18.0f, static_cast<float>(y + 21), 0.52f, false, t.text_muted, font::Align::Left, 150.0f);
        font::draw_line((sel && ctx.restore_armed) ? "Onayla!" : "Yükle",
                        300.0f, static_cast<float>(y + 10), 0.60f, true,
                        (sel && ctx.restore_armed) ? t.danger : t.accent, font::Align::Right, 76.0f);
    }

    font::draw_line("A / Çift dokun: Geri yükle (önce mevcut durum yedeklenir)",
                    160.0f, 222.0f, 0.48f, false, t.text_muted, font::Align::Center, 308.0f);
}

void update_settings_modal(UiContext& ctx) {
    constexpr int kSetCount = 9;
    constexpr int kSetVis   = 6;
    const InputState& in = ctx.input;
    if (in.down & (KEY_B | KEY_START)) { save_if_dirty(ctx); ctx.modal = UiModal::None; return; }
    if ((in.repeat & KEY_DDOWN) && ctx.modal_cursor + 1 < kSetCount) { ++ctx.modal_cursor; audio::play_tick(ctx.state.config.sound_enabled); }
    if ((in.repeat & KEY_DUP)   && ctx.modal_cursor > 0)             { --ctx.modal_cursor; audio::play_tick(ctx.state.config.sound_enabled); }
    if (ctx.modal_cursor < ctx.modal_scroll) ctx.modal_scroll = ctx.modal_cursor;
    if (ctx.modal_cursor >= ctx.modal_scroll + kSetVis) ctx.modal_scroll = ctx.modal_cursor - (kSetVis - 1);
    if (ctx.modal_scroll < 0) ctx.modal_scroll = 0;

    int dir = (in.down & (KEY_A | KEY_DRIGHT)) ? 1 : ((in.down & KEY_DLEFT) ? -1 : 0);
    if (in.touch_up) {
        Rect r_back{8, 4, 52, 22};
        if (r_back.contains(in.last_tx, in.last_ty)) { save_if_dirty(ctx); ctx.modal = UiModal::None; return; }
        for (int vis = 0; vis < kSetVis; ++vis) {
            int idx = ctx.modal_scroll + vis;
            if (idx >= kSetCount) break;
            Rect rr{16, 32 + vis * 31, 288, 27};
            if (rr.contains(in.last_tx, in.last_ty)) { ctx.modal_cursor = idx; dir = 1; break; }
        }
    }
    if (dir != 0) {
        audio::play_tick(ctx.state.config.sound_enabled);
        AppConfig& cfg = ctx.state.config;
        if (ctx.modal_cursor == 0) {
            int tm = (static_cast<int>(cfg.theme) + (dir > 0 ? 1 : (kThemeModeCount - 1))) % kThemeModeCount;
            cfg.theme = static_cast<ThemeMode>(tm);
            ctx.state.config_dirty = true;
        } else if (ctx.modal_cursor == 1) {
            cfg.primary_accent = static_cast<uint8_t>((cfg.primary_accent + (dir > 0 ? 1 : 7)) % kAccentCount);
            ctx.state.config_dirty = true;
        } else if (ctx.modal_cursor == 2) {
            int h = static_cast<int>(cfg.day_cutoff_hour) + dir;
            if (h < 0) h = 6;
            if (h > 6) h = 0;
            cfg.day_cutoff_hour = static_cast<uint8_t>(h);
            ctx.state.config_dirty = true;
        } else if (ctx.modal_cursor == 3) {
            cfg.sound_enabled = !cfg.sound_enabled;
            ctx.state.config_dirty = true;
        } else if (ctx.modal_cursor == 4) {
            cfg.depth_3d = !cfg.depth_3d;
            ctx.state.config_dirty = true;
        } else if (ctx.modal_cursor == 5) {
            if (storage::create_manual_backup(ctx.state, ctx.storage_root)) {
                audio::play_confirm(ctx.state.config.sound_enabled);
                ctx.state.show_toast("Yedek alındı.");
            }
        } else if (ctx.modal_cursor == 6) {
            open_backup_restore_modal(ctx);
            return;
        } else if (ctx.modal_cursor == 7) {
            ExportReport rep = storage::export_all(ctx.state, ctx.storage_root);
            if (rep.ok) {
                audio::play_confirm(ctx.state.config.sound_enabled);
                ctx.state.show_toast("CSV & Markdown dışa aktarıldı.");
            } else {
                ctx.state.show_toast("Dışa aktarım başarısız.");
            }
        } else if (ctx.modal_cursor == 8) {
            save_if_dirty(ctx, true);
            ctx.should_exit = true;
        }
        save_if_dirty(ctx);
    }
}

// ---- Renderers ----
void render_header(const UiContext& ctx, const ThemeTokens& t) {
    ui::fill_rect(0, 0, theme::kBottomWidth, theme::kHeaderHeight, t.surface);
    ui::hline(0, theme::kHeaderHeight - 1, theme::kBottomWidth, t.border);

    ui::outline_rect(4, 3, 28, 22, t.border, t.bg);
    font::draw_line("←", 18.0f, 6.0f, 0.72f, true, t.text_primary, font::Align::Center, 24.0f);

    char label[48];
    Date d = ctx.state.selected_date;
    if (d == ctx.state.today) {
        std::snprintf(label, sizeof(label), "Bugün · %u %s", static_cast<unsigned>(d.day), month_short_tr(d.month));
    } else {
        std::snprintf(label, sizeof(label), "%u %s %s", static_cast<unsigned>(d.day), month_short_tr(d.month), weekday_short_tr(calendar::weekday_mon0(d)));
    }
    font::draw_line(label, 128.0f, 6.0f, 0.70f, true, t.text_primary, font::Align::Center, 174.0f);

    ui::outline_rect(220, 3, 26, 22, t.border, t.bg);
    font::draw_line("→", 233.0f, 6.0f, 0.70f, true, t.text_primary, font::Align::Center, 22.0f);

    ui::outline_rect(250, 3, 32, 22, t.border, t.bg);
    font::draw_line("Ara", 266.0f, 7.0f, 0.56f, true, t.text_secondary, font::Align::Center, 28.0f);

    ui::outline_rect(286, 3, 30, 22, t.accent, t.accent);
    Color plus_ink = theme::ink_on_accent(t.mode);
    font::draw_line("+", 301.0f, 5.0f, 0.82f, true, plus_ink, font::Align::Center, 24.0f);
}

void render_tab_bar(const UiContext& ctx, const ThemeTokens& t) {
    const int y = theme::kBottomHeight - theme::kTabBarHeight;
    ui::fill_rect(0, y, theme::kBottomWidth, theme::kTabBarHeight, t.surface);
    ui::hline(0, y, theme::kBottomWidth, t.border);

    static constexpr const char* kTabs[4] = {"Bugün", "Ajanda", "Notlar", "Analiz"};
    const int tw = theme::kBottomWidth / 4;
    for (int i = 0; i < 4; ++i) {
        bool act = (static_cast<int>(ctx.state.active_tab) == i);
        int x = i * tw;
        if (act) ui::fill_rect(x + 12, y, tw - 24, 2, t.accent);
        font::draw_line(kTabs[i], static_cast<float>(x + tw / 2), static_cast<float>(y + 9),
                        0.68f, act, act ? t.accent : t.text_secondary, font::Align::Center, static_cast<float>(tw - 4));
    }
}

void render_today_tab(const UiContext& ctx, const ThemeTokens& t) {
    const AppState& st = ctx.state;
    if (ctx.today_rows.empty()) {
        font::draw_line("Kayıt yok. A veya + ile ekle.", 160.0f, 110.0f, 0.70f, false, t.text_muted, font::Align::Center, 290.0f);
        return;
    }

    for (int vis = 0; vis < kVisRows; ++vis) {
        int idx = st.today_scroll + vis;
        if (idx >= static_cast<int>(ctx.today_rows.size())) break;
        const TodayRow& row = ctx.today_rows[static_cast<size_t>(idx)];
        int y = kListY + vis * kRowStep;
        bool sel = (idx == st.today_cursor);

        ui::outline_rect(8, y, 304, kRowH, sel ? t.border_strong : t.border, sel ? t.surface_alt : t.surface);

        if (row.kind == TodayRowKind::Rollover) {
            ui::fill_rect(8, y + 1, 3, kRowH - 2, t.high_priority);
            DaySummary ds = analytics::compute_day_summary(st.habits, st.logs, st.agenda, st.selected_date, st.today);
            char txt[64];
            std::snprintf(txt, sizeof(txt), "Dünden Kalanlar (%u)", static_cast<unsigned>(ds.rollover_count));
            font::draw_line(txt, 20.0f, static_cast<float>(y + 10), 0.70f, true, t.text_primary, font::Align::Left, 190.0f);
            font::draw_line("Yönet →", 302.0f, static_cast<float>(y + 10), 0.62f, true, t.accent, font::Align::Right, 96.0f);
        } else if (row.kind == TodayRowKind::Habit) {
            const Habit* h = nullptr;
            for (const auto& it : st.habits) if (it.id == row.id) { h = &it; break; }
            if (!h) continue;
            const HabitLog* lg = analytics::find_log(st.logs, h->id, st.selected_date);
            bool done   = analytics::is_entry_completed(*h, lg);
            bool skip   = (lg && lg->status == HabitEntryStatus::Skipped);
            bool failed = (lg && lg->status == HabitEntryStatus::Failed);
            Color h_acc = theme::accent_color(st.config.theme, h->accent_index);

            ui::fill_rect(8, y + 1, 3, kRowH - 2, failed ? t.danger : h_acc);
            if (failed) {
                ui::outline_rect(18, y + 10, 16, 16, t.danger, t.surface);
                font::draw_line("✕", 26.0f, static_cast<float>(y + 11), 0.62f, true, t.danger, font::Align::Center, 14.0f);
            } else {
                ui::draw_checkbox(18, y + 10, 16, done, skip, h_acc, t);
            }
            font::draw_line(h->name.c_str(), 42.0f, static_cast<float>(y + (h->kind == HabitKind::Quant ? 5 : 10)),
                            0.72f, sel, done ? t.text_secondary : t.text_primary, font::Align::Left, 176.0f);

            if (h->kind == HabitKind::Quant) {
                int32_t cur = lg ? lg->value_x10 : 0;
                std::string prog = format_x10(cur) + "/" + format_x10(h->target_x10);
                if (!h->unit.empty()) prog += " " + h->unit;
                font::draw_line(prog.c_str(), 302.0f, static_cast<float>(y + 6), 0.62f, true, done ? h_acc : t.text_secondary, font::Align::Right, 90.0f);
                float ratio = (h->target_x10 > 0) ? (static_cast<float>(cur) / static_cast<float>(h->target_x10)) : 0.0f;
                ui::draw_progress_bar(42, y + 25, 260, 4, ratio, h_acc, t.heat_empty);
            } else if (h->kind == HabitKind::Avoidance) {
                const char* badge = failed ? "İhlal" : (skip ? "İzin" : (done ? "Korundu" : "Kaçınma"));
                Color bclr = failed ? t.danger : (skip ? t.skip_marker : (done ? h_acc : t.text_muted));
                font::draw_line(badge, 302.0f, static_cast<float>(y + 10), 0.58f, done || failed, bclr, font::Align::Right, 66.0f);
            } else {
                const char* badge = skip ? "İzin" : (done ? "Tamam" : "");
                if (badge[0]) font::draw_line(badge, 302.0f, static_cast<float>(y + 10), 0.62f, true, skip ? t.skip_marker : h_acc, font::Align::Right, 60.0f);
            }
        } else if (row.kind == TodayRowKind::Task) {
            const AgendaItem* a = st.find_agenda_item(row.id);
            if (!a) continue;
            bool done = (a->status == AgendaStatus::Completed);
            bool hi = (a->priority == Priority::High);
            if (hi && !done) ui::fill_rect(8, y + 1, 2, kRowH - 2, t.high_priority);
            ui::draw_task_circle(18, y + 10, 16, done, hi, t);
            font::draw_line(a->title.c_str(), 42.0f, static_cast<float>(y + 10), 0.70f, false,
                            done ? t.text_muted : t.text_primary, font::Align::Left, 172.0f);
            if (a->start_time.has_value()) {
                std::string ts = calendar::format_time_range(*a->start_time, a->duration_min);
                font::draw_line(ts.c_str(), 302.0f, static_cast<float>(y + 10), 0.58f, true, t.text_secondary, font::Align::Right, 84.0f);
            } else if (!a->category.empty()) {
                font::draw_line(a->category.c_str(), 302.0f, static_cast<float>(y + 10), 0.56f, false, t.text_muted, font::Align::Right, 64.0f);
            }
        } else if (row.kind == TodayRowKind::DailyNote) {
            ui::fill_rect(8, y + 1, 3, kRowH - 2, t.text_muted);
            std::string slug = calendar::format_iso(st.selected_date);
            const NoteDocument* dn = st.find_note(slug, NoteScope::Daily);
            font::draw_line("Günlük Not", 20.0f, static_cast<float>(y + 5), 0.60f, true, t.text_muted, font::Align::Left, 100.0f);
            if (dn && !dn->blocks.empty()) {
                font::draw_line(dn->blocks.back().text.c_str(), 20.0f, static_cast<float>(y + 18), 0.64f, false, t.text_secondary, font::Align::Left, 232.0f);
            } else {
                font::draw_line("Açmak için A · Hızlı not: Y", 20.0f, static_cast<float>(y + 18), 0.62f, false, t.text_muted, font::Align::Left, 232.0f);
            }
            font::draw_line("Aç →", 302.0f, static_cast<float>(y + 10), 0.62f, true, t.accent, font::Align::Right, 50.0f);
        }
    }

    font::draw_line("A: İşaretle   Y: Azalt/İzin   X: Hızlı Yakala   B: Geri Al",
                    160.0f, 191.0f, 0.52f, false, t.text_muted, font::Align::Center, 308.0f);
}

void render_agenda_tab(const UiContext& ctx, const ThemeTokens& t) {
    const AppState& st = ctx.state;
    auto overdue = st.overdue_agenda_items();
    auto ids     = st.agenda_for_date(st.selected_date);

    bool is_week = (st.agenda_view == AgendaCalendarView::Week);
    ui::outline_rect(8,  30, 50, 20, !is_week ? t.accent : t.border, !is_week ? t.accent_subtle : t.surface);
    ui::outline_rect(60, 30, 56, 20,  is_week ? t.accent : t.border,  is_week ? t.accent_subtle : t.surface);
    font::draw_line("Aylık",    33.0f, 34.0f, 0.54f, !is_week, !is_week ? t.accent : t.text_secondary, font::Align::Center, 46.0f);
    font::draw_line("Haftalık", 88.0f, 34.0f, 0.54f,  is_week,  is_week ? t.accent : t.text_secondary, font::Align::Center, 52.0f);

    if (!overdue.empty()) {
        ui::outline_rect(120, 30, 82, 20, t.high_priority, t.surface);
        char ov[24];
        std::snprintf(ov, sizeof(ov), "Dünden:%u", static_cast<unsigned>(overdue.size()));
        font::draw_line(ov, 161.0f, 34.0f, 0.54f, true, t.high_priority, font::Align::Center, 78.0f);
    } else {
        std::string badge = calendar::format_due_badge_tr(st.selected_date, st.today);
        font::draw_line(badge.c_str(), 161.0f, 34.0f, 0.56f, false, t.text_muted, font::Align::Center, 78.0f);
    }

    ui::outline_rect(206, 30, 48, 20, t.border, t.surface);
    font::draw_line("Odak", 230.0f, 34.0f, 0.54f, true, t.accent, font::Align::Center, 44.0f);

    ui::outline_rect(258, 30, 54, 20, t.border, t.surface);
    font::draw_line(ids.empty() ? "+ Ekle" : "Düzenle", 285.0f, 34.0f, 0.54f, true, t.text_primary, font::Align::Center, 50.0f);

    if (ids.empty()) {
        font::draw_line("Bu gün için kayıt yok. + veya X ile ekle.", 160.0f, 114.0f, 0.66f, false, t.text_muted, font::Align::Center, 290.0f);
        font::draw_line("←/→: Takvim günü   L/R: Gün   X: Hızlı görev   +: Detaylı",
                        160.0f, 191.0f, 0.50f, false, t.text_muted, font::Align::Center, 308.0f);
        return;
    }

    for (int vis = 0; vis < kSubVisRows; ++vis) {
        int idx = st.agenda_scroll + vis;
        if (idx >= static_cast<int>(ids.size())) break;
        const AgendaItem* a = st.find_agenda_item(ids[static_cast<size_t>(idx)]);
        if (!a) continue;

        int y = kSubListY + vis * kRowStep;
        bool sel  = (idx == st.agenda_cursor);
        bool done = (a->status == AgendaStatus::Completed);
        bool hi   = (a->priority == Priority::High && !done);

        ui::outline_rect(8, y, 304, kRowH, sel ? t.border_strong : t.border, sel ? t.surface_alt : t.surface);
        if (hi) ui::fill_rect(8, y + 1, 3, kRowH - 2, t.high_priority);
        ui::draw_task_circle(18, y + 10, 16, done, hi, t);

        bool has_meta = !a->category.empty() || a->recurrence != Recurrence::None || a->rollover_count > 0;
        font::draw_line(a->title.c_str(), 42.0f, static_cast<float>(y + (has_meta ? 5 : 10)), 0.70f, sel,
                        done ? t.text_muted : t.text_primary, font::Align::Left, 174.0f);

        if (has_meta) {
            std::string meta;
            if (!a->category.empty()) meta += "#" + a->category;
            if (a->recurrence != Recurrence::None) {
                if (!meta.empty()) meta += " · ";
                meta += recurrence_name_tr(a->recurrence);
            }
            if (a->rollover_count > 0) {
                if (!meta.empty()) meta += " · ";
                meta += "Devir ×" + std::to_string(a->rollover_count);
            }
            font::draw_line(meta.c_str(), 42.0f, static_cast<float>(y + 20), 0.52f, false, t.text_muted, font::Align::Left, 174.0f);
        }

        if (a->start_time.has_value()) {
            std::string ts = calendar::format_time_range(*a->start_time, a->duration_min);
            font::draw_line(ts.c_str(), 302.0f, static_cast<float>(y + 10), 0.58f, true,
                            done ? t.text_muted : t.accent, font::Align::Right, 86.0f);
        } else if (hi) {
            font::draw_line("Yüksek", 302.0f, static_cast<float>(y + 10), 0.56f, true, t.high_priority, font::Align::Right, 54.0f);
        }
    }

    if (static_cast<int>(ids.size()) > kSubVisRows) {
        int track_h = kSubVisRows * kRowStep - 2;
        int thumb_h = std::max(14, (track_h * kSubVisRows) / static_cast<int>(ids.size()));
        int thumb_y = kSubListY + ((track_h - thumb_h) * st.agenda_scroll) / (static_cast<int>(ids.size()) - kSubVisRows);
        ui::fill_rect(315, thumb_y, 2, thumb_h, t.border_strong);
    }

    font::draw_line("A: Tamamla   Y: Yarına   ←/→: Gün   X: Hızlı görev",
                    160.0f, 191.0f, 0.50f, false, t.text_muted, font::Align::Center, 308.0f);
}

void render_notes_tab(const UiContext& ctx, const ThemeTokens& t) {
    const AppState& st = ctx.state;

    if (st.notes_editing) {
        const NoteDocument* doc = st.find_note(st.active_note.slug, st.active_note.scope);
        ui::outline_rect(8,   30, 56, 20, t.border, t.surface);
        font::draw_line("← Liste", 36.0f, 34.0f, 0.56f, true, t.text_primary, font::Align::Center, 52.0f);

        std::string title = doc ? (doc->title.empty() ? doc->slug : doc->title) : "Not";
        font::draw_line(title.c_str(), 138.0f, 34.0f, 0.60f, true, t.text_primary, font::Align::Center, 136.0f);

        ui::outline_rect(210, 30, 48, 20, t.border, t.surface);
        font::draw_line("Bilgi", 234.0f, 34.0f, 0.56f, false, t.text_secondary, font::Align::Center, 44.0f);

        ui::outline_rect(262, 30, 50, 20, t.accent, t.accent_subtle);
        font::draw_line("+ Blok", 287.0f, 34.0f, 0.56f, true, t.accent, font::Align::Center, 46.0f);

        if (!doc || doc->blocks.empty()) {
            font::draw_line("Not boş. X veya + Blok ile ekle.", 160.0f, 114.0f, 0.66f, false, t.text_muted, font::Align::Center, 290.0f);
            font::draw_line("X / + Blok: Yeni blok   B: Listeye dön",
                            160.0f, 191.0f, 0.50f, false, t.text_muted, font::Align::Center, 308.0f);
            return;
        }

        int cnt = static_cast<int>(doc->blocks.size());
        for (int vis = 0; vis < kSubVisRows; ++vis) {
            int idx = st.block_scroll + vis;
            if (idx >= cnt) break;
            const auto& b = doc->blocks[static_cast<size_t>(idx)];
            int y = kSubListY + vis * kRowStep;
            bool sel = (idx == st.block_cursor);

            ui::outline_rect(8, y, 304, kRowH, sel ? t.accent : t.border, sel ? t.surface_alt : t.surface);
            if (b.kind == BlockKind::Checklist) {
                ui::draw_checkbox(16, y + 10, 16, b.checked, false, t.accent, t);
                font::draw_line(b.text.c_str(), 40.0f, static_cast<float>(y + 10), 0.68f, sel,
                                b.checked ? t.text_muted : t.text_primary, font::Align::Left, 240.0f);
            } else if (b.kind == BlockKind::Divider) {
                ui::outline_rect(14, y + 9, 24, 18, t.border, t.bg);
                font::draw_line("—", 26.0f, static_cast<float>(y + 12), 0.56f, true, t.text_muted, font::Align::Center, 20.0f);
                ui::hline(46, y + 18, 248, t.border_strong);
            } else {
                ui::outline_rect(14, y + 9, 24, 18, t.border, t.bg);
                font::draw_line(block_kind_tag(b.kind), 26.0f, static_cast<float>(y + 12), 0.54f, true,
                                (b.kind == BlockKind::Heading1 || b.kind == BlockKind::Heading2) ? t.accent : t.text_secondary,
                                font::Align::Center, 20.0f);
                font::draw_line(b.text.c_str(), 44.0f, static_cast<float>(y + 10), 0.68f,
                                b.kind == BlockKind::Heading1 || b.kind == BlockKind::Heading2,
                                b.kind == BlockKind::Quote ? t.text_secondary : t.text_primary,
                                font::Align::Left, 240.0f);
            }
            font::draw_line("···", 304.0f, static_cast<float>(y + 10), 0.60f, true, t.text_muted, font::Align::Right, 20.0f);
        }

        if (cnt > kSubVisRows) {
            int track_h = kSubVisRows * kRowStep - 2;
            int thumb_h = std::max(14, (track_h * kSubVisRows) / cnt);
            int thumb_y = kSubListY + ((track_h - thumb_h) * st.block_scroll) / (cnt - kSubVisRows);
            ui::fill_rect(315, thumb_y, 2, thumb_h, t.border_strong);
        }

        font::draw_line("A: İşaretle/Düzenle  ←/→: Sırala  X: +Blok  Y: Menü",
                        160.0f, 191.0f, 0.49f, false, t.text_muted, font::Align::Center, 308.0f);
        return;
    }

    bool f_daily = (st.notes_filter == NotesFilterMode::Daily);
    bool f_all   = (st.notes_filter == NotesFilterMode::All);
    bool f_inbox = (st.notes_filter == NotesFilterMode::Inbox);

    ui::outline_rect(8,   30, 56, 20, f_daily ? t.accent : t.border, f_daily ? t.accent_subtle : t.surface);
    ui::outline_rect(66,  30, 50, 20, f_all   ? t.accent : t.border, f_all   ? t.accent_subtle : t.surface);
    ui::outline_rect(118, 30, 56, 20, f_inbox ? t.accent : t.border, f_inbox ? t.accent_subtle : t.surface);
    font::draw_line("Günlük", 36.0f,  34.0f, 0.54f, f_daily, f_daily ? t.accent : t.text_secondary, font::Align::Center, 52.0f);
    font::draw_line("Tümü",   91.0f,  34.0f, 0.54f, f_all,   f_all   ? t.accent : t.text_secondary, font::Align::Center, 46.0f);
    font::draw_line("Gelen",  146.0f, 34.0f, 0.54f, f_inbox, f_inbox ? t.accent : t.text_secondary, font::Align::Center, 52.0f);

    bool has_flt = !st.notes_tag_filter.empty() || !st.notes_folder_filter.empty();
    ui::outline_rect(178, 30, 72, 20, has_flt ? t.accent : t.border, has_flt ? t.accent_subtle : t.surface);
    std::string flt_lbl = !st.notes_tag_filter.empty() ? ("#" + st.notes_tag_filter)
                        : (!st.notes_folder_filter.empty() ? (st.notes_folder_filter + "/") : "#Filtre");
    font::draw_line(flt_lbl.c_str(), 214.0f, 34.0f, 0.52f, has_flt, has_flt ? t.accent : t.text_secondary, font::Align::Center, 66.0f);

    ui::outline_rect(254, 30, 58, 20, t.border, t.surface);
    font::draw_line("+ Not", 283.0f, 34.0f, 0.56f, true, t.accent, font::Align::Center, 52.0f);

    auto list = st.filtered_notes(st.notes_filter, st.notes_tag_filter, st.notes_folder_filter);
    if (list.empty()) {
        const char* msg = f_daily ? "Günlük not yok. A ile bugün için aç."
                                  : (f_inbox ? "Gelen Kutusu boş. X ile yakala."
                                             : "Not yok. + Not ile oluştur.");
        font::draw_line(msg, 160.0f, 114.0f, 0.64f, false, t.text_muted, font::Align::Center, 290.0f);
        font::draw_line("A: Aç/Oluştur   X: Hızlı Yakala   + Not: Yeni",
                        160.0f, 191.0f, 0.50f, false, t.text_muted, font::Align::Center, 308.0f);
        return;
    }

    int cnt = static_cast<int>(list.size());
    for (int vis = 0; vis < kSubVisRows; ++vis) {
        int idx = st.notes_scroll + vis;
        if (idx >= cnt) break;
        const NoteRef& ref = list[static_cast<size_t>(idx)];
        const NoteDocument* doc = st.find_note(ref.slug, ref.scope);
        if (!doc) continue;

        int y = kSubListY + vis * kRowStep;
        bool sel = (idx == st.notes_cursor);
        ui::outline_rect(8, y, 304, kRowH, sel ? t.border_strong : t.border, sel ? t.surface_alt : t.surface);
        if (doc->pinned) ui::fill_rect(8, y + 1, 3, kRowH - 2, t.accent);

        std::string ttl = doc->title.empty() ? doc->slug : doc->title;
        font::draw_line(ttl.c_str(), 18.0f, static_cast<float>(y + 5), 0.70f, sel || doc->pinned, t.text_primary, font::Align::Left, 200.0f);

        std::string sub;
        if (doc->pinned) sub += "Sabit · ";
        if (!doc->folder.empty()) sub += doc->folder + "/ · ";
        if (!doc->tags.empty()) {
            sub += "#" + doc->tags[0];
            if (doc->tags.size() > 1) sub += " +" + std::to_string(doc->tags.size() - 1);
        } else if (doc->scope == NoteScope::Daily) sub += "Günlük";
        else if (doc->scope == NoteScope::Inbox) sub += "Hızlı Yakalama";
        else sub += doc->slug + ".md";
        font::draw_line(sub.c_str(), 18.0f, static_cast<float>(y + 20), 0.52f, false, t.text_muted, font::Align::Left, 200.0f);

        uint32_t chk_t = doc->count_checklist_total();
        char rmeta[28];
        if (chk_t > 0) std::snprintf(rmeta, sizeof(rmeta), "%u/%u ✓", static_cast<unsigned>(doc->count_checklist_done()), static_cast<unsigned>(chk_t));
        else std::snprintf(rmeta, sizeof(rmeta), "%u blok", static_cast<unsigned>(doc->blocks.size()));
        font::draw_line(rmeta, 302.0f, static_cast<float>(y + 11), 0.58f, true, t.text_secondary, font::Align::Right, 72.0f);
    }

    if (cnt > kSubVisRows) {
        int track_h = kSubVisRows * kRowStep - 2;
        int thumb_h = std::max(14, (track_h * kSubVisRows) / cnt);
        int thumb_y = kSubListY + ((track_h - thumb_h) * st.notes_scroll) / (cnt - kSubVisRows);
        ui::fill_rect(315, thumb_y, 2, thumb_h, t.border_strong);
    }

    font::draw_line("A: Düzenle   Y: Sabitle   X: Hızlı Yakala   Circle Pad: Oku",
                    160.0f, 191.0f, 0.49f, false, t.text_muted, font::Align::Center, 308.0f);
}

void render_analysis_tab(const UiContext& ctx, const ThemeTokens& t) {
    const AppState& st = ctx.state;
    auto hids = active_habit_ids(st);

    // Sub-bar: [16 Hf | 30g | Hafta] + [Odak] + [Düzenle]
    bool v0 = (st.analysis_view == AnalysisSubView::Grid16w);
    bool v1 = (st.analysis_view == AnalysisSubView::Trend30d);
    bool v2 = (st.analysis_view == AnalysisSubView::WeekdayCorr);

    ui::outline_rect(8,   30, 52, 20, v0 ? t.accent : t.border, v0 ? t.accent_subtle : t.surface);
    ui::outline_rect(62,  30, 44, 20, v1 ? t.accent : t.border, v1 ? t.accent_subtle : t.surface);
    ui::outline_rect(108, 30, 56, 20, v2 ? t.accent : t.border, v2 ? t.accent_subtle : t.surface);
    font::draw_line("16 Hf",  34.0f,  34.0f, 0.54f, v0, v0 ? t.accent : t.text_secondary, font::Align::Center, 48.0f);
    font::draw_line("30g",    84.0f,  34.0f, 0.54f, v1, v1 ? t.accent : t.text_secondary, font::Align::Center, 40.0f);
    font::draw_line("Hafta",  136.0f, 34.0f, 0.54f, v2, v2 ? t.accent : t.text_secondary, font::Align::Center, 52.0f);

    ui::outline_rect(198, 30, 52, 20, t.accent, t.accent_subtle);
    font::draw_line("Odak", 224.0f, 34.0f, 0.54f, true, t.accent, font::Align::Center, 48.0f);

    ui::outline_rect(254, 30, 58, 20, t.border, t.surface);
    font::draw_line(hids.empty() ? "+ Ekle" : "Düzenle", 283.0f, 34.0f, 0.54f, true, t.text_primary, font::Align::Center, 54.0f);

    if (hids.empty()) {
        font::draw_line("Analiz için alışkanlık ekle.", 160.0f, 114.0f, 0.66f, false, t.text_muted, font::Align::Center, 290.0f);
        font::draw_line("Odak: Pomodoro / Kronometre   +: Yeni alışkanlık",
                        160.0f, 191.0f, 0.50f, false, t.text_muted, font::Align::Center, 308.0f);
        return;
    }

    int cnt = static_cast<int>(hids.size());
    for (int vis = 0; vis < kSubVisRows; ++vis) {
        int idx = st.analysis_scroll + vis;
        if (idx >= cnt) break;
        const Habit* h = nullptr;
        for (const auto& item : st.habits) if (item.id == hids[static_cast<size_t>(idx)]) { h = &item; break; }
        if (!h) continue;

        HabitMetrics m = analytics::compute_habit_metrics(*h, st.logs, st.selected_date);
        int y = kSubListY + vis * kRowStep;
        bool sel = (idx == st.analysis_cursor);
        Color hc = theme::accent_color(st.config.theme, h->accent_index);

        ui::outline_rect(8, y, 304, kRowH, sel ? t.border_strong : t.border, sel ? t.surface_alt : t.surface);
        ui::fill_rect(8, y + 1, 3, kRowH - 2, hc);
        font::draw_line(h->name.c_str(), 18.0f, static_cast<float>(y + 5), 0.70f, sel, t.text_primary, font::Align::Left, 174.0f);

        std::string sub = habit_kind_name_tr(h->kind);
        sub += " · ";
        if (h->schedule == ScheduleKind::TimesPerWeek) sub += std::to_string(h->weekly_quota) + "g/hf";
        else sub += schedule_kind_name_tr(h->schedule);
        font::draw_line(sub.c_str(), 18.0f, static_cast<float>(y + 20), 0.52f, false, t.text_muted, font::Align::Left, 174.0f);

        char stat[40];
        std::snprintf(stat, sizeof(stat), "%ug · %%%u", static_cast<unsigned>(m.current_streak), static_cast<unsigned>(m.consistency_pct));
        font::draw_line(stat, 302.0f, static_cast<float>(y + 10), 0.66f, true, hc, font::Align::Right, 108.0f);
    }

    if (cnt > kSubVisRows) {
        int track_h = kSubVisRows * kRowStep - 2;
        int thumb_h = std::max(14, (track_h * kSubVisRows) / cnt);
        int thumb_y = kSubListY + ((track_h - thumb_h) * st.analysis_scroll) / (cnt - kSubVisRows);
        ui::fill_rect(315, thumb_y, 2, thumb_h, t.border_strong);
    }

    font::draw_line("A: Düzenle   Y: Odak Başlat   SELECT: Grafik Modu",
                    160.0f, 191.0f, 0.50f, false, t.text_muted, font::Align::Center, 308.0f);
}

void render_add_modal(const UiContext& ctx, const ThemeTokens& t) {
    ui::fill_rect(0, 0, theme::kBottomWidth, theme::kBottomHeight, t.bg);
    font::draw_line("Yeni Kayıt / Araç", 160.0f, 10.0f, 0.76f, true, t.text_primary, font::Align::Center, 280.0f);
    static constexpr const char* kOpts[5] = {
        "Alışkanlık Ekle (İkili / Nicel / Kaçınma)",
        "Ajanda Görevi / Etkinlik (Saat + Tekrar)",
        "Yeni Markdown Notu",
        "Odak Zamanlayıcı (Pomodoro / Kronometre)",
        "İptal"
    };
    for (int i = 0; i < 5; ++i) {
        bool sel = (ctx.modal_cursor == i);
        int y = 36 + i * 38;
        ui::outline_rect(16, y, 288, 32, sel ? t.accent : t.border, sel ? t.accent_subtle : t.surface);
        font::draw_line(kOpts[i], 28.0f, static_cast<float>(y + 8), 0.64f, sel, (i == 4) ? t.text_secondary : t.text_primary, font::Align::Left, 264.0f);
    }
}

void render_habit_editor_modal(const UiContext& ctx, const ThemeTokens& t) {
    const HabitDraft& d = ctx.habit_draft;
    ui::fill_rect(0, 0, theme::kBottomWidth, theme::kBottomHeight, t.bg);
    font::draw_line(d.edit_id ? "Alışkanlığı Düzenle" : "Yeni Alışkanlık",
                    160.0f, 6.0f, 0.72f, true, t.text_primary, font::Align::Center, 280.0f);

    std::string v_rule = "Her gün (7/7)";
    if (d.schedule == ScheduleKind::TimesPerWeek) v_rule = std::to_string(d.weekly_quota) + " gün / hafta";
    std::string v_quant = (d.kind == HabitKind::Quant) ? (format_x10(d.target_x10) + " / +" + format_x10(d.step_x10)) : "—";
    std::string v_unit  = (d.kind == HabitKind::Quant) ? (d.unit.empty() ? "—" : d.unit) : "—";

    const char* labels[7] = {"Ad", "Tür", "Plan", "Kural", "Hedef / Adım", "Birim", "Renk"};
    const std::string vals[7] = {
        d.name.empty() ? "(Ad gir...)" : d.name,
        habit_kind_name_tr(d.kind),
        schedule_kind_name_tr(d.schedule),
        v_rule,
        v_quant,
        v_unit,
        accent_name_tr(d.accent_index)
    };

    for (int i = 0; i < 7; ++i) {
        bool sel = (ctx.modal_cursor == i);
        bool dim = ((i == 4 || i == 5) && d.kind != HabitKind::Quant);
        int y = 28 + i * 25;
        ui::outline_rect(12, y, 296, 22, sel ? t.accent : t.border, sel ? t.surface_alt : t.surface);
        font::draw_line(labels[i], 20.0f, static_cast<float>(y + 4), 0.60f, sel, dim ? t.text_muted : t.text_secondary, font::Align::Left, 80.0f);

        if (i == 3 && d.schedule == ScheduleKind::SpecificDays) {
            for (int wd = 0; wd < 7; ++wd) {
                bool on = (d.weekday_mask & static_cast<uint8_t>(1u << wd)) != 0;
                int px = 92 + wd * 30;
                ui::outline_rect(px, y + 2, 27, 18, on ? t.accent : t.border, on ? t.accent_subtle : t.bg);
                font::draw_line(weekday_letter_tr(static_cast<uint8_t>(wd)),
                                static_cast<float>(px + 13), static_cast<float>(y + 4),
                                0.52f, on, on ? t.accent : t.text_muted, font::Align::Center, 24.0f);
            }
        } else if (i == 6) {
            Color hc = theme::accent_color(ctx.state.config.theme, d.accent_index);
            ui::fill_rect(210, y + 5, 12, 12, hc);
            font::draw_line(vals[i].c_str(), 300.0f, static_cast<float>(y + 4), 0.60f, true, hc, font::Align::Right, 76.0f);
        } else {
            Color vclr = dim ? t.text_muted : ((i == 0 && d.name.empty()) ? t.text_muted : t.text_primary);
            font::draw_line(vals[i].c_str(), 300.0f, static_cast<float>(y + 4), 0.60f, !dim, vclr, font::Align::Right, 194.0f);
        }
    }

    bool save_sel = (ctx.modal_cursor == 7);
    Color ink = theme::ink_on_accent(t.mode);
    ui::outline_rect(12, 206, d.edit_id ? 196 : 200, 28, save_sel ? t.text_primary : t.accent, t.accent);
    font::draw_line("Kaydet", d.edit_id ? 110.0f : 112.0f, 213.0f, 0.68f, true, ink, font::Align::Center, 180.0f);

    ui::outline_rect(216, 206, 92, 28, d.edit_id ? t.danger : t.border, t.surface);
    font::draw_line(d.edit_id ? (d.archive_armed ? "Onayla!" : "Arşivle") : "Vazgeç",
                    262.0f, 213.0f, 0.64f, d.edit_id != 0, d.edit_id ? t.danger : t.text_secondary, font::Align::Center, 84.0f);
}

void render_focus_timer_modal(const UiContext& ctx, const ThemeTokens& t) {
    const FocusTimer& ft = ctx.focus_timer;
    if (ft.dim_active) {
        ui::fill_rect(0, 0, theme::kBottomWidth, theme::kBottomHeight, Color::hex(0x050608));
        font::draw_line("Pil tasarrufu etkin", 160.0f, 102.0f, 0.72f, true, Color::hex(0x525660), font::Align::Center, 280.0f);
        font::draw_line("Uyanmak için herhangi bir tuşa bas veya dokun", 160.0f, 126.0f, 0.56f, false, Color::hex(0x34373F), font::Align::Center, 290.0f);
        return;
    }

    ui::fill_rect(0, 0, theme::kBottomWidth, theme::kBottomHeight, t.bg);

    bool is_pom = (ft.mode == FocusMode::Pomodoro);
    ui::outline_rect(10,  10, 96, 24, is_pom  ? t.accent : t.border, is_pom  ? t.accent_subtle : t.surface);
    ui::outline_rect(110, 10, 96, 24, !is_pom ? t.accent : t.border, !is_pom ? t.accent_subtle : t.surface);
    ui::outline_rect(212, 10, 98, 24, ft.dim_enabled ? t.border_strong : t.border, t.surface);
    font::draw_line("Pomodoro",   58.0f,  16.0f, 0.60f, is_pom,  is_pom  ? t.accent : t.text_secondary, font::Align::Center, 90.0f);
    font::draw_line("Kronometre", 158.0f, 16.0f, 0.60f, !is_pom, !is_pom ? t.accent : t.text_secondary, font::Align::Center, 90.0f);
    font::draw_line(ft.running ? "Ekranı Kıs" : (ft.dim_enabled ? "Kısma: Açık" : "Kısma: Kap."),
                    261.0f, 16.0f, 0.54f, false, t.text_secondary, font::Align::Center, 92.0f);

    // Linked target row
    ui::outline_rect(10, 42, 300, 30, t.border, t.surface);
    font::draw_line("Bağlı Hedef", 18.0f, 50.0f, 0.60f, false, t.text_secondary, font::Align::Left, 92.0f);
    const char* l_lbl = ft.link_label.empty() ? "Serbest Odak" : ft.link_label.c_str();
    font::draw_line(l_lbl, 302.0f, 50.0f, 0.64f, true, t.accent, font::Align::Right, 186.0f);

    // Preset row (Pomodoro) or status row (Stopwatch)
    ui::outline_rect(10, 80, 300, 30, t.border, t.surface);
    if (is_pom) {
        font::draw_line("Süre Şablonu", 18.0f, 88.0f, 0.60f, false, t.text_secondary, font::Align::Left, 108.0f);
        font::draw_line(kPomodoroPresets[ft.preset_idx % 4u].label, 302.0f, 88.0f, 0.66f, true, t.text_primary, font::Align::Right, 150.0f);
    } else {
        font::draw_line("Mod", 18.0f, 88.0f, 0.60f, false, t.text_secondary, font::Align::Left, 80.0f);
        font::draw_line("İleri sayım (otomatik dk kaydı)", 302.0f, 88.0f, 0.58f, false, t.text_muted, font::Align::Right, 210.0f);
    }

    // Main Start/Pause & Reset buttons
    Color ink = theme::ink_on_accent(t.mode);
    ui::outline_rect(10,  122, 196, 46, t.accent, ft.running ? t.surface_alt : t.accent);
    font::draw_line(ft.running ? "Duraklat (A)" : "Başlat (A)", 108.0f, 137.0f, 0.78f, true,
                    ft.running ? t.accent : ink, font::Align::Center, 184.0f);

    ui::outline_rect(214, 122, 96, 46, t.border, t.surface);
    font::draw_line("Sıfırla (Y)", 262.0f, 138.0f, 0.64f, true, t.text_primary, font::Align::Center, 88.0f);

    // Log & Finish + Close buttons
    ui::outline_rect(10,  178, 196, 36, t.border_strong, t.surface);
    font::draw_line("Kaydet ve Bitir (X)", 108.0f, 189.0f, 0.66f, true, t.text_primary, font::Align::Center, 184.0f);

    ui::outline_rect(214, 178, 96, 36, t.border, t.surface);
    font::draw_line("Kapat (B)", 262.0f, 189.0f, 0.64f, false, t.text_secondary, font::Align::Center, 88.0f);

    font::draw_line("←/→: Şablon / Hedef   B: Çık", 160.0f, 223.0f, 0.50f, false, t.text_muted, font::Align::Center, 300.0f);
}

void render_block_picker_modal(const UiContext& ctx, const ThemeTokens& t) {
    ui::fill_rect(0, 0, theme::kBottomWidth, theme::kBottomHeight, t.bg);
    font::draw_line("Yeni Blok Tipi", 160.0f, 6.0f, 0.72f, true, t.text_primary, font::Align::Center, 280.0f);
    for (int i = 0; i < 7; ++i) {
        bool sel = (ctx.modal_cursor == i);
        int y = 30 + i * 28;
        BlockKind bk = static_cast<BlockKind>(i);
        ui::outline_rect(16, y, 288, 24, sel ? t.accent : t.border, sel ? t.accent_subtle : t.surface);
        font::draw_line(block_kind_tag(bk), 30.0f, static_cast<float>(y + 5), 0.60f, true, t.accent, font::Align::Center, 24.0f);
        font::draw_line(block_kind_name_tr(bk), 52.0f, static_cast<float>(y + 5), 0.64f, sel, t.text_primary, font::Align::Left, 240.0f);
    }
    font::draw_line("A / Dokun: Ekle   B: İptal", 160.0f, 226.0f, 0.50f, false, t.text_muted, font::Align::Center, 300.0f);
}

void render_block_actions_modal(const UiContext& ctx, const ThemeTokens& t) {
    ui::fill_rect(0, 0, theme::kBottomWidth, theme::kBottomHeight, t.bg);
    font::draw_line("Blok İşlemleri", 160.0f, 8.0f, 0.74f, true, t.text_primary, font::Align::Center, 280.0f);
    static constexpr const char* kActs[6] = {
        "Metni Düzenle", "Blok Tipini Değiştir", "Yukarı Taşı", "Aşağı Taşı", "Bloğu Sil", "Vazgeç"
    };
    for (int i = 0; i < 6; ++i) {
        bool sel = (ctx.modal_cursor == i);
        int y = 34 + i * 32;
        ui::outline_rect(16, y, 288, 28, sel ? (i == 4 ? t.danger : t.accent) : t.border, sel ? t.surface_alt : t.surface);
        Color clr = (i == 4) ? t.danger : ((i == 5) ? t.text_secondary : t.text_primary);
        font::draw_line(kActs[i], 28.0f, static_cast<float>(y + 6), 0.68f, sel, clr, font::Align::Left, 260.0f);
    }
}

void render_note_meta_modal(const UiContext& ctx, const ThemeTokens& t) {
    const NoteMetaDraft& d = ctx.note_meta;
    ui::fill_rect(0, 0, theme::kBottomWidth, theme::kBottomHeight, t.bg);
    font::draw_line(d.is_new ? "Yeni Markdown Notu" : "Not Bilgileri",
                    160.0f, 8.0f, 0.74f, true, t.text_primary, font::Align::Center, 280.0f);

    const char* labels[4] = {"Başlık", "Klasör", "Etiketler", "Sabitle (Pin)"};
    std::string vals[4] = {
        d.title.empty() ? "(Başlık gir...)" : d.title,
        d.folder.empty() ? "Kök dizin" : (d.folder + "/"),
        d.tags_csv.empty() ? "Yok" : d.tags_csv,
        d.pinned ? "Sabit" : "Hayır"
    };
    for (int i = 0; i < 4; ++i) {
        bool sel = (ctx.modal_cursor == i);
        int y = 34 + i * 36;
        ui::outline_rect(12, y, 296, 30, sel ? t.accent : t.border, sel ? t.surface_alt : t.surface);
        font::draw_line(labels[i], 20.0f, static_cast<float>(y + 7), 0.64f, sel, t.text_secondary, font::Align::Left, 96.0f);
        font::draw_line(vals[i].c_str(), 300.0f, static_cast<float>(y + 7), 0.64f, true,
                        (i == 3 && d.pinned) ? t.accent : t.text_primary, font::Align::Right, 186.0f);
    }

    bool can_del  = (!d.is_new && d.ref.scope != NoteScope::Inbox);
    bool save_sel = (ctx.modal_cursor == 4);
    Color ink = theme::ink_on_accent(t.mode);
    ui::outline_rect(12, 198, can_del ? 196 : 200, 30, save_sel ? t.text_primary : t.accent, t.accent);
    font::draw_line("Kaydet", can_del ? 110.0f : 112.0f, 206.0f, 0.68f, true, ink, font::Align::Center, 180.0f);

    ui::outline_rect(216, 198, 92, 30, can_del ? t.danger : t.border, t.surface);
    font::draw_line(can_del ? (d.delete_armed ? "Onayla!" : "Notu Sil") : "Vazgeç",
                    262.0f, 206.0f, 0.64f, can_del, can_del ? t.danger : t.text_secondary, font::Align::Center, 84.0f);
}

void render_agenda_editor_modal(const UiContext& ctx, const ThemeTokens& t) {
    const AgendaDraft& d = ctx.agenda_draft;
    ui::fill_rect(0, 0, theme::kBottomWidth, theme::kBottomHeight, t.bg);
    font::draw_line(d.edit_id ? "Görevi Düzenle" : "Yeni Görev / Etkinlik",
                    160.0f, 6.0f, 0.72f, true, t.text_primary, font::Align::Center, 280.0f);

    std::string v_title = d.title.empty() ? "(Başlık gir...)" : d.title;
    std::string v_date  = format_date_long_tr(d.date);
    std::string v_time  = d.has_time ? calendar::format_time(d.start_time) : "Saatsiz";
    std::string v_dur   = (d.has_time && d.duration_min > 0) ? (std::to_string(d.duration_min) + " dk") : "—";
    std::string v_prio  = (d.priority == Priority::High) ? "Yüksek" : "Normal";
    std::string v_recur = recurrence_name_tr(d.recurrence);
    std::string v_cat   = d.category.empty() ? "Yok" : ("#" + d.category);

    const char* labels[7] = {"Başlık", "Tarih", "Saat", "Süre", "Öncelik", "Tekrar", "Kategori"};
    const std::string vals[7] = {v_title, v_date, v_time, v_dur, v_prio, v_recur, v_cat};

    for (int i = 0; i < 7; ++i) {
        bool sel = (ctx.modal_cursor == i);
        int y = 28 + i * 25;
        ui::outline_rect(12, y, 296, 22, sel ? t.accent : t.border, sel ? t.surface_alt : t.surface);
        font::draw_line(labels[i], 20.0f, static_cast<float>(y + 4), 0.60f, sel, t.text_secondary, font::Align::Left, 80.0f);
        Color v_clr = (i == 4 && d.priority == Priority::High) ? t.high_priority
                    : ((i == 0 && d.title.empty()) ? t.text_muted : t.text_primary);
        font::draw_line(vals[i].c_str(), 300.0f, static_cast<float>(y + 4), 0.60f, true, v_clr, font::Align::Right, 198.0f);
    }

    bool save_sel = (ctx.modal_cursor == 7);
    Color ink_on_acc = theme::ink_on_accent(t.mode);
    if (d.edit_id != 0) {
        ui::outline_rect(12,  206, 116, 28, save_sel ? t.text_primary : t.accent, t.accent);
        font::draw_line("Kaydet", 70.0f, 213.0f, 0.66f, true, ink_on_acc, font::Align::Center, 100.0f);
        ui::outline_rect(134, 206, 86,  28, t.border, t.surface);
        font::draw_line("Yarına", 177.0f, 213.0f, 0.64f, true, t.text_primary, font::Align::Center, 78.0f);
        ui::outline_rect(226, 206, 82,  28, t.danger, t.surface);
        font::draw_line("İptal et", 267.0f, 213.0f, 0.62f, true, t.danger, font::Align::Center, 76.0f);
    } else {
        ui::outline_rect(12,  206, 200, 28, save_sel ? t.text_primary : t.accent, t.accent);
        font::draw_line("Kaydet", 112.0f, 213.0f, 0.68f, true, ink_on_acc, font::Align::Center, 180.0f);
        ui::outline_rect(220, 206, 88,  28, t.border, t.surface);
        font::draw_line("Vazgeç", 264.0f, 213.0f, 0.64f, false, t.text_secondary, font::Align::Center, 80.0f);
    }
}

void render_rollover_modal(const UiContext& ctx, const ThemeTokens& t) {
    auto overdue = ctx.state.overdue_agenda_items();
    ui::fill_rect(0, 0, theme::kBottomWidth, theme::kBottomHeight, t.bg);
    ui::fill_rect(0, 0, theme::kBottomWidth, 30, t.surface);
    ui::hline(0, 29, theme::kBottomWidth, t.border);

    ui::outline_rect(8, 4, 52, 22, t.border, t.bg);
    font::draw_line("← Geri", 34.0f, 8.0f, 0.58f, true, t.text_primary, font::Align::Center, 46.0f);
    font::draw_line("Dünden Kalanlar", 118.0f, 8.0f, 0.64f, true, t.text_primary, font::Align::Center, 110.0f);

    ui::outline_rect(176, 4, 136, 22, t.accent, t.accent);
    Color ink = theme::ink_on_accent(t.mode);
    char all_b[36];
    std::snprintf(all_b, sizeof(all_b), "Tümünü Bugüne Al (%u)", static_cast<unsigned>(overdue.size()));
    font::draw_line(all_b, 244.0f, 8.0f, 0.56f, true, ink, font::Align::Center, 130.0f);

    for (int vis = 0; vis < kRollVis; ++vis) {
        int idx = ctx.rollover_scroll + vis;
        if (idx >= static_cast<int>(overdue.size())) break;
        const AgendaItem* a = ctx.state.find_agenda_item(overdue[static_cast<size_t>(idx)]);
        if (!a) continue;

        int y = 34 + vis * 42;
        bool sel = (idx == ctx.modal_cursor);
        ui::outline_rect(10, y, 300, 36, sel ? t.accent : t.border, sel ? t.surface_alt : t.surface);
        if (a->priority == Priority::High) ui::fill_rect(10, y + 1, 3, 34, t.high_priority);

        font::draw_line(a->title.c_str(), 18.0f, static_cast<float>(y + 4), 0.66f, sel, t.text_primary, font::Align::Left, 174.0f);
        std::string due = calendar::format_due_badge_tr(a->date, ctx.state.today);
        font::draw_line(due.c_str(), 18.0f, static_cast<float>(y + 20), 0.52f, false, t.high_priority, font::Align::Left, 120.0f);

        ui::outline_rect(200, y + 7, 50, 22, t.border, t.bg);
        font::draw_line("Yarına", 225.0f, static_cast<float>(y + 11), 0.52f, true, t.text_secondary, font::Align::Center, 46.0f);
        ui::outline_rect(254, y + 7, 50, 22, t.border, t.bg);
        font::draw_line("İptal", 279.0f, static_cast<float>(y + 11), 0.52f, true, t.danger, font::Align::Center, 46.0f);
    }

    font::draw_line("A / Dokun: Bugüne al   Y: Yarına   X: İptal et   B: Kapat",
                    160.0f, 222.0f, 0.50f, false, t.text_muted, font::Align::Center, 308.0f);
}

void render_settings_modal(const UiContext& ctx, const ThemeTokens& t) {
    constexpr int kSetCount = 9;
    constexpr int kSetVis   = 6;
    ui::fill_rect(0, 0, theme::kBottomWidth, theme::kBottomHeight, t.bg);
    ui::fill_rect(0, 0, theme::kBottomWidth, 28, t.surface);
    ui::hline(0, 27, theme::kBottomWidth, t.border);

    ui::outline_rect(8, 3, 52, 22, t.border, t.bg);
    font::draw_line("← Geri", 34.0f, 7.0f, 0.58f, true, t.text_primary, font::Align::Center, 46.0f);
    font::draw_line("Ayarlar · Habit3DS v5.0", 184.0f, 7.0f, 0.68f, true, t.text_primary, font::Align::Center, 220.0f);

    const AppConfig& cfg = ctx.state.config;
    char cutoff[12];
    std::snprintf(cutoff, sizeof(cutoff), "%02u:00", static_cast<unsigned>(cfg.day_cutoff_hour));

    const char* labels[kSetCount] = {
        "Tema", "Vurgu Rengi", "Gün Bitişi", "UI Sesleri", "3D Derinlik (Üst)",
        "Manuel Yedekle", "Yedekten Geri Yükle", "CSV & Markdown Aktar", "Kaydet ve Çık"
    };
    const char* vals[kSetCount] = {
        theme_name_tr(cfg.theme),
        accent_name_tr(cfg.primary_accent),
        cutoff,
        cfg.sound_enabled ? "Açık" : "Kapalı",
        cfg.depth_3d ? "Açık" : "Kapalı",
        "Yedekle",
        "Seç →",
        "Aktar",
        "Çıkış"
    };

    for (int vis = 0; vis < kSetVis; ++vis) {
        int idx = ctx.modal_scroll + vis;
        if (idx >= kSetCount) break;
        bool sel = (ctx.modal_cursor == idx);
        bool danger = (idx == 8);
        int y = 32 + vis * 31;
        ui::outline_rect(16, y, 288, 27, sel ? (danger ? t.danger : t.accent) : t.border, sel ? t.surface_alt : t.surface);
        font::draw_line(labels[idx], 26.0f, static_cast<float>(y + 6), 0.64f, sel, danger ? t.danger : t.text_primary, font::Align::Left, 178.0f);
        font::draw_line(vals[idx], 294.0f, static_cast<float>(y + 6), 0.64f, true, danger ? t.danger : t.accent, font::Align::Right, 102.0f);
    }

    int track_h = kSetVis * 31 - 4;
    int thumb_h = (track_h * kSetVis) / kSetCount;
    int thumb_y = 32 + ((track_h - thumb_h) * ctx.modal_scroll) / (kSetCount - kSetVis);
    ui::fill_rect(310, thumb_y, 2, thumb_h, t.border_strong);

    font::draw_line("←/→ veya A: Değiştir   ↑/↓: Kaydır   B: Kapat", 160.0f, 224.0f, 0.50f, false, t.text_muted, font::Align::Center, 304.0f);
}

} // namespace

void rebuild_today_rows(UiContext& ctx) {
    ctx.today_rows.clear();
    AppState& st = ctx.state;
    Date d = st.selected_date;

    DaySummary ds = analytics::compute_day_summary(st.habits, st.logs, st.agenda, d, st.today);
    if (d == st.today && ds.rollover_count > 0) ctx.today_rows.push_back(TodayRow{TodayRowKind::Rollover, 0});
    for (uint32_t hid : st.scheduled_habits_for(d)) ctx.today_rows.push_back(TodayRow{TodayRowKind::Habit, hid});
    for (uint32_t aid : st.agenda_for_date(d)) ctx.today_rows.push_back(TodayRow{TodayRowKind::Task, aid});
    ctx.today_rows.push_back(TodayRow{TodayRowKind::DailyNote, 0});

    int cnt = static_cast<int>(ctx.today_rows.size());
    if (st.today_cursor >= cnt) st.today_cursor = std::max(0, cnt - 1);
    if (st.today_cursor < 0) st.today_cursor = 0;
    if (st.today_scroll > st.today_cursor) st.today_scroll = st.today_cursor;
    if (st.today_cursor >= st.today_scroll + kVisRows) st.today_scroll = st.today_cursor - (kVisRows - 1);
    if (st.today_scroll < 0) st.today_scroll = 0;

    int ag_cnt = static_cast<int>(st.agenda_for_date(d).size());
    if (st.agenda_cursor >= ag_cnt) st.agenda_cursor = std::max(0, ag_cnt - 1);
    if (st.agenda_cursor < 0) st.agenda_cursor = 0;
    if (st.agenda_scroll > st.agenda_cursor) st.agenda_scroll = st.agenda_cursor;
    if (st.agenda_cursor >= st.agenda_scroll + kSubVisRows) st.agenda_scroll = st.agenda_cursor - (kSubVisRows - 1);
    if (st.agenda_scroll < 0) st.agenda_scroll = 0;

    auto nlist = st.filtered_notes(st.notes_filter, st.notes_tag_filter, st.notes_folder_filter);
    int n_cnt = static_cast<int>(nlist.size());
    if (st.notes_cursor >= n_cnt) st.notes_cursor = std::max(0, n_cnt - 1);
    if (st.notes_cursor < 0) st.notes_cursor = 0;
    if (st.notes_scroll > st.notes_cursor) st.notes_scroll = st.notes_cursor;
    if (st.notes_cursor >= st.notes_scroll + kSubVisRows) st.notes_scroll = st.notes_cursor - (kSubVisRows - 1);
    if (st.notes_scroll < 0) st.notes_scroll = 0;

    ctx.has_preview_note = false;
    if (!nlist.empty()) {
        ctx.preview_note = nlist[static_cast<size_t>(st.notes_cursor)];
        ctx.has_preview_note = true;
    }

    if (st.notes_editing) {
        const NoteDocument* adoc = st.find_note(st.active_note.slug, st.active_note.scope);
        if (!adoc) st.notes_editing = false;
        else {
            int b_cnt = static_cast<int>(adoc->blocks.size());
            if (st.block_cursor >= b_cnt) st.block_cursor = std::max(0, b_cnt - 1);
            if (st.block_cursor < 0) st.block_cursor = 0;
            if (st.block_scroll > st.block_cursor) st.block_scroll = st.block_cursor;
            if (st.block_cursor >= st.block_scroll + kSubVisRows) st.block_scroll = st.block_cursor - (kSubVisRows - 1);
            if (st.block_scroll < 0) st.block_scroll = 0;
        }
    }

    auto hids = active_habit_ids(st);
    int h_cnt = static_cast<int>(hids.size());
    if (st.analysis_cursor >= h_cnt) st.analysis_cursor = std::max(0, h_cnt - 1);
    if (st.analysis_cursor < 0) st.analysis_cursor = 0;
    if (st.analysis_scroll > st.analysis_cursor) st.analysis_scroll = st.analysis_cursor;
    if (st.analysis_cursor >= st.analysis_scroll + kSubVisRows) st.analysis_scroll = st.analysis_cursor - (kSubVisRows - 1);
    if (st.analysis_scroll < 0) st.analysis_scroll = 0;

    ctx.focused_habit_id = 0;
    if (st.active_tab == MainTab::Today && !ctx.today_rows.empty()) {
        const auto& cur = ctx.today_rows[static_cast<size_t>(st.today_cursor)];
        if (cur.kind == TodayRowKind::Habit) ctx.focused_habit_id = cur.id;
    } else if (st.active_tab == MainTab::Analysis && !hids.empty()) {
        ctx.focused_habit_id = hids[static_cast<size_t>(st.analysis_cursor)];
    }
}

void init(UiContext& ctx, const std::string& root_dir) {
    ctx.storage_root = root_dir;
    ctx.focus_timer.bind_free();
    ctx.last_timer_epoch = static_cast<int64_t>(std::time(nullptr));
    input::init(ctx.input);
    poll_telemetry(ctx);
    storage::load_all(ctx.state, ctx.storage_root);
    poll_telemetry(ctx);
    ctx.state.selected_date = ctx.state.today;
    rebuild_today_rows(ctx);
}

void shutdown(UiContext& ctx) {
    save_if_dirty(ctx, true);
}

void on_suspend(UiContext& ctx) {
    save_if_dirty(ctx, false);
}

void update(UiContext& ctx) {
    ++ctx.frame_tick;
    if (ctx.state.toast_frames > 0) --ctx.state.toast_frames;
    if ((ctx.frame_tick % 120u) == 0u) poll_telemetry(ctx);

    input::poll(ctx.input);
    const InputState& in = ctx.input;

    if (ctx.modal == UiModal::GlobalSearch)  { update_global_search_modal(ctx);  return; }
    if (ctx.modal == UiModal::BackupRestore) { update_backup_restore_modal(ctx); return; }
    if (ctx.modal == UiModal::FocusTimer)    { update_focus_timer_modal(ctx);    rebuild_today_rows(ctx); return; }
    if (ctx.modal == UiModal::HabitEditor)  { update_habit_editor_modal(ctx);  rebuild_today_rows(ctx); return; }
    if (ctx.modal == UiModal::AddMenu)      { update_add_modal(ctx);           rebuild_today_rows(ctx); return; }
    if (ctx.modal == UiModal::Settings)     { update_settings_modal(ctx);      return; }
    if (ctx.modal == UiModal::AgendaEditor) { update_agenda_editor_modal(ctx); rebuild_today_rows(ctx); return; }
    if (ctx.modal == UiModal::Rollover)     { update_rollover_modal(ctx);      rebuild_today_rows(ctx); return; }
    if (ctx.modal == UiModal::BlockPicker)  { update_block_picker_modal(ctx);  rebuild_today_rows(ctx); return; }
    if (ctx.modal == UiModal::BlockActions) { update_block_actions_modal(ctx); rebuild_today_rows(ctx); return; }
    if (ctx.modal == UiModal::NoteMeta)     { update_note_meta_modal(ctx);     rebuild_today_rows(ctx); return; }

    if (in.down & KEY_START) {
        ctx.modal = UiModal::Settings;
        ctx.modal_cursor = 0;
        ctx.modal_scroll = 0;
        return;
    }
    if (in.down & (KEY_SELECT | KEY_ZL | KEY_ZR)) {
        if (ctx.state.active_tab == MainTab::Agenda) {
            ctx.state.agenda_view = (ctx.state.agenda_view == AgendaCalendarView::Month)
                                        ? AgendaCalendarView::Week
                                        : AgendaCalendarView::Month;
        } else if (ctx.state.active_tab == MainTab::Analysis) {
            int nxt = (static_cast<int>(ctx.state.analysis_view) + 1) % 3;
            ctx.state.analysis_view = static_cast<AnalysisSubView>(nxt);
        } else {
            int next = (static_cast<int>(ctx.state.top_mode) + 1) % 4;
            ctx.state.top_mode = static_cast<TopViewMode>(next);
        }
        ctx.state.top_scroll_y = 0.0f;
        audio::play_tick(ctx.state.config.sound_enabled);
    }
    if (in.down & KEY_L) {
        ctx.state.selected_date = calendar::add_days(ctx.state.selected_date, -1);
        ctx.state.top_scroll_y = 0.0f;
        audio::play_tick(ctx.state.config.sound_enabled);
    }
    if (in.down & KEY_R) {
        ctx.state.selected_date = calendar::add_days(ctx.state.selected_date, 1);
        ctx.state.top_scroll_y = 0.0f;
        audio::play_tick(ctx.state.config.sound_enabled);
    }

    if (in.down & KEY_B) {
        if (ctx.state.active_tab == MainTab::Notes && ctx.state.notes_editing) {
            ctx.state.notes_editing = false;
            ctx.state.top_scroll_y = 0.0f;
            audio::play_tick(ctx.state.config.sound_enabled);
            rebuild_today_rows(ctx);
            return;
        }
        if (ctx.state.undo()) {
            audio::play_undo(ctx.state.config.sound_enabled);
            save_if_dirty(ctx);
        }
    }

    if (in.down & KEY_X) {
        audio::play_tick(ctx.state.config.sound_enabled);
        if (ctx.state.active_tab == MainTab::Agenda) {
            prompt_quick_task(ctx);
        } else if (ctx.state.active_tab == MainTab::Notes && ctx.state.notes_editing) {
            ctx.modal = UiModal::BlockPicker;
            ctx.modal_cursor = 2;
            return;
        } else {
            prompt_quick_inbox(ctx);
        }
    }

    if (in.cpad_scroll_y != 0.0f) {
        ctx.state.top_scroll_y = std::max(0.0f, ctx.state.top_scroll_y + in.cpad_scroll_y);
    }

    rebuild_today_rows(ctx);

    if (in.touch_up) {
        Rect r_prev{4, 3, 28, 22};
        Rect r_mid{36, 3, 180, 22};
        Rect r_next{220, 3, 26, 22};
        Rect r_srch{250, 3, 32, 22};
        Rect r_add{286, 3, 30, 22};

        if (r_prev.contains(in.last_tx, in.last_ty)) { ctx.state.selected_date = calendar::add_days(ctx.state.selected_date, -1); audio::play_tick(ctx.state.config.sound_enabled); rebuild_today_rows(ctx); return; }
        if (r_mid.contains(in.last_tx, in.last_ty))  { ctx.state.selected_date = ctx.state.today; audio::play_tick(ctx.state.config.sound_enabled); rebuild_today_rows(ctx); return; }
        if (r_next.contains(in.last_tx, in.last_ty)) { ctx.state.selected_date = calendar::add_days(ctx.state.selected_date,  1); audio::play_tick(ctx.state.config.sound_enabled); rebuild_today_rows(ctx); return; }
        if (r_srch.contains(in.last_tx, in.last_ty)) { audio::play_tick(ctx.state.config.sound_enabled); open_global_search(ctx, true); return; }
        if (r_add.contains(in.last_tx, in.last_ty)) {
            audio::play_tick(ctx.state.config.sound_enabled);
            if (ctx.state.active_tab == MainTab::Agenda) open_agenda_editor(ctx, 0);
            else if (ctx.state.active_tab == MainTab::Notes) {
                if (ctx.state.notes_editing) { ctx.modal = UiModal::BlockPicker; ctx.modal_cursor = 2; }
                else open_note_meta_modal(ctx, true);
            } else if (ctx.state.active_tab == MainTab::Analysis) {
                open_habit_editor(ctx, 0);
            } else {
                ctx.modal = UiModal::AddMenu;
                ctx.modal_cursor = 0;
            }
            return;
        }
        if (in.last_ty >= theme::kBottomHeight - theme::kTabBarHeight) {
            int tab = in.last_tx / (theme::kBottomWidth / 4);
            if (tab >= 0 && tab < 4) {
                ctx.state.active_tab = static_cast<MainTab>(tab);
                ctx.state.top_scroll_y = 0.0f;
                audio::play_tick(ctx.state.config.sound_enabled);
                rebuild_today_rows(ctx);
                return;
            }
        }
    }

    if (ctx.state.active_tab == MainTab::Today) {
        int cnt = static_cast<int>(ctx.today_rows.size());
        if ((in.repeat & KEY_DDOWN) && ctx.state.today_cursor + 1 < cnt) { ++ctx.state.today_cursor; audio::play_tick(ctx.state.config.sound_enabled); }
        if ((in.repeat & KEY_DUP)   && ctx.state.today_cursor > 0)       { --ctx.state.today_cursor; audio::play_tick(ctx.state.config.sound_enabled); }
        if (in.down & KEY_A) trigger_today_row_primary(ctx, ctx.state.today_cursor);
        if (in.down & KEY_Y) trigger_today_row_secondary(ctx, ctx.state.today_cursor);
        if (in.touch_up) {
            for (int vis = 0; vis < kVisRows; ++vis) {
                int idx = ctx.state.today_scroll + vis;
                if (idx >= cnt) break;
                Rect rr{8, kListY + vis * kRowStep, 304, kRowH};
                if (rr.contains(in.last_tx, in.last_ty)) {
                    ctx.state.today_cursor = idx;
                    trigger_today_row_primary(ctx, idx);
                    break;
                }
            }
        }
    } else if (ctx.state.active_tab == MainTab::Agenda) {
        if (in.repeat & KEY_DLEFT)  { ctx.state.selected_date = calendar::add_days(ctx.state.selected_date, -1); ctx.state.top_scroll_y = 0.0f; audio::play_tick(ctx.state.config.sound_enabled); rebuild_today_rows(ctx); return; }
        if (in.repeat & KEY_DRIGHT) { ctx.state.selected_date = calendar::add_days(ctx.state.selected_date,  1); ctx.state.top_scroll_y = 0.0f; audio::play_tick(ctx.state.config.sound_enabled); rebuild_today_rows(ctx); return; }

        auto ids = ctx.state.agenda_for_date(ctx.state.selected_date);
        auto overdue = ctx.state.overdue_agenda_items();
        int cnt = static_cast<int>(ids.size());

        if ((in.repeat & KEY_DDOWN) && ctx.state.agenda_cursor + 1 < cnt) { ++ctx.state.agenda_cursor; audio::play_tick(ctx.state.config.sound_enabled); }
        if ((in.repeat & KEY_DUP)   && ctx.state.agenda_cursor > 0)       { --ctx.state.agenda_cursor; audio::play_tick(ctx.state.config.sound_enabled); }
        if ((in.down & KEY_A) && cnt > 0) { audio::play_tick(ctx.state.config.sound_enabled); ctx.state.toggle_agenda_done(ids[static_cast<size_t>(ctx.state.agenda_cursor)]); save_if_dirty(ctx); }
        if ((in.down & KEY_Y) && cnt > 0) { audio::play_tick(ctx.state.config.sound_enabled); ctx.state.defer_agenda_to_tomorrow(ids[static_cast<size_t>(ctx.state.agenda_cursor)]); save_if_dirty(ctx); }

        if (in.touch_up) {
            Rect r_mon{8, 30, 50, 20};
            Rect r_wk{60, 30, 56, 20};
            Rect r_ov{120, 30, 82, 20};
            Rect r_foc{206, 30, 48, 20};
            Rect r_ed{258, 30, 54, 20};
            if (r_mon.contains(in.last_tx, in.last_ty)) { ctx.state.agenda_view = AgendaCalendarView::Month; audio::play_tick(ctx.state.config.sound_enabled); return; }
            if (r_wk.contains(in.last_tx, in.last_ty))  { ctx.state.agenda_view = AgendaCalendarView::Week;  audio::play_tick(ctx.state.config.sound_enabled); return; }
            if (!overdue.empty() && r_ov.contains(in.last_tx, in.last_ty)) { audio::play_tick(ctx.state.config.sound_enabled); open_rollover_modal(ctx); return; }
            if (r_foc.contains(in.last_tx, in.last_ty)) {
                audio::play_tick(ctx.state.config.sound_enabled);
                if (cnt > 0) open_focus_timer(ctx, FocusLinkKind::Agenda, ids[static_cast<size_t>(ctx.state.agenda_cursor)]);
                else open_focus_timer(ctx, FocusLinkKind::Free, 0);
                return;
            }
            if (r_ed.contains(in.last_tx, in.last_ty)) {
                audio::play_tick(ctx.state.config.sound_enabled);
                open_agenda_editor(ctx, (cnt > 0) ? ids[static_cast<size_t>(ctx.state.agenda_cursor)] : 0);
                return;
            }
            for (int vis = 0; vis < kSubVisRows; ++vis) {
                int idx = ctx.state.agenda_scroll + vis;
                if (idx >= cnt) break;
                Rect rr{8, kSubListY + vis * kRowStep, 304, kRowH};
                if (rr.contains(in.last_tx, in.last_ty)) {
                    uint32_t item_id = ids[static_cast<size_t>(idx)];
                    audio::play_tick(ctx.state.config.sound_enabled);
                    if (in.last_tx < 42) { ctx.state.agenda_cursor = idx; ctx.state.toggle_agenda_done(item_id); save_if_dirty(ctx); }
                    else if (ctx.state.agenda_cursor == idx) open_agenda_editor(ctx, item_id);
                    else ctx.state.agenda_cursor = idx;
                    break;
                }
            }
        }
    } else if (ctx.state.active_tab == MainTab::Notes) {
        if (ctx.state.notes_editing) {
            const NoteRef& ref = ctx.state.active_note;
            NoteDocument* doc = ctx.state.find_note(ref.slug, ref.scope);
            int cnt = doc ? static_cast<int>(doc->blocks.size()) : 0;

            if ((in.repeat & KEY_DDOWN) && ctx.state.block_cursor + 1 < cnt) { ++ctx.state.block_cursor; audio::play_tick(ctx.state.config.sound_enabled); }
            if ((in.repeat & KEY_DUP)   && ctx.state.block_cursor > 0)       { --ctx.state.block_cursor; audio::play_tick(ctx.state.config.sound_enabled); }
            if ((in.down & KEY_DLEFT) && doc && cnt > 0) {
                uint32_t bid = doc->blocks[static_cast<size_t>(ctx.state.block_cursor)].id;
                if (ctx.state.move_note_block(ref.slug, ref.scope, bid, -1) && ctx.state.block_cursor > 0) { --ctx.state.block_cursor; audio::play_tick(ctx.state.config.sound_enabled); save_if_dirty(ctx); }
            }
            if ((in.down & KEY_DRIGHT) && doc && cnt > 0) {
                uint32_t bid = doc->blocks[static_cast<size_t>(ctx.state.block_cursor)].id;
                if (ctx.state.move_note_block(ref.slug, ref.scope, bid, 1)) { ++ctx.state.block_cursor; audio::play_tick(ctx.state.config.sound_enabled); save_if_dirty(ctx); }
            }
            if ((in.down & KEY_A) && doc && cnt > 0) {
                const auto& blk = doc->blocks[static_cast<size_t>(ctx.state.block_cursor)];
                audio::play_tick(ctx.state.config.sound_enabled);
                if (blk.kind == BlockKind::Checklist) { ctx.state.toggle_note_checklist(ref.slug, ref.scope, blk.id); save_if_dirty(ctx); }
                else if (blk.kind != BlockKind::Divider) {
                    std::string edited;
                    if (input::swkbd_prompt("Bloğu düzenle", blk.text, edited, 240)) { ctx.state.edit_note_block(ref.slug, ref.scope, blk.id, edited); save_if_dirty(ctx); }
                }
            }
            if ((in.down & KEY_Y) && doc && cnt > 0) {
                ctx.action_block_id = doc->blocks[static_cast<size_t>(ctx.state.block_cursor)].id;
                ctx.modal = UiModal::BlockActions;
                ctx.modal_cursor = 0;
                audio::play_tick(ctx.state.config.sound_enabled);
                return;
            }
            if (in.touch_up) {
                Rect r_back{8, 30, 56, 20};
                Rect r_meta{210, 30, 48, 20};
                Rect r_addb{262, 30, 50, 20};
                if (r_back.contains(in.last_tx, in.last_ty)) { ctx.state.notes_editing = false; ctx.state.top_scroll_y = 0.0f; audio::play_tick(ctx.state.config.sound_enabled); rebuild_today_rows(ctx); return; }
                if (r_meta.contains(in.last_tx, in.last_ty)) { audio::play_tick(ctx.state.config.sound_enabled); open_note_meta_modal(ctx, false, ref); return; }
                if (r_addb.contains(in.last_tx, in.last_ty)) { audio::play_tick(ctx.state.config.sound_enabled); ctx.modal = UiModal::BlockPicker; ctx.modal_cursor = 2; return; }
                for (int vis = 0; vis < kSubVisRows; ++vis) {
                    int idx = ctx.state.block_scroll + vis;
                    if (!doc || idx >= cnt) break;
                    Rect rr{8, kSubListY + vis * kRowStep, 304, kRowH};
                    if (rr.contains(in.last_tx, in.last_ty)) {
                        ctx.state.block_cursor = idx;
                        const auto& blk = doc->blocks[static_cast<size_t>(idx)];
                        audio::play_tick(ctx.state.config.sound_enabled);
                        if (in.last_tx >= 282) { ctx.action_block_id = blk.id; ctx.modal = UiModal::BlockActions; ctx.modal_cursor = 0; }
                        else if (blk.kind == BlockKind::Checklist && in.last_tx < 42) { ctx.state.toggle_note_checklist(ref.slug, ref.scope, blk.id); save_if_dirty(ctx); }
                        else if (blk.kind != BlockKind::Divider) {
                            std::string edited;
                            if (input::swkbd_prompt("Bloğu düzenle", blk.text, edited, 240)) { ctx.state.edit_note_block(ref.slug, ref.scope, blk.id, edited); save_if_dirty(ctx); }
                        }
                        break;
                    }
                }
            }
        } else {
            auto list = ctx.state.filtered_notes(ctx.state.notes_filter, ctx.state.notes_tag_filter, ctx.state.notes_folder_filter);
            int cnt = static_cast<int>(list.size());
            if ((in.repeat & KEY_DDOWN) && ctx.state.notes_cursor + 1 < cnt) { ++ctx.state.notes_cursor; ctx.state.top_scroll_y = 0.0f; audio::play_tick(ctx.state.config.sound_enabled); }
            if ((in.repeat & KEY_DUP)   && ctx.state.notes_cursor > 0)       { --ctx.state.notes_cursor; ctx.state.top_scroll_y = 0.0f; audio::play_tick(ctx.state.config.sound_enabled); }
            if (in.down & KEY_A) {
                audio::play_tick(ctx.state.config.sound_enabled);
                if (cnt > 0) open_note_in_editor(ctx, list[static_cast<size_t>(ctx.state.notes_cursor)]);
                else if (ctx.state.notes_filter == NotesFilterMode::Daily) { NoteDocument& dn = ctx.state.ensure_daily_note(ctx.state.selected_date); save_if_dirty(ctx); open_note_in_editor(ctx, NoteRef{dn.slug, NoteScope::Daily}); }
                else if (ctx.state.notes_filter == NotesFilterMode::Inbox) { ctx.state.ensure_inbox_note(); save_if_dirty(ctx); open_note_in_editor(ctx, NoteRef{"inbox", NoteScope::Inbox}); }
                else open_note_meta_modal(ctx, true);
                return;
            }
            if ((in.down & KEY_Y) && cnt > 0) {
                const NoteRef& ref = list[static_cast<size_t>(ctx.state.notes_cursor)];
                audio::play_tick(ctx.state.config.sound_enabled);
                ctx.state.toggle_note_pin(ref.slug, ref.scope);
                save_if_dirty(ctx);
            }
            if (in.touch_up) {
                Rect r_d{8, 30, 56, 20};
                Rect r_a{66, 30, 50, 20};
                Rect r_i{118, 30, 56, 20};
                Rect r_f{178, 30, 72, 20};
                Rect r_n{254, 30, 58, 20};
                if (r_d.contains(in.last_tx, in.last_ty)) { ctx.state.notes_filter = NotesFilterMode::Daily; ctx.state.notes_cursor = 0; ctx.state.notes_scroll = 0; ctx.state.top_scroll_y = 0.0f; audio::play_tick(ctx.state.config.sound_enabled); rebuild_today_rows(ctx); return; }
                if (r_a.contains(in.last_tx, in.last_ty)) { ctx.state.notes_filter = NotesFilterMode::All;   ctx.state.notes_cursor = 0; ctx.state.notes_scroll = 0; ctx.state.top_scroll_y = 0.0f; audio::play_tick(ctx.state.config.sound_enabled); rebuild_today_rows(ctx); return; }
                if (r_i.contains(in.last_tx, in.last_ty)) { ctx.state.notes_filter = NotesFilterMode::Inbox; ctx.state.ensure_inbox_note(); save_if_dirty(ctx); ctx.state.notes_cursor = 0; ctx.state.notes_scroll = 0; ctx.state.top_scroll_y = 0.0f; audio::play_tick(ctx.state.config.sound_enabled); rebuild_today_rows(ctx); return; }
                if (r_f.contains(in.last_tx, in.last_ty)) {
                    auto tags = ctx.state.collect_all_note_tags();
                    auto folders = ctx.state.collect_all_note_folders();
                    audio::play_tick(ctx.state.config.sound_enabled);
                    if (ctx.state.notes_tag_filter.empty() && ctx.state.notes_folder_filter.empty()) {
                        if (!tags.empty()) ctx.state.notes_tag_filter = tags[0];
                        else if (!folders.empty()) ctx.state.notes_folder_filter = folders[0];
                        else ctx.state.show_toast("Henüz etiket veya klasör yok.");
                    } else if (!ctx.state.notes_tag_filter.empty()) {
                        auto it = std::find(tags.begin(), tags.end(), ctx.state.notes_tag_filter);
                        if (it != tags.end() && std::next(it) != tags.end()) ctx.state.notes_tag_filter = *std::next(it);
                        else { ctx.state.notes_tag_filter.clear(); if (!folders.empty()) ctx.state.notes_folder_filter = folders[0]; }
                    } else {
                        auto it = std::find(folders.begin(), folders.end(), ctx.state.notes_folder_filter);
                        if (it != folders.end() && std::next(it) != folders.end()) ctx.state.notes_folder_filter = *std::next(it);
                        else ctx.state.notes_folder_filter.clear();
                    }
                    ctx.state.notes_cursor = 0; ctx.state.notes_scroll = 0;
                    rebuild_today_rows(ctx);
                    return;
                }
                if (r_n.contains(in.last_tx, in.last_ty)) { audio::play_tick(ctx.state.config.sound_enabled); open_note_meta_modal(ctx, true); return; }
                for (int vis = 0; vis < kSubVisRows; ++vis) {
                    int idx = ctx.state.notes_scroll + vis;
                    if (idx >= cnt) break;
                    Rect rr{8, kSubListY + vis * kRowStep, 304, kRowH};
                    if (rr.contains(in.last_tx, in.last_ty)) {
                        audio::play_tick(ctx.state.config.sound_enabled);
                        if (ctx.state.notes_cursor == idx) open_note_in_editor(ctx, list[static_cast<size_t>(idx)]);
                        else { ctx.state.notes_cursor = idx; ctx.state.top_scroll_y = 0.0f; }
                        break;
                    }
                }
            }
        }
    } else if (ctx.state.active_tab == MainTab::Analysis) {
        auto hids = active_habit_ids(ctx.state);
        int cnt = static_cast<int>(hids.size());

        if ((in.repeat & KEY_DDOWN) && ctx.state.analysis_cursor + 1 < cnt) { ++ctx.state.analysis_cursor; audio::play_tick(ctx.state.config.sound_enabled); }
        if ((in.repeat & KEY_DUP)   && ctx.state.analysis_cursor > 0)       { --ctx.state.analysis_cursor; audio::play_tick(ctx.state.config.sound_enabled); }
        if (in.down & KEY_DLEFT)  { int v = (static_cast<int>(ctx.state.analysis_view) + 2) % 3; ctx.state.analysis_view = static_cast<AnalysisSubView>(v); audio::play_tick(ctx.state.config.sound_enabled); }
        if (in.down & KEY_DRIGHT) { int v = (static_cast<int>(ctx.state.analysis_view) + 1) % 3; ctx.state.analysis_view = static_cast<AnalysisSubView>(v); audio::play_tick(ctx.state.config.sound_enabled); }

        if ((in.down & KEY_A) && cnt > 0) {
            audio::play_tick(ctx.state.config.sound_enabled);
            open_habit_editor(ctx, hids[static_cast<size_t>(ctx.state.analysis_cursor)]);
            return;
        }
        if (in.down & KEY_Y) {
            audio::play_tick(ctx.state.config.sound_enabled);
            if (cnt > 0) open_focus_timer(ctx, FocusLinkKind::Habit, hids[static_cast<size_t>(ctx.state.analysis_cursor)]);
            else open_focus_timer(ctx, FocusLinkKind::Free, 0);
            return;
        }

        if (in.touch_up) {
            Rect r_16{8, 30, 52, 20};
            Rect r_30{62, 30, 44, 20};
            Rect r_wd{108, 30, 56, 20};
            Rect r_fc{198, 30, 52, 20};
            Rect r_ed{254, 30, 58, 20};

            if (r_16.contains(in.last_tx, in.last_ty)) { ctx.state.analysis_view = AnalysisSubView::Grid16w;     audio::play_tick(ctx.state.config.sound_enabled); return; }
            if (r_30.contains(in.last_tx, in.last_ty)) { ctx.state.analysis_view = AnalysisSubView::Trend30d;    audio::play_tick(ctx.state.config.sound_enabled); return; }
            if (r_wd.contains(in.last_tx, in.last_ty)) { ctx.state.analysis_view = AnalysisSubView::WeekdayCorr; audio::play_tick(ctx.state.config.sound_enabled); return; }
            if (r_fc.contains(in.last_tx, in.last_ty)) {
                audio::play_tick(ctx.state.config.sound_enabled);
                if (cnt > 0) open_focus_timer(ctx, FocusLinkKind::Habit, hids[static_cast<size_t>(ctx.state.analysis_cursor)]);
                else open_focus_timer(ctx, FocusLinkKind::Free, 0);
                return;
            }
            if (r_ed.contains(in.last_tx, in.last_ty)) {
                audio::play_tick(ctx.state.config.sound_enabled);
                open_habit_editor(ctx, (cnt > 0) ? hids[static_cast<size_t>(ctx.state.analysis_cursor)] : 0);
                return;
            }
            for (int vis = 0; vis < kSubVisRows; ++vis) {
                int idx = ctx.state.analysis_scroll + vis;
                if (idx >= cnt) break;
                Rect rr{8, kSubListY + vis * kRowStep, 304, kRowH};
                if (rr.contains(in.last_tx, in.last_ty)) {
                    audio::play_tick(ctx.state.config.sound_enabled);
                    if (ctx.state.analysis_cursor == idx) open_habit_editor(ctx, hids[static_cast<size_t>(idx)]);
                    else ctx.state.analysis_cursor = idx;
                    break;
                }
            }
        }
    }

    rebuild_today_rows(ctx);
}

void render_bottom(const UiContext& ctx) {
    ThemeTokens t = theme::make_tokens(ctx.state.config.theme, ctx.state.config.primary_accent);

    if (ctx.modal == UiModal::GlobalSearch)  { render_global_search_modal(ctx, t);  return; }
    if (ctx.modal == UiModal::BackupRestore) { render_backup_restore_modal(ctx, t); return; }
    if (ctx.modal == UiModal::FocusTimer)    { render_focus_timer_modal(ctx, t);    return; }
    if (ctx.modal == UiModal::HabitEditor)  { render_habit_editor_modal(ctx, t);  return; }
    if (ctx.modal == UiModal::AddMenu)      { render_add_modal(ctx, t);           return; }
    if (ctx.modal == UiModal::Settings)     { render_settings_modal(ctx, t);      return; }
    if (ctx.modal == UiModal::AgendaEditor) { render_agenda_editor_modal(ctx, t); return; }
    if (ctx.modal == UiModal::Rollover)     { render_rollover_modal(ctx, t);      return; }
    if (ctx.modal == UiModal::BlockPicker)  { render_block_picker_modal(ctx, t);  return; }
    if (ctx.modal == UiModal::BlockActions) { render_block_actions_modal(ctx, t); return; }
    if (ctx.modal == UiModal::NoteMeta)     { render_note_meta_modal(ctx, t);     return; }

    ui::fill_rect(0, 0, theme::kBottomWidth, theme::kBottomHeight, t.bg);
    render_header(ctx, t);

    switch (ctx.state.active_tab) {
        case MainTab::Today:    render_today_tab(ctx, t);    break;
        case MainTab::Agenda:   render_agenda_tab(ctx, t);   break;
        case MainTab::Notes:    render_notes_tab(ctx, t);    break;
        case MainTab::Analysis: render_analysis_tab(ctx, t); break;
    }

    render_tab_bar(ctx, t);

    if (ctx.state.toast_frames > 0 && !ctx.state.last_toast.empty()) {
        float tw = font::measure_width(ctx.state.last_toast.c_str(), 0.62f, true) + 20.0f;
        if (tw > 296.0f) tw = 296.0f;
        int w = static_cast<int>(tw);
        int x = (theme::kBottomWidth - w) / 2;
        ui::outline_rect(x, 180, w, 22, t.accent, t.surface);
        font::draw_line(ctx.state.last_toast.c_str(), 160.0f, 185.0f, 0.62f, true, t.text_primary, font::Align::Center, static_cast<float>(w - 12));
    }
}

} // namespace app_ui
} // namespace habit3ds
