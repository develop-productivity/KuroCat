// Key-sound mixer checks (shared/KeySoundMixer.hpp). No audio device: render() is called directly.
// Run from the repo root:
//   c++ -std=c++17 -O2 -I shared tests/key-sound/mixer_test.cpp -o /tmp/mixer_test && /tmp/mixer_test
#include <cmath>
#include <cstdio>
#include <vector>
#include "../../shared/KeySoundMixer.hpp"

using namespace kuro_sound;

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::printf("FAIL: %s\n", msg); ++failures; } } while (0)

struct Stats { float peakL = 0, peakR = 0; double energyL = 0, energyR = 0; bool finite = true; };

static Stats render(KeySoundMixer& m, uint32_t frames) {
    std::vector<float> buf(frames * 2);
    // Render in small blocks like a real audio callback.
    const uint32_t block = 240;
    for (uint32_t done = 0; done < frames; done += block) m.render(buf.data() + done * 2, std::min(block, frames - done));
    Stats s;
    for (uint32_t i = 0; i < frames; ++i) {
        float l = buf[2 * i], r = buf[2 * i + 1];
        s.finite = s.finite && std::isfinite(l) && std::isfinite(r);
        s.peakL = std::max(s.peakL, std::fabs(l)); s.peakR = std::max(s.peakR, std::fabs(r));
        s.energyL += l * l; s.energyR += r * r;
    }
    return s;
}

int main() {
    const int rate = 48000;
    KeySoundMixer m(rate);

    // No pack loaded: triggers are refused, output is silent.
    CHECK(!m.trigger(SoundGroup::Default), "trigger without a pack is refused");
    Stats s0 = render(m, 4800);
    CHECK(s0.peakL == 0 && s0.peakR == 0, "silent without a pack");

    m.setBank(SampleBank::synth(rate));
    m.setVolume(1.0f);

    // Silence when nothing is pressed.
    Stats idle = render(m, 4800);
    CHECK(idle.peakL == 0 && idle.peakR == 0, "silent when no key is pressed");

    // One centred keystroke: audible on both sides, then the voice is released.
    CHECK(m.trigger(SoundGroup::Default, 0.0f), "trigger accepted");
    Stats one = render(m, rate / 10);   // 100 ms > longest default clip (45 ms) even when pitched down
    CHECK(one.finite, "single key: finite samples");
    CHECK(one.peakL > 0.3f && one.peakR > 0.3f, "single key: audible on both channels");
    CHECK(std::fabs(one.peakL - one.peakR) < 1e-6f, "single key centred: equal left/right");
    CHECK(m.activeVoices() == 0, "voice released after the clip ends");
    Stats after = render(m, 4800);
    CHECK(after.peakL == 0 && after.peakR == 0, "silent again afterwards");

    // Hard-left keystroke: nothing on the right channel.
    m.trigger(SoundGroup::Space, -1.0f);
    Stats left = render(m, rate / 5);
    CHECK(left.peakL > 0.3f && left.peakR == 0.0f, "pan -1 is left only");
    m.trigger(SoundGroup::Enter, 1.0f);
    Stats right = render(m, rate / 5);
    CHECK(right.peakR > 0.3f && right.peakL == 0.0f, "pan +1 is right only");

    // Volume 0: silent, but voices still run and finish.
    m.setVolume(0.0f);
    m.trigger(SoundGroup::Default);
    Stats mute = render(m, rate / 10);
    CHECK(mute.peakL == 0 && mute.peakR == 0, "volume 0 is silent");
    CHECK(m.activeVoices() == 0, "muted voice still finishes");
    m.setVolume(1.0f);

    // Burst of 50 keys at once: voices are capped, nothing clips or turns into NaN.
    int accepted = 0;
    for (int i = 0; i < 50; ++i) accepted += m.trigger((SoundGroup)(i % GroupCount), (i % 3 - 1) * 0.3f) ? 1 : 0;
    CHECK(accepted == 50, "burst of 50 fits in the queue");
    std::vector<float> first(2 * 64);
    m.render(first.data(), 64);
    CHECK(m.activeVoices() == KeySoundMixer::MaxVoices, "burst fills every voice (oldest stolen)");
    Stats burst = render(m, rate / 5);
    CHECK(burst.finite, "burst: finite samples");
    CHECK(burst.peakL <= 1.0f && burst.peakR <= 1.0f, "burst: soft limiter keeps output within [-1, 1]");
    CHECK(m.activeVoices() == 0, "burst: all voices released");

    // Queue overflow: extra keystrokes are dropped, not crashed on.
    int ok = 0;
    for (int i = 0; i < 100; ++i) ok += m.trigger(SoundGroup::Default) ? 1 : 0;
    CHECK(ok == (int)KeySoundMixer::QueueSize, "queue accepts exactly QueueSize pending keystrokes");
    Stats overflow = render(m, rate / 5);
    CHECK(overflow.finite && overflow.peakL <= 1.0f, "overflow renders safely");
    CHECK(m.trigger(SoundGroup::Default), "queue usable again after rendering");

    // clear() drops pending keystrokes.
    m.clear();
    Stats cleared = render(m, 4800);
    CHECK(cleared.peakL == 0 && cleared.peakR == 0, "clear() drops pending keystrokes");

    // A custom bank where only "default" exists: every group falls back to it.
    auto bank = std::make_shared<SampleBank>();
    bank->clips[(int)SoundGroup::Default].push_back(std::vector<float>(480, 0.5f));
    m.setBank(bank, 1.0f, 0.0f, 0.0f);
    m.trigger(SoundGroup::Modifier);
    Stats fb = render(m, 960);
    CHECK(std::fabs(fb.peakL - 0.5f) < 1e-5f, "missing group falls back to default; no jitter when disabled");

    if (failures) { std::printf("%d check(s) failed\n", failures); return 1; }
    std::printf("All key sound mixer checks passed.\n");
    return 0;
}
