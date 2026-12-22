#pragma once

#include "../core/state.hpp"

#include <string>
#include <vector>

namespace habit3ds {

struct BackupEntry {
    std::string filename; // e.g. "data_2026-12-22.json"
    std::string label;    // e.g. "2026-12-22"
    uint32_t    size_bytes = 0;
};

struct ExportReport {
    bool     ok           = false;
    uint32_t habit_rows   = 0;
    uint32_t agenda_rows  = 0;
    uint32_t note_count   = 0;
};

namespace storage {

inline constexpr const char* kDefaultRoot = "sdmc:/3ds/Habit3DS";

void ensure_directories(const std::string& root_dir);

bool atomic_write_text(const std::string& path, const std::string& content);

bool save_all(AppState& state, const std::string& root_dir, bool rotate_daily_backup);

bool load_all(AppState& state, const std::string& root_dir);

bool create_manual_backup(const AppState& state, const std::string& root_dir);

// List available rotating backups (newest first)
std::vector<BackupEntry> list_backups(const std::string& root_dir);

// Safely restore a chosen backup (writes a pre-restore safety snapshot first!)
bool restore_backup(AppState& state, const std::string& root_dir, const std::string& backup_filename);

// Export full CSV (habits_logs.csv + agenda_tasks.csv) & Markdown summary (habit3ds_ozet.md)
ExportReport export_all(const AppState& state, const std::string& root_dir);

} // namespace storage
} // namespace habit3ds
