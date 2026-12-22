#pragma once

#include "analytics.hpp"
#include "calendar.hpp"
#include "markdown.hpp"
#include "models.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace habit3ds {

inline constexpr size_t kMaxUndoSteps = 32;

enum class AgendaCalendarView : uint8_t {
    Month = 0,
    Week  = 1
};

enum class AnalysisSubView : uint8_t {
    Grid16w     = 0,
    Trend30d    = 1,
    WeekdayCorr = 2
};

enum class NotesFilterMode : uint8_t {
    Daily = 0, // Günlük Notlar arşivi
    All   = 1, // Tüm notlar (Sabitlenenler en üstte)
    Inbox = 2  // Gelen Kutusu (notes/inbox.md)
};

struct NoteRef {
    std::string slug;
    NoteScope   scope = NoteScope::Standalone;

    bool operator==(const NoteRef& o) const noexcept {
        return scope == o.scope && slug == o.slug;
    }
};

struct DayAgendaStats {
    uint16_t open_tasks     = 0;
    uint16_t open_timed     = 0;
    uint16_t high_prio_open = 0;
    uint16_t done_count     = 0;
};

struct StateSnapshot {
    std::vector<Habit>        habits;
    std::vector<HabitLog>     logs;
    std::vector<AgendaItem>   agenda;
    std::vector<NoteDocument> notes;
    std::string               action_label;
};

struct AppState {
    AppConfig                 config{};
    std::vector<Habit>        habits;
    std::vector<HabitLog>     logs;
    std::vector<AgendaItem>   agenda;
    std::vector<NoteDocument> notes;

    uint32_t next_habit_id  = 1;
    uint32_t next_agenda_id = 1;
    uint32_t next_block_id  = 1;

    Date               today{2026, 12, 22};
    Date               selected_date{2026, 12, 22};
    MainTab            active_tab  = MainTab::Today;
    TopViewMode        top_mode    = TopViewMode::Heatmap;
    AgendaCalendarView agenda_view   = AgendaCalendarView::Month;
    AnalysisSubView    analysis_view = AnalysisSubView::Grid16w;

    // Notes vault navigation state
    NotesFilterMode notes_filter = NotesFilterMode::Daily;
    std::string     notes_tag_filter;    // Empty = all tags
    std::string     notes_folder_filter; // Empty = all folders
    bool            notes_editing = false;
    NoteRef         active_note{};

    // Navigation & selection cursors
    int   today_cursor      = 0;
    int   today_scroll      = 0;
    int   agenda_cursor     = 0;
    int   agenda_scroll     = 0;
    int   notes_cursor      = 0;
    int   notes_scroll      = 0;
    int   block_cursor      = 0;
    int   block_scroll      = 0;
    int   analysis_cursor   = 0;
    int   analysis_scroll   = 0;
    float top_scroll_y      = 0.0f;

    // Feedback & persistence state
    bool        data_dirty    = false;
    bool        config_dirty  = false;
    std::string last_toast;
    uint32_t    toast_frames  = 0;
    std::vector<NoteRef> dirty_notes;
    std::vector<NoteRef> deleted_notes;

    std::vector<StateSnapshot> undo_stack;

    void push_undo(const std::string& label) {
        if (undo_stack.size() >= kMaxUndoSteps) {
            undo_stack.erase(undo_stack.begin());
        }
        undo_stack.push_back(StateSnapshot{habits, logs, agenda, notes, label});
    }

    bool undo() {
        if (undo_stack.empty()) return false;
        StateSnapshot snap = std::move(undo_stack.back());
        undo_stack.pop_back();
        habits = std::move(snap.habits);
        logs   = std::move(snap.logs);
        agenda = std::move(snap.agenda);
        notes  = std::move(snap.notes);
        data_dirty = true;
        dirty_notes.clear();
        for (const auto& n : notes) {
            NoteRef ref{n.slug, n.scope};
            dirty_notes.push_back(ref);
            // If a previously deleted note was restored via undo, cancel its pending deletion
            deleted_notes.erase(std::remove(deleted_notes.begin(), deleted_notes.end(), ref), deleted_notes.end());
        }
        show_toast("Son işlem geri alındı.");
        return true;
    }

