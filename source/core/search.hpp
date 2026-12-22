#pragma once

#include "calendar.hpp"
#include "models.hpp"
#include "state.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <vector>

namespace habit3ds {

enum class SearchHitKind : uint8_t {
    Habit  = 0,
    Agenda = 1,
    Note   = 2
};

struct SearchHit {
    SearchHitKind kind      = SearchHitKind::Habit;
    uint32_t      id        = 0;        // Habit or Agenda ID
    NoteRef       note_ref{};           // Note slug + scope
    Date          date{};               // Relevant date (Agenda or Daily note)
    int           score     = 0;        // Higher = stronger match
    std::string   title;
    std::string   subtitle;             // Kind badge + snippet / date / tags
};

namespace search {

// Turkish-aware UTF-8 lowercase folding for deterministic case-insensitive search
// Handles İ->i, I->ı, Ç->ç, Ğ->ğ, Ö->ö, Ş->ş, Ü->ü cleanly
inline std::string fold_turkish_lower(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            if (c == 'I') {
                // Fold ASCII 'I' to 'i' as well as Turkish 'ı' match via ASCII normalization below
                out.push_back('i');
            } else {
                out.push_back(static_cast<char>(std::tolower(c)));
            }
        } else if (i + 1 < s.size()) {
            unsigned char n = static_cast<unsigned char>(s[i + 1]);
            if (c == 0xC4 && n == 0xB0) { out.push_back('i'); ++i; }       // İ -> i
            else if (c == 0xC4 && n == 0xB1) { out.push_back('i'); ++i; }  // ı -> i (tolerant match for 3DS swkbd)
            else if (c == 0xC3 && (n == 0x87 || n == 0xA7)) { out += "\xC3\xA7"; ++i; } // Ç/ç
            else if (c == 0xC4 && (n == 0x9E || n == 0x9F)) { out += "\xC4\x9F"; ++i; } // Ğ/ğ
            else if (c == 0xC3 && (n == 0x96 || n == 0xB6)) { out += "\xC3\xB6"; ++i; } // Ö/ö
            else if (c == 0xC5 && (n == 0x9E || n == 0x9F)) { out += "\xC5\x9F"; ++i; } // Ş/ş
            else if (c == 0xC3 && (n == 0x9C || n == 0xBC)) { out += "\xC3\xBC"; ++i; } // Ü/ü
            else { out.push_back(static_cast<char>(c)); }
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

inline int match_score(const std::string& haystack, const std::string& folded_needle) {
    if (folded_needle.empty() || haystack.empty()) return 0;
    std::string fh = fold_turkish_lower(haystack);
    size_t pos = fh.find(folded_needle);
    if (pos == std::string::npos) return 0;
    if (pos == 0) return 100; // Prefix match ranks highest
    return 60;
}

inline std::vector<SearchHit> query_all(const AppState& st, const std::string& raw_query, size_t max_results = 40) {
    std::vector<SearchHit> hits;
    std::string trimmed = markdown::trim_copy(raw_query);
    if (trimmed.empty()) return hits;

    std::string needle = fold_turkish_lower(trimmed);
    if (needle.empty()) return hits;

    // 1. Habits
    for (const auto& h : st.habits) {
        if (h.archived) continue;
        int sc = match_score(h.name, needle);
        if (sc == 0 && !h.unit.empty()) sc = match_score(h.unit, needle) / 2;
        if (sc > 0) {
            HabitMetrics m = analytics::compute_habit_metrics(h, st.logs, st.today);
            std::string sub = "Alışkanlık · " + std::to_string(m.current_streak) + "g seri · %" + std::to_string(m.consistency_pct);
            hits.push_back(SearchHit{SearchHitKind::Habit, h.id, {}, st.today, sc + 15, h.name, sub});
        }
    }

    // 2. Agenda items (excluding Cancelled)
    for (const auto& a : st.agenda) {
        if (a.status == AgendaStatus::Cancelled) continue;
        int sc = match_score(a.title, needle);
        if (sc == 0 && !a.category.empty()) sc = match_score(a.category, needle);
        if (sc > 0) {
            std::string sub = "Ajanda · " + calendar::format_iso(a.date);
            if (a.start_time.has_value()) sub += " " + calendar::format_time(*a.start_time);
            if (!a.category.empty()) sub += " · #" + a.category;
            if (a.status == AgendaStatus::Completed) sub += " · Tamam";
            hits.push_back(SearchHit{SearchHitKind::Agenda, a.id, {}, a.date, sc + (a.status == AgendaStatus::Pending ? 10 : 0), a.title, sub});
        }
    }

    // 3. Markdown Notes (title, folder, tags, and block text)
    for (const auto& n : st.notes) {
        int sc = match_score(n.title, needle);
        std::string snippet;
        if (sc == 0 && !n.folder.empty()) {
            sc = match_score(n.folder, needle);
            if (sc > 0) snippet = n.folder + "/";
        }
        if (sc == 0) {
            for (const auto& tg : n.tags) {
                int tsc = match_score(tg, needle);
                if (tsc > 0) { sc = tsc; snippet = "#" + tg; break; }
            }
        }
        if (sc == 0) {
            for (const auto& b : n.blocks) {
                int bsc = match_score(b.text, needle);
                if (bsc > 0) {
                    sc = bsc / 2 + 10;
                    snippet = b.text;
                    break;
                }
            }
        }
        if (sc > 0) {
            std::string sub = (n.scope == NoteScope::Daily) ? "Günlük Not"
                            : ((n.scope == NoteScope::Inbox) ? "Gelen Kutusu" : "Not");
            if (!snippet.empty()) {
                sub += " · " + snippet;
            } else if (!n.blocks.empty()) {
                sub += " · " + n.blocks[0].text;
            }
            Date d = n.linked_date.value_or(st.today);
            hits.push_back(SearchHit{SearchHitKind::Note, 0, NoteRef{n.slug, n.scope}, d, sc + (n.pinned ? 8 : 0),
                                     n.title.empty() ? n.slug : n.title, sub});
        }
    }

    std::sort(hits.begin(), hits.end(), [](const SearchHit& a, const SearchHit& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.title < b.title;
    });
    if (hits.size() > max_results) hits.resize(max_results);
    return hits;
}

} // namespace search
} // namespace habit3ds
