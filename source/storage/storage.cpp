#include "storage.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace habit3ds {
namespace storage {

namespace {

void mkdir_p(const std::string& path) {
    mkdir(path.c_str(), 0777);
}

bool read_file_text(const std::string& path, std::string& out) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) return false;
    std::ostringstream ss;
    ss << ifs.rdbuf();
    out = ss.str();
    return true;
}

bool file_exists(const std::string& path) {
    struct stat st{};
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

// ---- Minimal, Zero-Dependency Deterministic JSON Value & Parser ----
struct JVal {
    enum class Type { Null, Bool, Int, String, Array, Object };
    Type type = Type::Null;
    bool b = false;
    int64_t i = 0;
    std::string s;
    std::vector<JVal> arr;
    std::vector<std::pair<std::string, JVal>> obj;

    const JVal* get(const std::string& key) const noexcept {
        if (type != Type::Object) return nullptr;
        for (const auto& kv : obj) {
            if (kv.first == key) return &kv.second;
        }
        return nullptr;
    }

    int64_t get_int(const std::string& key, int64_t def = 0) const noexcept {
        const JVal* v = get(key);
        return (v && v->type == Type::Int) ? v->i : def;
    }
    bool get_bool(const std::string& key, bool def = false) const noexcept {
        const JVal* v = get(key);
        return (v && v->type == Type::Bool) ? v->b : def;
    }
    std::string get_str(const std::string& key, const std::string& def = "") const {
        const JVal* v = get(key);
        return (v && v->type == Type::String) ? v->s : def;
    }
};

class JsonParser {
public:
    explicit JsonParser(const std::string& src) : s_(src) {}

    bool parse(JVal& out) {
        skip_ws();
        if (!parse_val(out)) return false;
        skip_ws();
        return pos_ == s_.size();
    }

private:
    const std::string& s_;
    size_t pos_ = 0;

    void skip_ws() {
        while (pos_ < s_.size() &&
               (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\r' || s_[pos_] == '\n')) {
            ++pos_;
        }
    }

    bool match(char c) {
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == c) { ++pos_; return true; }
        return false;
    }

    bool parse_str(std::string& out) {
        skip_ws();
        if (pos_ >= s_.size() || s_[pos_] != '"') return false;
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            char c = s_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= s_.size()) return false;
                char esc = s_[pos_++];
                switch (esc) {
                    case '"':  out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/':  out.push_back('/'); break;
                    case 'n':  out.push_back('\n'); break;
                    case 'r':  out.push_back('\r'); break;
                    case 't':  out.push_back('\t'); break;
                    case 'u': {
                        if (pos_ + 4 > s_.size()) return false;
                        unsigned cp = 0;
                        for (int k = 0; k < 4; ++k) {
                            char h = s_[pos_++];
                            cp <<= 4;
                            if (h >= '0' && h <= '9') cp |= static_cast<unsigned>(h - '0');
                            else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned>(h - 'A' + 10);
                            else return false;
                        }
                        if (cp < 0x80) out.push_back(static_cast<char>(cp));
                        else if (cp < 0x800) {
                            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        } else {
                            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        }
                        break;
                    }
                    default: out.push_back(esc); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parse_val(JVal& out) {
        skip_ws();
        if (pos_ >= s_.size()) return false;
        char c = s_[pos_];
        if (c == '"') {
            out.type = JVal::Type::String;
            return parse_str(out.s);
        }
        if (c == '{') {
            ++pos_;
            out.type = JVal::Type::Object;
            if (match('}')) return true;
            for (;;) {
                std::string key;
                if (!parse_str(key)) return false;
                if (!match(':')) return false;
                JVal val;
                if (!parse_val(val)) return false;
                out.obj.emplace_back(std::move(key), std::move(val));
                if (match('}')) return true;
                if (!match(',')) return false;
            }
        }
        if (c == '[') {
            ++pos_;
            out.type = JVal::Type::Array;
            if (match(']')) return true;
            for (;;) {
                JVal elem;
                if (!parse_val(elem)) return false;
                out.arr.push_back(std::move(elem));
                if (match(']')) return true;
                if (!match(',')) return false;
            }
        }
        if (s_.compare(pos_, 4, "true") == 0) {
            pos_ += 4; out.type = JVal::Type::Bool; out.b = true; return true;
        }
        if (s_.compare(pos_, 5, "false") == 0) {
            pos_ += 5; out.type = JVal::Type::Bool; out.b = false; return true;
        }
        if (s_.compare(pos_, 4, "null") == 0) {
            pos_ += 4; out.type = JVal::Type::Null; return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            size_t start = pos_;
            if (s_[pos_] == '-') ++pos_;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
            if (pos_ == start || (pos_ == start + 1 && s_[start] == '-')) return false;
            out.type = JVal::Type::Int;
            out.i = std::strtoll(s_.substr(start, pos_ - start).c_str(), nullptr, 10);
            // Skip optional fractional part if any
            if (pos_ < s_.size() && s_[pos_] == '.') {
                ++pos_;
                while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
            }
            return true;
        }
        return false;
    }
};

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

std::string serialize_config_json(const AppConfig& cfg) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"schema_version\": " << cfg.schema_version << ",\n"
        << "  \"theme\": " << static_cast<int>(cfg.theme) << ",\n"
        << "  \"primary_accent\": " << static_cast<int>(cfg.primary_accent) << ",\n"
        << "  \"day_cutoff_hour\": " << static_cast<int>(cfg.day_cutoff_hour) << ",\n"
        << "  \"sound_enabled\": " << (cfg.sound_enabled ? "true" : "false") << ",\n"
        << "  \"language\": " << json_escape(cfg.language) << ",\n"
        << "  \"depth_3d\": " << (cfg.depth_3d ? "true" : "false") << "\n"
        << "}\n";
    return oss.str();
}

std::string serialize_data_json(const AppState& st) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"schema_version\": " << kSchemaVersion << ",\n"
        << "  \"next_habit_id\": " << st.next_habit_id << ",\n"
        << "  \"next_agenda_id\": " << st.next_agenda_id << ",\n"
        << "  \"habits\": [\n";
    for (size_t i = 0; i < st.habits.size(); ++i) {
        const auto& h = st.habits[i];
        oss << "    {"
            << "\"id\":" << h.id
            << ",\"name\":" << json_escape(h.name)
            << ",\"kind\":" << static_cast<int>(h.kind)
            << ",\"schedule\":" << static_cast<int>(h.schedule)
            << ",\"weekday_mask\":" << static_cast<int>(h.weekday_mask)
            << ",\"weekly_quota\":" << static_cast<int>(h.weekly_quota)
            << ",\"accent\":" << static_cast<int>(h.accent_index)
            << ",\"target_x10\":" << h.target_x10
            << ",\"step_x10\":" << h.step_x10
            << ",\"unit\":" << json_escape(h.unit)
            << ",\"created\":" << json_escape(calendar::format_iso(h.created_date))
            << ",\"archived\":" << (h.archived ? "true" : "false")
            << ",\"sort\":" << h.sort_order
            << "}" << (i + 1 < st.habits.size() ? "," : "") << "\n";
    }
    oss << "  ],\n  \"logs\": [\n";
    for (size_t i = 0; i < st.logs.size(); ++i) {
        const auto& l = st.logs[i];
        oss << "    {"
            << "\"h\":" << l.habit_id
            << ",\"d\":" << json_escape(calendar::format_iso(l.date))
            << ",\"s\":" << static_cast<int>(l.status)
            << ",\"v\":" << l.value_x10
            << "}" << (i + 1 < st.logs.size() ? "," : "") << "\n";
    }
    oss << "  ],\n  \"agenda\": [\n";
    for (size_t i = 0; i < st.agenda.size(); ++i) {
        const auto& a = st.agenda[i];
        oss << "    {"
            << "\"id\":" << a.id
            << ",\"title\":" << json_escape(a.title)
            << ",\"date\":" << json_escape(calendar::format_iso(a.date))
            << ",\"has_time\":" << (a.start_time.has_value() ? "true" : "false")
            << ",\"hour\":" << (a.start_time.has_value() ? static_cast<int>(a.start_time->hour) : 0)
            << ",\"min\":" << (a.start_time.has_value() ? static_cast<int>(a.start_time->minute) : 0)
            << ",\"dur\":" << a.duration_min
            << ",\"prio\":" << static_cast<int>(a.priority)
            << ",\"recur\":" << static_cast<int>(a.recurrence)
            << ",\"status\":" << static_cast<int>(a.status)
            << ",\"cat\":" << json_escape(a.category)
            << ",\"accent\":" << static_cast<int>(a.accent_index)
            << ",\"rollover\":" << a.rollover_count
            << "}" << (i + 1 < st.agenda.size() ? "," : "") << "\n";
    }
    oss << "  ]\n}\n";
    return oss.str();
}