    void show_toast(const std::string& msg) {
        last_toast = msg;
        toast_frames = 120;
    }

    void mark_note_dirty(const std::string& slug, NoteScope scope) {
        NoteRef ref{slug, scope};
        if (std::find(dirty_notes.begin(), dirty_notes.end(), ref) == dirty_notes.end()) {
            dirty_notes.push_back(ref);
        }
        deleted_notes.erase(std::remove(deleted_notes.begin(), deleted_notes.end(), ref), deleted_notes.end());
    }

    // ---- Habit Operations ----
    uint32_t add_habit(
        const std::string& name,
        HabitKind kind,
        ScheduleKind sched,
        uint8_t weekday_mask,
        uint8_t weekly_quota,
        uint8_t accent_index,
        int32_t target_x10,
        int32_t step_x10,
        const std::string& unit
    ) {
        if (name.empty()) return 0;
        push_undo("Alışkanlık ekle");
        Habit h{};
        h.id           = next_habit_id++;
        h.name         = name;
        h.kind         = kind;
        h.schedule     = sched;
        h.weekday_mask = weekday_mask ? weekday_mask : kDaysAll;
        h.weekly_quota = (weekly_quota >= 1 && weekly_quota <= 7) ? weekly_quota : 7;
        h.accent_index = accent_index % 8u;
        h.target_x10   = target_x10 > 0 ? target_x10 : 10;
        h.step_x10     = step_x10 > 0 ? step_x10 : 10;
        h.unit         = unit;
        h.created_date = selected_date;
        h.sort_order   = static_cast<uint16_t>(habits.size());
        habits.push_back(std::move(h));
        data_dirty = true;
        return habits.back().id;
    }

    Habit* find_habit(uint32_t id) noexcept {
        for (auto& h : habits) if (h.id == id) return &h;
        return nullptr;
    }

    HabitLog& get_or_create_log(uint32_t habit_id, Date d) {
        for (auto& l : logs) {
            if (l.habit_id == habit_id && l.date == d) return l;
        }
        logs.push_back(HabitLog{habit_id, d, HabitEntryStatus::None, 0});
        return logs.back();
    }

    void trigger_habit_primary(uint32_t habit_id, Date d) {
        Habit* h = find_habit(habit_id);
        if (!h) return;
        push_undo("Alışkanlık güncelle");
        HabitLog& lg = get_or_create_log(habit_id, d);

        if (h->kind == HabitKind::Quant) {
            if (lg.status == HabitEntryStatus::Skipped) {
                lg.status = HabitEntryStatus::None;
                lg.value_x10 = 0;
            }
            lg.value_x10 += h->step_x10;
            lg.status = (lg.value_x10 >= h->target_x10) ? HabitEntryStatus::Completed : HabitEntryStatus::None;
        } else {
            if (lg.status == HabitEntryStatus::Completed) {
                lg.status = HabitEntryStatus::None;
                lg.value_x10 = 0;
            } else {
                lg.status = HabitEntryStatus::Completed;
                lg.value_x10 = h->target_x10;
            }
        }
        data_dirty = true;
    }

    bool edit_habit(
        uint32_t habit_id,
        const std::string& name,
        HabitKind kind,
        ScheduleKind sched,
        uint8_t weekday_mask,
        uint8_t weekly_quota,
        uint8_t accent_index,
        int32_t target_x10,
        int32_t step_x10,
        const std::string& unit
    ) {
        if (name.empty() || !find_habit(habit_id)) return false;
        push_undo("Alışkanlık düzenle");
        Habit* h = find_habit(habit_id);
        h->name         = name;
        h->kind         = kind;
        h->schedule     = sched;
        h->weekday_mask = weekday_mask ? weekday_mask : kDaysAll;
        h->weekly_quota = (weekly_quota >= 1 && weekly_quota <= 7) ? weekly_quota : 7;
        h->accent_index = accent_index % 8u;
        h->target_x10   = target_x10 > 0 ? target_x10 : 10;
        h->step_x10     = step_x10 > 0 ? step_x10 : 10;
        h->unit         = unit;
        data_dirty = true;
        return true;
    }

