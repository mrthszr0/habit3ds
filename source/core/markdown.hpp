#pragma once

#include "calendar.hpp"
#include "models.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>
#include <string>
#include <vector>

namespace habit3ds {
namespace markdown {

inline std::string trim_copy(const std::string& s) {
    size_t b = 0;
    while (b < s.size() && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) ++b;
    size_t e = s.size();
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) --e;
    return s.substr(b, e - b);
}

inline std::string strip_quotes(const std::string& s) {
    std::string t = trim_copy(s);
    if (t.size() >= 2 && ((t.front() == '"' && t.back() == '"') || (t.front() == '\'' && t.back() == '\''))) {
        return t.substr(1, t.size() - 2);
    }
    return t;
}

inline std::string escape_yaml(const std::string& s) {
    bool needs_quote = s.empty();
    for (char c : s) {
        if (c == ':' || c == '#' || c == '"' || c == '[' || c == ']' || c == ',' || c == '\n') {
            needs_quote = true;
            break;
        }
    }
    if (!needs_quote) return s;
    std::string out;
    out.reserve(s.size() + 4);
    out.push_back('"');
    for (char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c != '\r' && c != '\n') out.push_back(c);
    }
    out.push_back('"');
    return out;
}

// Convert UTF-8 title (including Turkish characters) into a clean SD-safe filename stem
inline std::string slugify_turkish(const std::string& title) {
    std::string out;
    out.reserve(title.size());
    bool last_dash = true;

    auto push_char = [&](char c) {
        if (out.size() >= 48) return;
        out.push_back(c);
        last_dash = (c == '-');
    };

    for (size_t i = 0; i < title.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(title[i]);
        if (c < 0x80) {
            if (std::isalnum(c)) {
                push_char(static_cast<char>(std::tolower(c)));
            } else if (!last_dash) {
                push_char('-');
            }
        } else if (i + 1 < title.size()) {
            unsigned char n = static_cast<unsigned char>(title[i + 1]);
            char mapped = 0;
            if (c == 0xC3 && (n == 0xA7 || n == 0x87)) mapped = 'c';      // ç / Ç
            else if (c == 0xC4 && (n == 0x9F || n == 0x9E)) mapped = 'g'; // ğ / Ğ
            else if (c == 0xC4 && (n == 0xB1 || n == 0xB0)) mapped = 'i'; // ı / İ
            else if (c == 0xC3 && (n == 0xB6 || n == 0x96)) mapped = 'o'; // ö / Ö
            else if (c == 0xC5 && (n == 0x9F || n == 0x9E)) mapped = 's'; // ş / Ş
            else if (c == 0xC3 && (n == 0xBC || n == 0x9C)) mapped = 'u'; // ü / Ü
            else if (c == 0xC3 && (n == 0xA2 || n == 0x82)) mapped = 'a'; // â / Â
            else if (c == 0xC3 && (n == 0xAE || n == 0x8E)) mapped = 'i'; // î / Î
            else if (c == 0xC3 && (n == 0xBB || n == 0x9B)) mapped = 'u'; // û / Û
            if (mapped != 0) {
                push_char(mapped);
                ++i;
            }
        }
    }
    while (!out.empty() && out.back() == '-') out.pop_back();
    if (out.empty()) out = "not";
    return out;
}

inline std::vector<std::string> parse_tags_csv(const std::string& raw) {
    std::vector<std::string> tags;
    std::string cur;
    auto flush = [&]() {
        std::string t = trim_copy(cur);
        if (!t.empty() && t[0] == '#') t.erase(0, 1);
        t = trim_copy(t);
        if (!t.empty() && std::find(tags.begin(), tags.end(), t) == tags.end()) {
            tags.push_back(std::move(t));
        }
        cur.clear();
    };
    for (char c : raw) {
        if (c == ',' || c == ';' || c == ' ') flush();
        else cur.push_back(c);
    }
    flush();
    return tags;
}

inline std::string format_tags_csv(const std::vector<std::string>& tags) {
    std::string out;
    for (size_t i = 0; i < tags.size(); ++i) {
        if (i > 0) out += ", ";
        out += tags[i];
    }
    return out;
}

inline uint32_t count_words(const NoteDocument& doc) noexcept {
    uint32_t words = 0;
    for (const auto& b : doc.blocks) {
        if (b.kind == BlockKind::Divider) continue;
        bool in_word = false;
        for (unsigned char c : b.text) {
            if (c <= ' ') {
                in_word = false;
            } else if (!in_word) {
                in_word = true;
                ++words;
            }
        }
    }
    return words;
}