bool deserialize_data_json(const std::string& raw, AppState& st) {
    JVal root;
    JsonParser parser(raw);
    if (!parser.parse(root) || root.type != JVal::Type::Object) return false;
    if (root.get_int("schema_version", 0) <= 0) return false;

    st.habits.clear();
    st.logs.clear();
    st.agenda.clear();
    st.next_habit_id  = static_cast<uint32_t>(std::max<int64_t>(1, root.get_int("next_habit_id", 1)));
    st.next_agenda_id = static_cast<uint32_t>(std::max<int64_t>(1, root.get_int("next_agenda_id", 1)));

    if (const JVal* ha = root.get("habits"); ha && ha->type == JVal::Type::Array) {
        for (const auto& jh : ha->arr) {
            Habit h{};
            h.id           = static_cast<uint32_t>(jh.get_int("id", 0));
            h.name         = jh.get_str("name");
            h.kind         = static_cast<HabitKind>(jh.get_int("kind", 0));
            h.schedule     = static_cast<ScheduleKind>(jh.get_int("schedule", 0));
            h.weekday_mask = static_cast<uint8_t>(jh.get_int("weekday_mask", kDaysAll));
            h.weekly_quota = static_cast<uint8_t>(jh.get_int("weekly_quota", 7));
            h.accent_index = static_cast<uint8_t>(jh.get_int("accent", 0)) % 8u;
            h.target_x10   = static_cast<int32_t>(jh.get_int("target_x10", 10));
            h.step_x10     = static_cast<int32_t>(jh.get_int("step_x10", 10));
            h.unit         = jh.get_str("unit");
            Date cd{};
            if (calendar::parse_iso(jh.get_str("created"), cd)) h.created_date = cd;
            h.archived     = jh.get_bool("archived", false);
            h.sort_order   = static_cast<uint16_t>(jh.get_int("sort", 0));
            if (h.id >= st.next_habit_id) st.next_habit_id = h.id + 1;
            if (h.id != 0 && !h.name.empty()) st.habits.push_back(std::move(h));
        }
    }
    if (const JVal* la = root.get("logs"); la && la->type == JVal::Type::Array) {
        for (const auto& jl : la->arr) {
            HabitLog l{};
            l.habit_id  = static_cast<uint32_t>(jl.get_int("h", 0));
            l.status    = static_cast<HabitEntryStatus>(jl.get_int("s", 0));
            l.value_x10 = static_cast<int32_t>(jl.get_int("v", 0));
            if (l.habit_id != 0 && calendar::parse_iso(jl.get_str("d"), l.date)) {
                st.logs.push_back(l);
            }
        }
    }
    if (const JVal* aa = root.get("agenda"); aa && aa->type == JVal::Type::Array) {
        for (const auto& ja : aa->arr) {
            AgendaItem a{};
            a.id = static_cast<uint32_t>(ja.get_int("id", 0));
            a.title = ja.get_str("title");
            if (!calendar::parse_iso(ja.get_str("date"), a.date)) continue;
            if (ja.get_bool("has_time", false)) {
                a.start_time = TimeOfDay{
                    static_cast<uint8_t>(ja.get_int("hour", 0)),
                    static_cast<uint8_t>(ja.get_int("min", 0))
                };
            }
            a.duration_min   = static_cast<uint16_t>(ja.get_int("dur", 0));
            a.priority       = static_cast<Priority>(ja.get_int("prio", 0));
            a.recurrence     = static_cast<Recurrence>(ja.get_int("recur", 0));
            a.status         = static_cast<AgendaStatus>(ja.get_int("status", 0));
            a.category       = ja.get_str("cat");
            a.accent_index   = static_cast<uint8_t>(ja.get_int("accent", 2)) % 8u;
            a.rollover_count = static_cast<uint16_t>(ja.get_int("rollover", 0));
            if (a.id >= st.next_agenda_id) st.next_agenda_id = a.id + 1;
            if (a.id != 0 && !a.title.empty()) st.agenda.push_back(std::move(a));
        }
    }
    return true;
}