    void trigger_habit_secondary(uint32_t habit_id, Date d) {
        Habit* h = find_habit(habit_id);
        if (!h) return;
        push_undo("Alışkanlık ikincil");
        HabitLog& lg = get_or_create_log(habit_id, d);

        if (h->kind == HabitKind::Quant && lg.value_x10 > 0) {
            lg.value_x10 -= h->step_x10;
            if (lg.value_x10 < 0) lg.value_x10 = 0;
            lg.status = (lg.value_x10 >= h->target_x10) ? HabitEntryStatus::Completed : HabitEntryStatus::None;
        } else if (h->kind == HabitKind::Avoidance) {
            // Honest avoidance cycle: None/Completed -> Failed (İhlal) -> Skipped (İzin) -> None
            if (lg.status == HabitEntryStatus::Failed) {
                lg.status = HabitEntryStatus::Skipped;
                lg.value_x10 = 0;
            } else if (lg.status == HabitEntryStatus::Skipped) {
                lg.status = HabitEntryStatus::None;
                lg.value_x10 = 0;
            } else {
                lg.status = HabitEntryStatus::Failed;
                lg.value_x10 = 0;
            }
        } else {
            if (lg.status == HabitEntryStatus::Skipped) {
                lg.status = HabitEntryStatus::None;
            } else {
                lg.status = HabitEntryStatus::Skipped;
                lg.value_x10 = 0;
            }
        }
        data_dirty = true;
    }

    // Auto-log elapsed focus minutes from the built-in Focus Timer
    bool log_habit_minutes(uint32_t habit_id, Date d, uint32_t minutes) {
        Habit* h = find_habit(habit_id);
        if (!h || minutes == 0) return false;
        push_undo("Odak kaydı");
        HabitLog& lg = get_or_create_log(habit_id, d);

        if (h->kind == HabitKind::Quant) {
            if (lg.status == HabitEntryStatus::Skipped) {
                lg.status = HabitEntryStatus::None;
                lg.value_x10 = 0;
            }
            // Support both minute ("dk") and hour ("sa" / "saat") units seamlessly
            int32_t delta_x10 = static_cast<int32_t>(minutes) * 10;
            if (h->unit == "sa" || h->unit == "saat" || h->unit == "h") {
                delta_x10 = static_cast<int32_t>((minutes * 10u + 30u) / 60u);
                if (delta_x10 < 1) delta_x10 = 1;
            }
            lg.value_x10 += delta_x10;
            lg.status = (lg.value_x10 >= h->target_x10) ? HabitEntryStatus::Completed : HabitEntryStatus::None;
        } else {
            lg.status = HabitEntryStatus::Completed;
            lg.value_x10 = h->target_x10;
        }
        data_dirty = true;
        return true;
    }

    void archive_habit(uint32_t habit_id) {
        Habit* h = find_habit(habit_id);
        if (!h) return;
        push_undo("Alışkanlık arşivle");
        h->archived = true;
        data_dirty = true;
    }

    // ---- Agenda Operations ----
    uint32_t add_agenda_item(
        const std::string& title,
        Date d,
        std::optional<TimeOfDay> start_time = std::nullopt,
        uint16_t duration_min = 0,
        Priority priority = Priority::Normal,
        Recurrence recur = Recurrence::None,
        const std::string& category = ""
    ) {
        if (title.empty()) return 0;
        push_undo("Görev ekle");
        AgendaItem it{};
        it.id           = next_agenda_id++;
        it.title        = title;
        it.date         = d;
        it.start_time   = start_time;
        it.duration_min = start_time.has_value() ? duration_min : 0;
        it.priority     = priority;
        it.recurrence   = recur;
        it.category     = category;
        agenda.push_back(std::move(it));
        data_dirty = true;
        return agenda.back().id;
    }