inline NoteDocument parse(const std::string& raw, const std::string& slug, NoteScope scope) {
    NoteDocument doc{};
    doc.slug  = slug;
    doc.scope = scope;
    doc.title = (scope == NoteScope::Inbox) ? "Gelen Kutusu" : slug;

    size_t offset = 0;
    if (raw.size() >= 3 &&
        static_cast<unsigned char>(raw[0]) == 0xEF &&
        static_cast<unsigned char>(raw[1]) == 0xBB &&
        static_cast<unsigned char>(raw[2]) == 0xBF) {
        offset = 3;
    }

    std::vector<std::string> lines;
    {
        std::istringstream iss(raw.substr(offset));
        std::string line;
        while (std::getline(iss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            lines.push_back(std::move(line));
        }
    }

    size_t idx = 0;
    if (!lines.empty() && trim_copy(lines[0]) == "---") {
        size_t end_fm = 0;
        for (size_t i = 1; i < lines.size(); ++i) {
            if (trim_copy(lines[i]) == "---") {
                end_fm = i;
                break;
            }
        }
        if (end_fm > 0) {
            for (size_t i = 1; i < end_fm; ++i) {
                const std::string& ln = lines[i];
                size_t colon = ln.find(':');
                if (colon == std::string::npos) continue;
                std::string key = trim_copy(ln.substr(0, colon));
                std::string val = trim_copy(ln.substr(colon + 1));

                if (key == "title") {
                    doc.title = strip_quotes(val);
                } else if (key == "folder") {
                    doc.folder = strip_quotes(val);
                } else if (key == "pinned") {
                    doc.pinned = (val == "true" || val == "1");
                } else if (key == "date") {
                    Date parsed{};
                    if (calendar::parse_iso(strip_quotes(val), parsed)) {
                        doc.linked_date = parsed;
                    }
                } else if (key == "tags") {
                    if (val.size() >= 2 && val.front() == '[' && val.back() == ']') {
                        std::string inner = val.substr(1, val.size() - 2);
                        std::istringstream tss(inner);
                        std::string tok;
                        while (std::getline(tss, tok, ',')) {
                            std::string tag = strip_quotes(tok);
                            if (!tag.empty() && tag[0] == '#') tag.erase(0, 1);
                            if (!tag.empty()) doc.tags.push_back(tag);
                        }
                    }
                }
            }
            idx = end_fm + 1;
        }
    }

    if (scope == NoteScope::Daily && !doc.linked_date.has_value()) {
        Date d{};
        if (calendar::parse_iso(slug, d)) doc.linked_date = d;
    }

    uint32_t next_block_id = 1;
    for (; idx < lines.size(); ++idx) {
        const std::string& ln = lines[idx];
        std::string trimmed = trim_copy(ln);
        if (trimmed.empty()) continue;

        NoteBlock blk{};
        blk.id = next_block_id++;

        if (trimmed == "---" || trimmed == "***") {
            blk.kind = BlockKind::Divider;
        } else if (ln.rfind("## ", 0) == 0) {
            blk.kind = BlockKind::Heading2;
            blk.text = trim_copy(ln.substr(3));
        } else if (ln.rfind("# ", 0) == 0) {
            blk.kind = BlockKind::Heading1;
            blk.text = trim_copy(ln.substr(2));
        } else if (ln.rfind("- [x] ", 0) == 0 || ln.rfind("- [X] ", 0) == 0) {
            blk.kind = BlockKind::Checklist;
            blk.checked = true;
            blk.text = ln.substr(6);
        } else if (ln.rfind("- [ ] ", 0) == 0) {
            blk.kind = BlockKind::Checklist;
            blk.checked = false;
            blk.text = ln.substr(6);
        } else if (ln.rfind("- ", 0) == 0 || ln.rfind("* ", 0) == 0) {
            blk.kind = BlockKind::Bullet;
            blk.text = ln.substr(2);
        } else if (ln.rfind("> ", 0) == 0) {
            blk.kind = BlockKind::Quote;
            blk.text = ln.substr(2);
        } else {
            blk.kind = BlockKind::Paragraph;
            blk.text = ln;
        }
        doc.blocks.push_back(std::move(blk));
    }

    return doc;
}

inline std::string serialize(const NoteDocument& doc) {
    std::ostringstream oss;
    oss << "---\n";
    oss << "title: " << escape_yaml(doc.title.empty() ? doc.slug : doc.title) << "\n";
    if (doc.linked_date.has_value()) {
        oss << "date: " << calendar::format_iso(*doc.linked_date) << "\n";
    }
    if (!doc.folder.empty()) {
        oss << "folder: " << escape_yaml(doc.folder) << "\n";
    }
    oss << "tags: [";
    for (size_t i = 0; i < doc.tags.size(); ++i) {
        if (i > 0) oss << ", ";
        oss << escape_yaml(doc.tags[i]);
    }
    oss << "]\n";
    oss << "pinned: " << (doc.pinned ? "true" : "false") << "\n";
    oss << "---\n\n";

    for (size_t i = 0; i < doc.blocks.size(); ++i) {
        const auto& b = doc.blocks[i];
        switch (b.kind) {
            case BlockKind::Heading1:  oss << "# " << b.text << "\n"; break;
            case BlockKind::Heading2:  oss << "## " << b.text << "\n"; break;
            case BlockKind::Checklist: oss << (b.checked ? "- [x] " : "- [ ] ") << b.text << "\n"; break;
            case BlockKind::Bullet:    oss << "- " << b.text << "\n"; break;
            case BlockKind::Quote:     oss << "> " << b.text << "\n"; break;
            case BlockKind::Divider:   oss << "---\n"; break;
            case BlockKind::Paragraph:
            default:                   oss << b.text << "\n"; break;
        }
    }
    return oss.str();
}

} // namespace markdown
} // namespace habit3ds
