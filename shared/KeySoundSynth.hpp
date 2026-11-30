// Procedurally synthesized key clicks: the built-in "Synth Click" sound pack.
// Design: docs/design/keyboard-sound.md §4.3. Header-only, C++17, no dependencies, no audio files.
//
// Each click is three short layers mixed together:
//   1. a ~1 ms high-passed noise burst      -> the sharp "tick" of the keycap hitting bottom
//   2. band-passed noise with a fast decay  -> the plastic "body" of the key
//   3. an optional low decaying sine        -> the deeper "thock" of big keys (Space, Enter, Backspace)
// Every group has its own recipe, and every variant nudges the recipe with a seeded random generator,
// so the same (group, variant, sampleRate) always produces exactly the same samples on every platform.
#pragma once
#include "SoundPackSpec.hpp"   // SoundGroup
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace kuro_sound {

constexpr const char* SynthPackId = "builtin:synth-click";
constexpr int SynthVariants = 4;   // variants per group; the player picks one at random per keystroke

struct SynthRecipe {
    float bodyHz;        // centre of the band-passed noise
    float bodyQ;         // resonance of that band (higher = more tonal)
    float bodyDecayMs;   // how fast the body dies away
    float tickDecayMs;   // length of the initial noise burst
    float tickMix;       // loudness of the tick relative to the body
    float thockHz;       // 0 = no low thock
    float thockMix;
    float thockDecayMs;
    float lengthMs;      // total clip length
    float peak;          // final peak level (0..1), sets loudness relative to other groups
};

inline SynthRecipe synthRecipe(SoundGroup g) {
    switch (g) {
        //                        bodyHz  Q    bodyDecay tick  tickMix thockHz thockMix thockDecay len  peak
        case SoundGroup::Space:     return {1100, 2.5f, 18.0f, 1.6f, 0.45f, 170.0f, 0.60f, 22.0f,  90.0f, 0.80f};
        case SoundGroup::Enter:     return {1700, 3.0f, 14.0f, 1.4f, 0.50f, 230.0f, 0.45f, 16.0f,  70.0f, 0.80f};
        case SoundGroup::Backspace: return {2300, 3.5f, 12.0f, 1.3f, 0.55f, 300.0f, 0.25f, 12.0f,  60.0f, 0.75f};
        case SoundGroup::Modifier:  return {2700, 3.5f,  8.0f, 1.0f, 0.55f,   0.0f, 0.00f,  0.0f,  40.0f, 0.60f};
        default:                    return {3200, 4.0f,  9.0f, 1.2f, 0.60f,   0.0f, 0.00f,  0.0f,  45.0f, 0.70f};
    }
}

namespace detail {

/// Small deterministic random generator (same numbers on every compiler / platform).
struct Lcg {
    uint32_t state;
    explicit Lcg(uint32_t seed) : state(seed ? seed : 0x9E3779B9u) {}
    uint32_t next() { state = state * 1664525u + 1013904223u; return state; }
    float uniform() { return (float)(next() >> 8) * (1.0f / 16777216.0f); }   // [0, 1)
    float signedUnit() { return uniform() * 2.0f - 1.0f; }                   // [-1, 1)
};

/// Band-pass biquad (RBJ cookbook, constant 0 dB peak gain).
struct BandPass {
    float b0 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    BandPass(float hz, float q, float sampleRate) {
        const float pi = 3.14159265358979f;
        float w0 = 2.0f * pi * std::min(hz, 0.45f * sampleRate) / sampleRate;
        float alpha = std::sin(w0) / (2.0f * q);
        float a0 = 1.0f + alpha;
        b0 = alpha / a0;
        b2 = -alpha / a0;
        a1 = -2.0f * std::cos(w0) / a0;
        a2 = (1.0f - alpha) / a0;
    }
    float process(float x) {
        float y = b0 * x + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = x;
        y2 = y1; y1 = y;
        return y;
    }
};

} // namespace detail

/// Mono float samples in [-1, 1] for one click. `variant` is taken modulo SynthVariants.
inline std::vector<float> synthClick(SoundGroup group, int variant, int sampleRate) {
    if (sampleRate < 8000) sampleRate = 8000;
    variant = ((variant % SynthVariants) + SynthVariants) % SynthVariants;
    SynthRecipe r = synthRecipe(group);

    detail::Lcg rng(0x51D7u + (uint32_t)group * 7919u + (uint32_t)variant * 104729u);
    // Each variant is slightly different so fast typing doesn't sound like a machine gun.
    float bodyHz = r.bodyHz * (1.0f + 0.08f * rng.signedUnit());
    float bodyDecay = r.bodyDecayMs * (1.0f + 0.12f * rng.signedUnit());
    float thockHz = r.thockHz * (1.0f + 0.05f * rng.signedUnit());

    const float sr = (float)sampleRate;
    const float pi = 3.14159265358979f;
    const int n = (int)(r.lengthMs * 0.001f * sr);
    std::vector<float> out((size_t)n, 0.0f);

    detail::BandPass body(bodyHz, r.bodyQ, sr);
    float hpPrevIn = 0.0f, hpPrevOut = 0.0f;   // one-pole high-pass for the tick
    float thockPhase = 0.0f;
    const float attackSamples = 0.0003f * sr;  // 0.3 ms ramp-in avoids a hard digital edge
    const float fadeSamples = 0.003f * sr;     // 3 ms fade-out at the end

    float peak = 0.0f;
    for (int i = 0; i < n; ++i) {
        float t = (float)i / sr;
        float noise = rng.signedUnit();

        float tickIn = noise * std::exp(-t / (r.tickDecayMs * 0.001f));
        float tick = 0.85f * (hpPrevOut + tickIn - hpPrevIn);
        hpPrevIn = tickIn;
        hpPrevOut = tick;

        float bodySample = body.process(noise) * std::exp(-t / (bodyDecay * 0.001f));

        float thock = 0.0f;
        if (r.thockHz > 0.0f) {
            float f = thockHz * (1.0f + 0.15f * std::exp(-t / 0.005f));   // tiny downward pitch slide
            thockPhase += 2.0f * pi * f / sr;
            thock = std::sin(thockPhase) * std::exp(-t / (r.thockDecayMs * 0.001f)) * r.thockMix;
        }

        float s = r.tickMix * tick + bodySample * 3.0f + thock;
        if (i < attackSamples) s *= (float)i / attackSamples;
        if (i > n - fadeSamples) s *= (float)(n - i) / fadeSamples;
        out[(size_t)i] = s;
        peak = std::max(peak, std::fabs(s));
    }

    if (peak > 0.0f) {
        float gain = r.peak / peak;
        for (float& s : out) s *= gain;
    }
    return out;
}

/// Display name of the built-in pack in the given UI language.
inline const char* synthPackName(int lang) {
    return kuro_i18n::pick(lang, "合成咔嗒", "Synth Click", "Синтетический щелчок");
}

} // namespace kuro_sound