    bool edit_agenda_item(
        uint32_t id,
        const std::string& title,
        Date d,
        std::optional<TimeOfDay> start_time,
        uint16_t duration_min,
        Priority priority,
        Recurrence recur,
        const std::string& category
    ) {
        if (title.empty() || !find_agenda_item(id)) return false;
        push_undo("Görev düzenle");
        AgendaItem* it = find_agenda_item(id);
        it->title        = title;
        it->date         = d;
        it->start_time   = start_time;
        it->duration_min = start_time.has_value() ? duration_min : 0;
        it->priority     = priority;
        it->recurrence   = recur;
        it->category     = category;
        data_dirty = true;
        return true;
    }

    AgendaItem* find_agenda_item(uint32_t id) noexcept {
        for (auto& it : agenda) if (it.id == id) return &it;
        return nullptr;
    }

    const AgendaItem* find_agenda_item(uint32_t id) const noexcept {
        for (const auto& it : agenda) if (it.id == id) return &it;
        return nullptr;
    }

    void toggle_agenda_done(uint32_t id) {
        if (!find_agenda_item(id)) return;
        push_undo("Görev durumu");
        AgendaItem* it = find_agenda_item(id);
        if (it->status == AgendaStatus::Completed) {
            it->status = AgendaStatus::Pending;
        } else {
            it->status = AgendaStatus::Completed;
            if (it->recurrence != Recurrence::None) {
                Date next_d = it->date;
                if (it->recurrence == Recurrence::Daily)        next_d = calendar::add_days(it->date, 1);
                else if (it->recurrence == Recurrence::Weekly)  next_d = calendar::add_days(it->date, 7);
                else if (it->recurrence == Recurrence::Monthly) next_d = calendar::add_months(it->date, 1);

                bool exists = false;
                for (const auto& other : agenda) {
                    if (other.title == it->title && other.date == next_d && other.status != AgendaStatus::Cancelled) {
                        exists = true;
                        break;
                    }
                }
                if (!exists) {
                    AgendaItem nxt = *it;
                    nxt.id = next_agenda_id++;
                    nxt.date = next_d;
                    nxt.status = AgendaStatus::Pending;
                    nxt.rollover_count = 0;
                    agenda.push_back(std::move(nxt));
                }
            }
        }
        data_dirty = true;
    }

    bool reschedule_agenda_item(uint32_t id, Date new_date) {
        if (!find_agenda_item(id)) return false;
        push_undo("Tarihi değiştir");
        AgendaItem* it = find_agenda_item(id);
        if (new_date > it->date) ++it->rollover_count;
        it->date = new_date;
        if (it->status == AgendaStatus::Cancelled) it->status = AgendaStatus::Pending;
        data_dirty = true;
        return true;
    }

    void defer_agenda_to_tomorrow(uint32_t id) {
        const AgendaItem* cur = find_agenda_item(id);
        if (!cur) return;
        Date base = (cur->date < today) ? today : cur->date;
        reschedule_agenda_item(id, calendar::add_days(base, 1));
        show_toast("Yarına aktarıldı.");
    }

    bool cancel_agenda_item(uint32_t id) {
        if (!find_agenda_item(id)) return false;
        push_undo("Görevi iptal et");
        find_agenda_item(id)->status = AgendaStatus::Cancelled;
        data_dirty = true;
        show_toast("Görev iptal edildi.");
        return true;
    }

    uint32_t rollover_overdue_to_today() {
        uint32_t moved = 0;
        for (const auto& it : agenda) {
            if (it.date < today && it.status == AgendaStatus::Pending) ++moved;
        }
        if (moved == 0) return 0;
        push_undo("Dünden kalanları al");
        for (auto& it : agenda) {
            if (it.date < today && it.status == AgendaStatus::Pending) {
                it.date = today;
                ++it.rollover_count;
            }
        }
        data_dirty = true;
        show_toast(std::to_string(moved) + " görev bugüne alındı.");
        return moved;
    }

    std::vector<uint32_t> overdue_agenda_items() const {
        std::vector<uint32_t> ids;
        for (const auto& it : agenda) {
            if (it.date < today && it.status == AgendaStatus::Pending) ids.push_back(it.id);
        }
        std::sort(ids.begin(), ids.end(), [&](uint32_t a, uint32_t b) {
            const AgendaItem* ia = find_agenda_item(a);
            const AgendaItem* ib = find_agenda_item(b);
            if (!ia || !ib) return a < b;
            if (ia->priority != ib->priority) return ia->priority == Priority::High;
            if (ia->date != ib->date) return ia->date < ib->date;
            return ia->id < ib->id;
        });
        return ids;
    }