std::string note_path_for_ref(const std::string& root_dir, const std::string& slug, NoteScope scope) {
    if (scope == NoteScope::Daily) {
        return root_dir + "/notes/daily/" + slug + ".md";
    }
    if (scope == NoteScope::Inbox) {
        return root_dir + "/notes/inbox.md";
    }
    return root_dir + "/notes/" + slug + ".md";
}

void prune_old_backups(const std::string& backup_dir, size_t keep_count) {
    DIR* dir = opendir(backup_dir.c_str());
    if (!dir) return;
    std::vector<std::string> files;
    while (struct dirent* ent = readdir(dir)) {
        std::string name = ent->d_name;
        if (name.rfind("data_", 0) == 0 && name.size() > 5 &&
            name.compare(name.size() - 5, 5, ".json") == 0) {
            files.push_back(name);
        }
    }
    closedir(dir);
    std::sort(files.begin(), files.end()); // Lexicographical YYYY-MM-DD ascending
    while (files.size() > keep_count) {
        std::string full = backup_dir + "/" + files.front();
        std::remove(full.c_str());
        files.erase(files.begin());
    }
}

void load_notes_from_dir(const std::string& dir_path, NoteScope scope, AppState& st) {
    DIR* dir = opendir(dir_path.c_str());
    if (!dir) return;
    while (struct dirent* ent = readdir(dir)) {
        std::string name = ent->d_name;
        if (name.size() <= 3 || name.compare(name.size() - 3, 3, ".md") != 0) continue;
        std::string slug = name.substr(0, name.size() - 3);
        if (scope == NoteScope::Standalone && slug == "inbox") continue; // Handled as Inbox
        std::string content;
        if (read_file_text(dir_path + "/" + name, content)) {
            NoteDocument doc = markdown::parse(content, slug, scope);
            for (const auto& b : doc.blocks) {
                if (b.id >= st.next_block_id) st.next_block_id = b.id + 1;
            }
            st.notes.push_back(std::move(doc));
        }
    }
    closedir(dir);
}

} // namespace

