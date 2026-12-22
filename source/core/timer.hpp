#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

namespace habit3ds {

enum class FocusMode : uint8_t {
    Pomodoro  = 0,
    Stopwatch = 1
};

enum class FocusPhase : uint8_t {
    Work  = 0,
    Break = 1
};

enum class FocusLinkKind : uint8_t {
    Free   = 0,
    Habit  = 1,
    Agenda = 2
};

struct PomodoroPreset {
    uint16_t work_min;
    uint16_t break_min;
    const char* label;
};

inline constexpr PomodoroPreset kPomodoroPresets[4] = {
    {25,  5, "25 / 5 dk"},
    {50, 10, "50 / 10 dk"},
    {45, 15, "45 / 15 dk"},
    {15,  3, "15 / 3 dk"}
};

struct FocusTimer {
    FocusMode     mode             = FocusMode::Pomodoro;
    FocusPhase    phase            = FocusPhase::Work;
    uint8_t       preset_idx       = 0;
    bool          running          = false;
    bool          finished_session = false;

    uint32_t      remaining_sec    = 25u * 60u;
    uint32_t      work_elapsed_sec = 0; // Total focused work seconds accumulated in current session
    uint32_t      cycles_completed = 0;

    FocusLinkKind link_kind        = FocusLinkKind::Free;
    uint32_t      link_id          = 0;
    std::string   link_label;

    // Battery-saving dim mode (auto-dims after 15s idle while running; any key/tap wakes)
    bool          dim_enabled      = true;
    bool          dim_active       = false;
    uint32_t      idle_frames      = 0;

    void configure_preset(uint8_t idx) noexcept {
        preset_idx = idx % 4u;
        if (mode == FocusMode::Pomodoro && !running) {
            phase = FocusPhase::Work;
            remaining_sec = static_cast<uint32_t>(kPomodoroPresets[preset_idx].work_min) * 60u;
            finished_session = false;
        }
    }

    void set_mode(FocusMode m) noexcept {
        mode = m;
        running = false;
        finished_session = false;
        phase = FocusPhase::Work;
        work_elapsed_sec = 0;
        remaining_sec = (m == FocusMode::Pomodoro)
                            ? static_cast<uint32_t>(kPomodoroPresets[preset_idx % 4u].work_min) * 60u
                            : 0u;
        dim_active = false;
        idle_frames = 0;
    }

    void bind_free() {
        link_kind = FocusLinkKind::Free;
        link_id   = 0;
        link_label = "Serbest Odak";
    }

    void bind_habit(uint32_t habit_id, const std::string& name) {
        link_kind  = FocusLinkKind::Habit;
        link_id    = habit_id;
        link_label = name;
    }

    void bind_agenda(uint32_t agenda_id, const std::string& title) {
        link_kind  = FocusLinkKind::Agenda;
        link_id    = agenda_id;
        link_label = title;
    }

    void start_or_pause() noexcept {
        running = !running;
        finished_session = false;
        idle_frames = 0;
        if (!running) dim_active = false;
    }

    void reset() noexcept {
        running = false;
        finished_session = false;
        phase = FocusPhase::Work;
        work_elapsed_sec = 0;
        remaining_sec = (mode == FocusMode::Pomodoro)
                            ? static_cast<uint32_t>(kPomodoroPresets[preset_idx % 4u].work_min) * 60u
                            : 0u;
        dim_active = false;
        idle_frames = 0;
    }

    void notify_user_activity() noexcept {
        idle_frames = 0;
        dim_active  = false;
    }

    // Advance battery-dim inactivity counter at 60 FPS
    void tick_frame_idle() noexcept {
        if (running && dim_enabled) {
            ++idle_frames;
            if (idle_frames >= 900u) { // 15 seconds @ 60 FPS
                dim_active = true;
            }
        } else {
            idle_frames = 0;
            dim_active  = false;
        }
    }

    // Deterministic second advancement. Returns true when a Pomodoro work phase finishes!
    bool tick_seconds(uint32_t delta_sec) noexcept {
        if (!running || delta_sec == 0) return false;

        if (mode == FocusMode::Stopwatch) {
            work_elapsed_sec += delta_sec;
            return false;
        }

        // Pomodoro countdown
        if (phase == FocusPhase::Work) {
            uint32_t step = std::min(delta_sec, remaining_sec);
            work_elapsed_sec += step;
            remaining_sec    -= step;
            if (remaining_sec == 0) {
                ++cycles_completed;
                running = false;
                finished_session = true;
                phase = FocusPhase::Break;
                remaining_sec = static_cast<uint32_t>(kPomodoroPresets[preset_idx % 4u].break_min) * 60u;
                dim_active = false;
                return true; // Caller triggers auto-log & gentle chime!
            }
        } else {
            uint32_t step = std::min(delta_sec, remaining_sec);
            remaining_sec -= step;
            if (remaining_sec == 0) {
                running = false;
                phase = FocusPhase::Work;
                remaining_sec = static_cast<uint32_t>(kPomodoroPresets[preset_idx % 4u].work_min) * 60u;
                dim_active = false;
            }
        }
        return false;
    }

    // Rounded focused minutes (>= 1 if at least 30 seconds elapsed)
    uint32_t focused_minutes() const noexcept {
        if (work_elapsed_sec < 30u) return 0u;
        return (work_elapsed_sec + 30u) / 60u;
    }

    float phase_progress() const noexcept {
        if (mode == FocusMode::Stopwatch) {
            // Smooth 60-minute dial sweep for stopwatch
            return static_cast<float>(work_elapsed_sec % 3600u) / 3600.0f;
        }
        uint32_t total = static_cast<uint32_t>(
            (phase == FocusPhase::Work)
                ? kPomodoroPresets[preset_idx % 4u].work_min
                : kPomodoroPresets[preset_idx % 4u].break_min
        ) * 60u;
        if (total == 0) return 0.0f;
        uint32_t done = (total > remaining_sec) ? (total - remaining_sec) : 0u;
        return static_cast<float>(done) / static_cast<float>(total);
    }

    std::string format_display_clock() const {
        uint32_t secs = (mode == FocusMode::Pomodoro) ? remaining_sec : work_elapsed_sec;
        uint32_t hrs  = secs / 3600u;
        uint32_t mins = (secs % 3600u) / 60u;
        uint32_t s    = secs % 60u;
        char buf[16];
        if (hrs > 0) {
            std::snprintf(buf, sizeof(buf), "%u:%02u:%02u",
                          static_cast<unsigned>(hrs),
                          static_cast<unsigned>(mins),
                          static_cast<unsigned>(s));
        } else {
            std::snprintf(buf, sizeof(buf), "%02u:%02u",
                          static_cast<unsigned>(mins),
                          static_cast<unsigned>(s));
        }
        return std::string(buf);
    }
};

} // namespace habit3ds