    std::vector<uint32_t> upcoming_agenda_items(Date from_date, int window_days = 14) const {
        Date limit = calendar::add_days(from_date, window_days);
        std::vector<uint32_t> ids;
        for (const auto& it : agenda) {
            if (it.status == AgendaStatus::Pending && it.date > from_date && it.date <= limit) {
                ids.push_back(it.id);
            }
        }
        std::sort(ids.begin(), ids.end(), [&](uint32_t a, uint32_t b) {
            const AgendaItem* ia = find_agenda_item(a);
            const AgendaItem* ib = find_agenda_item(b);
            if (!ia || !ib) return a < b;
            if (ia->date != ib->date) return ia->date < ib->date;
            if (ia->is_time_blocked() != ib->is_time_blocked()) return ia->is_time_blocked();
            if (ia->is_time_blocked() && ib->is_time_blocked() && *ia->start_time != *ib->start_time) {
                return *ia->start_time < *ib->start_time;
            }
            if (ia->priority != ib->priority) return ia->priority == Priority::High;
            return ia->id < ib->id;
        });
        return ids;
    }

    DayAgendaStats day_agenda_stats(Date d) const noexcept {
        DayAgendaStats s{};
        for (const auto& it : agenda) {
            if (it.date != d || it.status == AgendaStatus::Cancelled) continue;
            if (it.status == AgendaStatus::Completed) {
                ++s.done_count;
            } else {
                if (it.is_time_blocked()) ++s.open_timed;
                else ++s.open_tasks;
                if (it.priority == Priority::High) ++s.high_prio_open;
            }
        }
        return s;
    }

    // ---- Notes Vault Operations (v3.0 Complete Block-Based Engine) ----
    NoteDocument* find_note(const std::string& slug, NoteScope scope) noexcept {
        for (auto& n : notes) {
            if (n.slug == slug && n.scope == scope) return &n;
        }
        return nullptr;
    }

    const NoteDocument* find_note(const std::string& slug, NoteScope scope) const noexcept {
        for (const auto& n : notes) {
            if (n.slug == slug && n.scope == scope) return &n;
        }
        return nullptr;
    }

    NoteDocument& ensure_daily_note(Date d) {
        std::string slug = calendar::format_iso(d);
        if (auto* existing = find_note(slug, NoteScope::Daily)) return *existing;
        NoteDocument doc{};
        doc.slug = slug;
        doc.title = slug;
        doc.scope = NoteScope::Daily;
        doc.linked_date = d;
        notes.push_back(std::move(doc));
        mark_note_dirty(slug, NoteScope::Daily);
        return notes.back();
    }

    NoteDocument& ensure_inbox_note() {
        if (auto* existing = find_note("inbox", NoteScope::Inbox)) return *existing;
        NoteDocument doc{};
        doc.slug = "inbox";
        doc.title = "Gelen Kutusu";
        doc.scope = NoteScope::Inbox;
        notes.push_back(std::move(doc));
        mark_note_dirty("inbox", NoteScope::Inbox);
        return notes.back();
    }

    std::string create_standalone_note(
        const std::string& title,
        const std::string& folder = "",
        const std::vector<std::string>& tags = {}
    ) {
        if (title.empty()) return "";
        push_undo("Not oluştur");
        std::string base = markdown::slugify_turkish(title);
        if (base == "inbox") base = "inbox-not";
        std::string slug = base;
        int suffix = 2;
        while (find_note(slug, NoteScope::Standalone) != nullptr) {
            slug = base + "-" + std::to_string(suffix++);
        }
        NoteDocument doc{};
        doc.slug        = slug;
        doc.title       = title;
        doc.scope       = NoteScope::Standalone;
        doc.linked_date = today;
        doc.folder      = folder;
        doc.tags        = tags;
        notes.push_back(std::move(doc));
        mark_note_dirty(slug, NoteScope::Standalone);
        data_dirty = true;
        return slug;
    }