void ensure_directories(const std::string& root_dir) {
    if (root_dir.rfind("sdmc:/3ds/", 0) == 0) {
        mkdir_p("sdmc:/3ds");
    }
    mkdir_p(root_dir);
    mkdir_p(root_dir + "/notes");
    mkdir_p(root_dir + "/notes/daily");
    mkdir_p(root_dir + "/backups");
    mkdir_p(root_dir + "/export");
}

bool atomic_write_text(const std::string& path, const std::string& content) {
    std::string tmp_path = path + ".tmp";
    FILE* f = std::fopen(tmp_path.c_str(), "wb");
    if (!f) return false;
    bool ok = true;
    if (!content.empty()) {
        ok = (std::fwrite(content.data(), 1, content.size(), f) == content.size());
    }
    if (ok && std::fflush(f) != 0) ok = false;
    if (ok) fsync(fileno(f));
    std::fclose(f);
    if (!ok) {
        std::remove(tmp_path.c_str());
        return false;
    }
    std::remove(path.c_str());
    if (std::rename(tmp_path.c_str(), path.c_str()) != 0) {
        std::remove(tmp_path.c_str());
        return false;
    }
    return true;
}

bool create_manual_backup(const AppState& state, const std::string& root_dir) {
    ensure_directories(root_dir);
    std::string bdir = root_dir + "/backups";
    std::string bpath = bdir + "/data_" + calendar::format_iso(state.today) + ".json";
    bool ok = atomic_write_text(bpath, serialize_data_json(state));
    if (ok) prune_old_backups(bdir, 7);
    return ok;
}

