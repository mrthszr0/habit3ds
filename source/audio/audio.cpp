#include "audio.hpp"

#ifdef __3DS__
#include <3ds.h>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace habit3ds {
namespace audio {

namespace {

constexpr int   kRate         = 22050;
constexpr int   kTickSamples  = 220;   // 10 ms
constexpr int   kConfSamples  = 620;   // 28 ms
constexpr int   kUndoSamples  = 400;   // 18 ms
constexpr int   kChimeSamples = 4850;  // 220 ms
constexpr float kTwoPi        = 6.28318530f;

enum SoundSlot : int {
    kSlotTick  = 0,
    kSlotConf  = 1,
    kSlotUndo  = 2,
    kSlotChime = 3,
    kSlotCount = 4
};

bool        g_ready  = false;
bool        g_failed = false;
int16_t*    g_pcm[kSlotCount] = {nullptr, nullptr, nullptr, nullptr};
ndspWaveBuf g_wbuf[kSlotCount]{};

int16_t clamp_pcm(float s) {
    int v = static_cast<int>(s * 32767.0f);
    if (v >  32767) v =  32767;
    if (v < -32767) v = -32767;
    return static_cast<int16_t>(v);
}

bool ensure_init() {
    if (g_ready)  return true;
    if (g_failed) return false;

    if (R_FAILED(ndspInit())) {
        g_failed = true;
        return false;
    }

    const int lens[kSlotCount] = {kTickSamples, kConfSamples, kUndoSamples, kChimeSamples};
    for (int s = 0; s < kSlotCount; ++s) {
        g_pcm[s] = static_cast<int16_t*>(linearAlloc(static_cast<size_t>(lens[s]) * sizeof(int16_t)));
        if (!g_pcm[s]) {
            for (int k = 0; k < s; ++k) { linearFree(g_pcm[k]); g_pcm[k] = nullptr; }
            ndspExit();
            g_failed = true;
            return false;
        }
    }

    // 1. Tick: restrained mechanical switch detent
    for (int i = 0; i < kTickSamples; ++i) {
        float t = static_cast<float>(i) / static_cast<float>(kTickSamples);
        float env = std::exp(-7.5f * t) * 0.5f * (1.0f - std::cos(kTwoPi * t));
        float ph  = kTwoPi * (480.0f - 170.0f * t) * (static_cast<float>(i) / static_cast<float>(kRate));
        g_pcm[kSlotTick][i] = clamp_pcm(std::sin(ph) * env * 0.18f);
    }

    // 2. Confirm: tactile rising two-step mechanical click (completion)
    for (int i = 0; i < kConfSamples; ++i) {
        float sec = static_cast<float>(i) / static_cast<float>(kRate);
        float t   = static_cast<float>(i) / static_cast<float>(kConfSamples);
        float env = (t < 0.42f) ? std::exp(-12.0f * t) : std::exp(-9.0f * (t - 0.42f));
        float f   = (t < 0.42f) ? 520.0f : 740.0f;
        g_pcm[kSlotConf][i] = clamp_pcm(std::sin(kTwoPi * f * sec) * env * 0.22f);
    }

    // 3. Undo: soft descending release click
    for (int i = 0; i < kUndoSamples; ++i) {
        float sec = static_cast<float>(i) / static_cast<float>(kRate);
        float t   = static_cast<float>(i) / static_cast<float>(kUndoSamples);
        float env = std::exp(-6.5f * t) * std::sin(3.14159265f * t);
        float f   = 560.0f - 220.0f * t;
        g_pcm[kSlotUndo][i] = clamp_pcm(std::sin(kTwoPi * f * sec) * env * 0.20f);
    }

    // 4. Chime: calm Braun desk-clock harmonic two-tone bell (Focus Timer complete)
    for (int i = 0; i < kChimeSamples; ++i) {
        float sec = static_cast<float>(i) / static_cast<float>(kRate);
        float t   = static_cast<float>(i) / static_cast<float>(kChimeSamples);
        float s1  = std::sin(kTwoPi * 660.0f * sec) * std::exp(-5.5f * t);
        float s2  = (t > 0.35f) ? (std::sin(kTwoPi * 880.0f * sec) * std::exp(-5.0f * (t - 0.35f))) : 0.0f;
        float fade = (i < 40) ? (static_cast<float>(i) / 40.0f) : 1.0f;
        g_pcm[kSlotChime][i] = clamp_pcm((s1 * 0.16f + s2 * 0.20f) * fade);
    }

    for (int s = 0; s < kSlotCount; ++s) {
        DSP_FlushDataCache(g_pcm[s], static_cast<u32>(lens[s] * sizeof(int16_t)));
        std::memset(&g_wbuf[s], 0, sizeof(g_wbuf[s]));
        g_wbuf[s].data_vaddr = g_pcm[s];
        g_wbuf[s].nsamples   = static_cast<u32>(lens[s]);
    }

    ndspSetOutputMode(NDSP_OUTPUT_STEREO);
    ndspChnReset(0);
    ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
    ndspChnSetRate(0, static_cast<float>(kRate));
    ndspChnSetFormat(0, NDSP_FORMAT_MONO_PCM16);
    float mix[12] = {0.42f, 0.42f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    ndspChnSetMix(0, mix);

    g_ready = true;
    return true;
}

void trigger_slot(int slot, bool enabled) {
    if (!enabled) return;
    if (!ensure_init() || !g_pcm[slot]) return;
    ndspChnWaveBufClear(0);
    g_wbuf[slot].status = NDSP_WBUF_FREE;
    ndspChnWaveBufAdd(0, &g_wbuf[slot]);
}

} // namespace

void init() {}

void exit() {
    if (!g_ready) return;
    ndspChnWaveBufClear(0);
    for (int s = 0; s < kSlotCount; ++s) {
        if (g_pcm[s]) { linearFree(g_pcm[s]); g_pcm[s] = nullptr; }
    }
    ndspExit();
    g_ready = false;
}

void play_tick(bool enabled)    { trigger_slot(kSlotTick,  enabled); }
void play_confirm(bool enabled) { trigger_slot(kSlotConf,  enabled); }
void play_undo(bool enabled)    { trigger_slot(kSlotUndo,  enabled); }
void play_chime(bool enabled)   { trigger_slot(kSlotChime, enabled); }

} // namespace audio
} // namespace habit3ds
#else
namespace habit3ds {
namespace audio {
void init() {}
void exit() {}
void play_tick(bool) {}
void play_confirm(bool) {}
void play_undo(bool) {}
void play_chime(bool) {}
} // namespace audio
} // namespace habit3ds
#endif