    bool update_note_meta(
        const std::string& slug,
        NoteScope scope,
        const std::string& new_title,
        const std::string& new_folder,
        const std::vector<std::string>& new_tags,
        bool pinned
    ) {
        if (!find_note(slug, scope)) return false;
        push_undo("Not bilgileri");
        NoteDocument* doc = find_note(slug, scope);
        if (!new_title.empty()) doc->title = new_title;
        doc->folder = new_folder;
        doc->tags   = new_tags;
        doc->pinned = pinned;
        mark_note_dirty(slug, scope);
        data_dirty = true;
        return true;
    }

    bool toggle_note_pin(const std::string& slug, NoteScope scope) {
        if (!find_note(slug, scope)) return false;
        push_undo("Sabitleme");
        NoteDocument* doc = find_note(slug, scope);
        doc->pinned = !doc->pinned;
        mark_note_dirty(slug, scope);
        data_dirty = true;
        show_toast(doc->pinned ? "Not sabitlendi." : "Sabitleme kaldırıldı.");
        return true;
    }

    bool delete_note(const std::string& slug, NoteScope scope) {
        if (scope == NoteScope::Inbox) return false; // Inbox container persists
        auto it = std::find_if(notes.begin(), notes.end(), [&](const NoteDocument& n) {
            return n.slug == slug && n.scope == scope;
        });
        if (it == notes.end()) return false;
        push_undo("Not sil");
        notes.erase(std::find_if(notes.begin(), notes.end(), [&](const NoteDocument& n) {
            return n.slug == slug && n.scope == scope;
        }));
        NoteRef ref{slug, scope};
        dirty_notes.erase(std::remove(dirty_notes.begin(), dirty_notes.end(), ref), dirty_notes.end());
        if (std::find(deleted_notes.begin(), deleted_notes.end(), ref) == deleted_notes.end()) {
            deleted_notes.push_back(ref);
        }
        data_dirty = true;
        show_toast("Not silindi.");
        return true;
    }

    uint32_t append_note_block(const std::string& slug, NoteScope scope, BlockKind kind, const std::string& text) {
        if (kind != BlockKind::Divider && text.empty()) return 0;
        if (!find_note(slug, scope)) return 0;
        push_undo("Blok ekle");
        NoteDocument* doc = find_note(slug, scope);
        uint32_t bid = next_block_id++;
        doc->blocks.push_back(NoteBlock{bid, kind, text, false});
        mark_note_dirty(slug, scope);
        data_dirty = true;
        return bid;
    }

    uint32_t insert_note_block_after(
        const std::string& slug,
        NoteScope scope,
        int after_index,
        BlockKind kind,
        const std::string& text
    ) {
        if (kind != BlockKind::Divider && text.empty()) return 0;
        if (!find_note(slug, scope)) return 0;
        push_undo("Blok ekle");
        NoteDocument* doc = find_note(slug, scope);
        uint32_t bid = next_block_id++;
        NoteBlock blk{bid, kind, text, false};
        if (after_index < 0 || after_index + 1 >= static_cast<int>(doc->blocks.size())) {
            doc->blocks.push_back(std::move(blk));
        } else {
            doc->blocks.insert(doc->blocks.begin() + (after_index + 1), std::move(blk));
        }
        mark_note_dirty(slug, scope);
        data_dirty = true;
        return bid;
    }

    bool edit_note_block(const std::string& slug, NoteScope scope, uint32_t block_id, const std::string& new_text) {
        NoteDocument* chk = find_note(slug, scope);
        if (!chk) return false;
        bool found = false;
        for (const auto& b : chk->blocks) if (b.id == block_id) { found = true; break; }
        if (!found) return false;
        push_undo("Blok düzenle");
        NoteDocument* doc = find_note(slug, scope);
        for (auto& b : doc->blocks) {
            if (b.id == block_id) {
                b.text = new_text;
                break;
            }
        }
        mark_note_dirty(slug, scope);
        data_dirty = true;
        return true;
    }