bool save_all(AppState& state, const std::string& root_dir, bool rotate_daily_backup) {
    ensure_directories(root_dir);
    bool ok = true;

    if (state.config_dirty || !file_exists(root_dir + "/config.json")) {
        if (!atomic_write_text(root_dir + "/config.json", serialize_config_json(state.config))) {
            ok = false;
        } else {
            state.config_dirty = false;
        }
    }

    if (state.data_dirty || !file_exists(root_dir + "/data.json")) {
        std::string bdir = root_dir + "/backups";
        std::string daily_b = bdir + "/data_" + calendar::format_iso(state.today) + ".json";
        if (rotate_daily_backup && !file_exists(daily_b) && file_exists(root_dir + "/data.json")) {
            std::string prev_raw;
            if (read_file_text(root_dir + "/data.json", prev_raw) && !prev_raw.empty()) {
                atomic_write_text(daily_b, prev_raw);
                prune_old_backups(bdir, 7);
            }
        }
        if (!atomic_write_text(root_dir + "/data.json", serialize_data_json(state))) {
            ok = false;
        } else {
            state.data_dirty = false;
        }
    }

    for (const auto& ref : state.deleted_notes) {
        std::string p = note_path_for_ref(root_dir, ref.slug, ref.scope);
        std::remove(p.c_str());
    }
    state.deleted_notes.clear();

    for (const auto& ref : state.dirty_notes) {
        const NoteDocument* doc = state.find_note(ref.slug, ref.scope);
        if (doc) {
            if (!atomic_write_text(note_path_for_ref(root_dir, doc->slug, doc->scope), markdown::serialize(*doc))) {
                ok = false;
            }
        }
    }
    if (ok) state.dirty_notes.clear();
    return ok;
}

bool load_all(AppState& state, const std::string& root_dir) {
    ensure_directories(root_dir);

    // 1. Load config.json
    std::string cfg_raw;
    if (read_file_text(root_dir + "/config.json", cfg_raw)) {
        JVal jcfg;
        JsonParser p(cfg_raw);
        if (p.parse(jcfg) && jcfg.type == JVal::Type::Object) {
            state.config.theme           = static_cast<ThemeMode>(std::clamp<int64_t>(jcfg.get_int("theme", 0), 0, static_cast<int64_t>(kThemeModeCount - 1)));
            state.config.primary_accent  = static_cast<uint8_t>(jcfg.get_int("primary_accent", 0)) % 8u;
            state.config.day_cutoff_hour = static_cast<uint8_t>(std::clamp<int64_t>(jcfg.get_int("day_cutoff_hour", 4), 0, 12));
            state.config.sound_enabled   = jcfg.get_bool("sound_enabled", true);
            state.config.language        = jcfg.get_str("language", "tr");
            state.config.depth_3d        = jcfg.get_bool("depth_3d", false);
        }
    }

    // 2. Load data.json (with automatic newest-first backup recovery on corruption)
    bool loaded_data = false;
    std::string data_raw;
    if (read_file_text(root_dir + "/data.json", data_raw)) {
        loaded_data = deserialize_data_json(data_raw, state);
    }
    if (!loaded_data) {
        std::string bdir = root_dir + "/backups";
        DIR* dir = opendir(bdir.c_str());
        if (dir) {
            std::vector<std::string> bfiles;
            while (struct dirent* ent = readdir(dir)) {
                std::string name = ent->d_name;
                if (name.rfind("data_", 0) == 0 && name.size() > 5 &&
                    name.compare(name.size() - 5, 5, ".json") == 0) {
                    bfiles.push_back(name);
                }
            }
            closedir(dir);
            std::sort(bfiles.rbegin(), bfiles.rend()); // Newest first
            for (const auto& bf : bfiles) {
                std::string braw;
                if (read_file_text(bdir + "/" + bf, braw) && deserialize_data_json(braw, state)) {
                    loaded_data = true;
                    state.data_dirty = true;
                    break;
                }
            }
        }
    }

    // 3. Load Obsidian-compatible .md notes
    state.notes.clear();
    load_notes_from_dir(root_dir + "/notes/daily", NoteScope::Daily, state);
    load_notes_from_dir(root_dir + "/notes", NoteScope::Standalone, state);
    std::string inbox_raw;
    if (read_file_text(root_dir + "/notes/inbox.md", inbox_raw)) {
        NoteDocument inbox = markdown::parse(inbox_raw, "inbox", NoteScope::Inbox);
        for (const auto& b : inbox.blocks) {
            if (b.id >= state.next_block_id) state.next_block_id = b.id + 1;
        }
        state.notes.push_back(std::move(inbox));
    }

    return loaded_data;
}


