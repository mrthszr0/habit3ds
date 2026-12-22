#pragma once

namespace habit3ds {
namespace audio {

void init();
void exit();

// Subtle Braun / 3DS mechanical UI audio feedback (fully silent when enabled == false)
void play_tick(bool enabled);    // Crisp 10ms navigation click
void play_confirm(bool enabled); // Warm 28ms completion double-tap
void play_undo(bool enabled);    // Soft 18ms descending release click
void play_chime(bool enabled);   // Calm 220ms two-tone Focus Timer completion bell

} // namespace audio
} // namespace habit3ds