    bool set_note_block_kind(const std::string& slug, NoteScope scope, uint32_t block_id, BlockKind new_kind) {
        NoteDocument* chk = find_note(slug, scope);
        if (!chk) return false;
        bool found = false;
        for (const auto& b : chk->blocks) if (b.id == block_id) { found = true; break; }
        if (!found) return false;
        push_undo("Blok tipi");
        NoteDocument* doc = find_note(slug, scope);
        for (auto& b : doc->blocks) {
            if (b.id == block_id) {
                b.kind = new_kind;
                if (new_kind == BlockKind::Divider) b.text.clear();
                break;
            }
        }
        mark_note_dirty(slug, scope);
        data_dirty = true;
        return true;
    }

    bool move_note_block(const std::string& slug, NoteScope scope, uint32_t block_id, int delta) {
        if (delta == 0) return false;
        NoteDocument* chk = find_note(slug, scope);
        if (!chk) return false;
        int idx = -1;
        for (size_t i = 0; i < chk->blocks.size(); ++i) {
            if (chk->blocks[i].id == block_id) { idx = static_cast<int>(i); break; }
        }
        int target = idx + delta;
        if (idx < 0 || target < 0 || target >= static_cast<int>(chk->blocks.size())) return false;
        push_undo("Blok taşı");
        NoteDocument* doc = find_note(slug, scope);
        std::swap(doc->blocks[static_cast<size_t>(idx)], doc->blocks[static_cast<size_t>(target)]);
        mark_note_dirty(slug, scope);
        data_dirty = true;
        return true;
    }

    bool delete_note_block(const std::string& slug, NoteScope scope, uint32_t block_id) {
        NoteDocument* chk = find_note(slug, scope);
        if (!chk) return false;
        auto exists = std::any_of(chk->blocks.begin(), chk->blocks.end(), [&](const NoteBlock& b) {
            return b.id == block_id;
        });
        if (!exists) return false;
        push_undo("Blok sil");
        NoteDocument* doc = find_note(slug, scope);
        doc->blocks.erase(std::remove_if(doc->blocks.begin(), doc->blocks.end(), [&](const NoteBlock& b) {
            return b.id == block_id;
        }), doc->blocks.end());
        mark_note_dirty(slug, scope);
        data_dirty = true;
        return true;
    }

    void append_daily_note_block(Date d, BlockKind kind, const std::string& text) {
        if (kind != BlockKind::Divider && text.empty()) return;
        push_undo("Not bloğu ekle");
        NoteDocument& doc = ensure_daily_note(d);
        doc.blocks.push_back(NoteBlock{next_block_id++, kind, text, false});
        mark_note_dirty(doc.slug, NoteScope::Daily);
        data_dirty = true;
    }

    void quick_capture_to_inbox(const std::string& raw_text) {
        std::string trimmed = markdown::trim_copy(raw_text);
        if (trimmed.empty()) return;
        BlockKind bk = BlockKind::Bullet;
        std::string clean = trimmed;
        if (trimmed.rfind("# ", 0) == 0)          { bk = BlockKind::Heading1;  clean = trimmed.substr(2); }
        else if (trimmed.rfind("## ", 0) == 0)    { bk = BlockKind::Heading2;  clean = trimmed.substr(3); }
        else if (trimmed.rfind("- [ ] ", 0) == 0) { bk = BlockKind::Checklist; clean = trimmed.substr(6); }
        else if (trimmed.rfind("- ", 0) == 0)     { bk = BlockKind::Bullet;    clean = trimmed.substr(2); }
        else if (trimmed.rfind("> ", 0) == 0)     { bk = BlockKind::Quote;     clean = trimmed.substr(2); }

        push_undo("Hızlı yakalama");
        NoteDocument& inbox = ensure_inbox_note();
        inbox.blocks.push_back(NoteBlock{next_block_id++, bk, clean, false});
        mark_note_dirty("inbox", NoteScope::Inbox);
        data_dirty = true;
        show_toast("Gelen Kutusuna kaydedildi.");
    }