namespace {

std::string csv_escape(const std::string& s) {
    bool need = false;
    for (char c : s) {
        if (c == ';' || c == '"' || c == '\n' || c == '\r') { need = true; break; }
    }
    if (!need) return s;
    std::string out = "\"";
    for (char c : s) {
        if (c == '"') out += "\"\"";
        else if (c == '\r') continue;
        else out.push_back(c);
    }
    out.push_back('"');
    return out;
}

} // namespace

std::vector<BackupEntry> list_backups(const std::string& root_dir) {
    std::vector<BackupEntry> out;
    std::string bdir = root_dir + "/backups";
    DIR* dir = opendir(bdir.c_str());
    if (!dir) return out;
    while (struct dirent* ent = readdir(dir)) {
        std::string name = ent->d_name;
        if (name.rfind("data_", 0) == 0 && name.size() > 10 &&
            name.compare(name.size() - 5, 5, ".json") == 0) {
            struct stat st{};
            uint32_t sz = 0;
            if (stat((bdir + "/" + name).c_str(), &st) == 0) {
                sz = static_cast<uint32_t>(st.st_size);
            }
            std::string lbl = name.substr(5, name.size() - 10);
            out.push_back(BackupEntry{name, lbl, sz});
        }
    }
    closedir(dir);
    std::sort(out.begin(), out.end(), [](const BackupEntry& a, const BackupEntry& b) {
        return a.filename > b.filename; // Newest first
    });
    return out;
}

bool restore_backup(AppState& state, const std::string& root_dir, const std::string& backup_filename) {
    if (backup_filename.empty() || backup_filename.find("..") != std::string::npos) return false;
    std::string bpath = root_dir + "/backups/" + backup_filename;
    std::string raw;
    if (!read_file_text(bpath, raw) || raw.empty()) return false;

    AppState candidate = state;
    if (!deserialize_data_json(raw, candidate)) return false;

    // Save pre-restore safety snapshot before overwriting active data.json
    std::string cur_raw;
    if (read_file_text(root_dir + "/data.json", cur_raw) && !cur_raw.empty()) {
        atomic_write_text(root_dir + "/backups/pre_restore_last.json", cur_raw);
    }

    state.push_undo("Yedekten geri yükle");
    state.habits         = std::move(candidate.habits);
    state.logs           = std::move(candidate.logs);
    state.agenda         = std::move(candidate.agenda);
    state.next_habit_id  = candidate.next_habit_id;
    state.next_agenda_id = candidate.next_agenda_id;
    state.data_dirty     = true;
    return save_all(state, root_dir, false);
}

ExportReport export_all(const AppState& state, const std::string& root_dir) {
    ExportReport rep{};
    ensure_directories(root_dir);
    std::string edir = root_dir + "/export";

    // 1. habits_logs.csv (UTF-8 BOM, ';' delimiter)
    std::ostringstream hcsv;
    hcsv << "\xEF\xBB\xBF" << "Alışkanlık;Tür;Tarih;Durum;Değer;Hedef;Birim\n";
    for (const auto& l : state.logs) {
        const Habit* h = nullptr;
        for (const auto& cand : state.habits) if (cand.id == l.habit_id) { h = &cand; break; }
        if (!h) continue;
        const char* kstr = (h->kind == HabitKind::Quant) ? "Nicel" : ((h->kind == HabitKind::Avoidance) ? "Kaçınma" : "İkili");
        const char* sstr = (l.status == HabitEntryStatus::Completed) ? "Tamamlandı"
                         : ((l.status == HabitEntryStatus::Skipped) ? "İzin"
                         : ((l.status == HabitEntryStatus::Failed) ? "İhlal" : "Kısmi"));
        hcsv << csv_escape(h->name) << ';' << kstr << ';' << calendar::format_iso(l.date) << ';'
             << sstr << ';' << (l.value_x10 / 10) << ';' << (h->target_x10 / 10) << ';'
             << csv_escape(h->unit) << '\n';
        ++rep.habit_rows;
    }

    // 2. agenda_tasks.csv (UTF-8 BOM, ';' delimiter)
    std::ostringstream acsv;
    acsv << "\xEF\xBB\xBF" << "Tarih;Saat;Süre(dk);Başlık;Öncelik;Tekrar;Kategori;Durum;Devir\n";
    for (const auto& a : state.agenda) {
        const char* pstr = (a.priority == Priority::High) ? "Yüksek" : "Normal";
        const char* rstr = (a.recurrence == Recurrence::Daily) ? "Günlük"
                         : ((a.recurrence == Recurrence::Weekly) ? "Haftalık"
                         : ((a.recurrence == Recurrence::Monthly) ? "Aylık" : "Tek"));
        const char* ststr = (a.status == AgendaStatus::Completed) ? "Tamamlandı"
                          : ((a.status == AgendaStatus::Cancelled) ? "İptal" : "Bekliyor");
        acsv << calendar::format_iso(a.date) << ';'
             << (a.start_time.has_value() ? calendar::format_time(*a.start_time) : "") << ';'
             << a.duration_min << ';'
             << csv_escape(a.title) << ';'
             << pstr << ';' << rstr << ';' << csv_escape(a.category) << ';'
             << ststr << ';' << a.rollover_count << '\n';
        ++rep.agenda_rows;
    }

    // 3. habit3ds_ozet.md (Obsidian-ready complete snapshot report)
    std::ostringstream md;
    md << "---\n"
       << "title: Habit3DS Dışa Aktarım Özeti\n"
       << "date: " << calendar::format_iso(state.today) << "\n"
       << "tags: [habit3ds, export]\n"
       << "---\n\n"
       << "# Habit3DS Özet Raporu (" << calendar::format_iso(state.today) << ")\n\n"
       << "## Alışkanlıklar\n";
    for (const auto& h : state.habits) {
        if (h.archived) continue;
        HabitMetrics m = analytics::compute_habit_metrics(h, state.logs, state.today);
        md << "- **" << h.name << "**: " << m.current_streak << " gün seri (En iyi: "
           << m.best_streak << " gün, Tutarlılık: %" << static_cast<int>(m.consistency_pct) << ")\n";
    }
    md << "\n## Açık Ajanda Görevleri\n";
    for (const auto& a : state.agenda) {
        if (a.status != AgendaStatus::Pending) continue;
        md << "- [ ] **" << calendar::format_iso(a.date) << "** ";
        if (a.start_time.has_value()) md << calendar::format_time_range(*a.start_time, a.duration_min) << " ";
        md << a.title;
        if (!a.category.empty()) md << " `#" << a.category << "`";
        md << "\n";
    }
    md << "\n## Not Kasası (" << state.notes.size() << " dosya)\n";
    for (const auto& n : state.notes) {
        md << "- `" << n.slug << ".md` — " << (n.title.empty() ? n.slug : n.title)
           << " (" << n.blocks.size() << " blok, " << markdown::count_words(n) << " kelime)\n";
        ++rep.note_count;
    }

    bool ok1 = atomic_write_text(edir + "/habits_logs.csv", hcsv.str());
    bool ok2 = atomic_write_text(edir + "/agenda_tasks.csv", acsv.str());
    bool ok3 = atomic_write_text(edir + "/habit3ds_ozet.md", md.str());
    rep.ok = ok1 && ok2 && ok3;
    return rep;
}

} // namespace storage
} // namespace habit3ds