    bool toggle_note_checklist(const std::string& slug, NoteScope scope, uint32_t block_id) {
        NoteDocument* doc = find_note(slug, scope);
        if (!doc) return false;
        for (auto& b : doc->blocks) {
            if (b.id == block_id && b.kind == BlockKind::Checklist) {
                push_undo("Madde işaretle");
                NoteDocument* d2 = find_note(slug, scope);
                for (auto& b2 : d2->blocks) {
                    if (b2.id == block_id) { b2.checked = !b2.checked; break; }
                }
                mark_note_dirty(slug, scope);
                data_dirty = true;
                return true;
            }
        }
        return false;
    }

    std::vector<NoteRef> filtered_notes(
        NotesFilterMode mode,
        const std::string& tag_filter,
        const std::string& folder_filter
    ) const {
        std::vector<NoteRef> out;
        for (const auto& n : notes) {
            if (mode == NotesFilterMode::Daily && n.scope != NoteScope::Daily) continue;
            if (mode == NotesFilterMode::Inbox && n.scope != NoteScope::Inbox) continue;
            if (!tag_filter.empty()) {
                if (std::find(n.tags.begin(), n.tags.end(), tag_filter) == n.tags.end()) continue;
            }
            if (!folder_filter.empty() && n.folder != folder_filter) continue;
            out.push_back(NoteRef{n.slug, n.scope});
        }
        std::sort(out.begin(), out.end(), [&](const NoteRef& a, const NoteRef& b) {
            const NoteDocument* na = find_note(a.slug, a.scope);
            const NoteDocument* nb = find_note(b.slug, b.scope);
            if (!na || !nb) return a.slug < b.slug;
            if (na->pinned != nb->pinned) return na->pinned; // Pinned always on top
            if (na->scope == NoteScope::Inbox && nb->scope != NoteScope::Inbox) return true;
            if (nb->scope == NoteScope::Inbox && na->scope != NoteScope::Inbox) return false;
            if (na->scope == NoteScope::Daily && nb->scope == NoteScope::Daily) {
                return na->slug > nb->slug; // Newest daily note first
            }
            return na->title < nb->title;
        });
        return out;
    }

    std::vector<std::string> collect_all_note_tags() const {
        std::vector<std::string> tags;
        for (const auto& n : notes) {
            for (const auto& tg : n.tags) {
                if (std::find(tags.begin(), tags.end(), tg) == tags.end()) tags.push_back(tg);
            }
        }
        std::sort(tags.begin(), tags.end());
        return tags;
    }

    std::vector<std::string> collect_all_note_folders() const {
        std::vector<std::string> folders;
        for (const auto& n : notes) {
            if (!n.folder.empty() && std::find(folders.begin(), folders.end(), n.folder) == folders.end()) {
                folders.push_back(n.folder);
            }
        }
        std::sort(folders.begin(), folders.end());
        return folders;
    }

    std::vector<uint32_t> scheduled_habits_for(Date d) const {
        std::vector<uint32_t> ids;
        for (const auto& h : habits) {
            if (!h.archived && h.is_scheduled_on(d)) ids.push_back(h.id);
        }
        return ids;
    }

    std::vector<uint32_t> agenda_for_date(Date d) const {
        std::vector<uint32_t> ids;
        for (const auto& it : agenda) {
            if (it.date == d && it.status != AgendaStatus::Cancelled) ids.push_back(it.id);
        }
        std::sort(ids.begin(), ids.end(), [&](uint32_t a, uint32_t b) {
            const AgendaItem* ia = find_agenda_item(a);
            const AgendaItem* ib = find_agenda_item(b);
            if (!ia || !ib) return a < b;
            bool da = (ia->status == AgendaStatus::Completed);
            bool db = (ib->status == AgendaStatus::Completed);
            if (da != db) return !da;
            if (ia->is_time_blocked() != ib->is_time_blocked()) return ia->is_time_blocked();
            if (ia->is_time_blocked() && ib->is_time_blocked() && *ia->start_time != *ib->start_time) {
                return *ia->start_time < *ib->start_time;
            }
            if (ia->priority != ib->priority) return ia->priority == Priority::High;
            return ia->id < ib->id;
        });
        return ids;
    }
};

} // namespace habit3ds
