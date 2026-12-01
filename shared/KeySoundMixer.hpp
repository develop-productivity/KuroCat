// Real-time mixer for key sounds. Platform-neutral and allocation-free on the audio thread.
// Design: docs/design/keyboard-sound.md §2.3. Header-only, C++17, no dependencies.
//
// Threads:
//   * "producer" — whoever reports keystrokes. Calls trigger(). Calls must not overlap (one thread,
//     or several threads that already hold a common lock).
//   * "consumer" — the audio callback. Calls render().
//   The two sides only share a lock-free single-producer/single-consumer ring and an atomic volume.
//   setBank() / clear() must only be called while render() is NOT running (e.g. audio device stopped).
#pragma once
#include "SoundPackSpec.hpp"   // SoundGroup, GroupCount
#include "KeySoundSynth.hpp"   // synthClick, detail::Lcg
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

namespace kuro_sound {

/// Decoded clips (mono float at the mixer's sample rate), grouped like the pack.
struct SampleBank {
    std::vector<std::vector<float>> clips[GroupCount];

    /// Clips for a group; a group without clips uses "default".
    const std::vector<std::vector<float>>& clipsFor(SoundGroup g) const {
        const auto& own = clips[(int)g];
        return own.empty() ? clips[(int)SoundGroup::Default] : own;
    }
    bool empty() const { return clips[(int)SoundGroup::Default].empty(); }

    static std::shared_ptr<SampleBank> synth(int sampleRate) {
        auto bank = std::make_shared<SampleBank>();
        for (int g = 0; g < GroupCount; ++g)
            for (int v = 0; v < SynthVariants; ++v) bank->clips[g].push_back(synthClick((SoundGroup)g, v, sampleRate));
        return bank;
    }
};

class KeySoundMixer {
public:
    static constexpr int MaxVoices = 24;
    static constexpr int MaxFading = 8;      // stolen voices fading out
    static constexpr uint32_t QueueSize = 64; // power of two

    explicit KeySoundMixer(int sampleRate) : sampleRate_(sampleRate), rng_(0xC1A55u) {
        fadeFrames_ = std::max(1, sampleRate / 500);   // 2 ms
    }

    int sampleRate() const { return sampleRate_; }

    /// Not while rendering. `packVolume` 0..2, `pitchJitter` 0..0.2, `gainJitterDb` 0..6.
    void setBank(std::shared_ptr<const SampleBank> bank, float packVolume = 1.0f, float pitchJitter = 0.03f, float gainJitterDb = 1.5f) {
        clear();
        bank_ = std::move(bank);
        packVolume_ = packVolume;
        pitchJitter_ = pitchJitter;
        gainJitterDb_ = gainJitterDb;
        for (int& last : lastClip_) last = -1;
    }

    /// Master volume 0..1. Safe from any thread.
    void setVolume(float v) { volume_.store(std::min(1.0f, std::max(0.0f, v)), std::memory_order_relaxed); }
    float volume() const { return volume_.load(std::memory_order_relaxed); }

    /// Producer side. `pan` -1 (left) .. +1 (right). Returns false if the queue is full or no pack is loaded.
    bool trigger(SoundGroup g, float pan = 0.0f) {
        const SampleBank* bank = bank_.get();
        if (!bank || bank->empty()) return false;
        const auto& list = bank->clipsFor(g);
        int count = (int)list.size();
        int pick = (int)(rng_.uniform() * (float)count);
        int& last = lastClip_[(int)g];
        if (count > 1 && pick == last) pick = (pick + 1 + (int)(rng_.uniform() * (float)(count - 1))) % count;   // never the same clip twice in a row
        last = pick;

        Event e;
        e.clip = &list[(size_t)pick];
        e.step = 1.0f + pitchJitter_ * rng_.signedUnit();
        e.gain = packVolume_ * std::pow(10.0f, gainJitterDb_ * rng_.signedUnit() / 20.0f);
        pan = std::min(1.0f, std::max(-1.0f, pan));
        e.gainL = e.gain * std::min(1.0f, 1.0f - pan);
        e.gainR = e.gain * std::min(1.0f, 1.0f + pan);

        uint32_t head = head_.load(std::memory_order_relaxed);
        uint32_t tail = tail_.load(std::memory_order_acquire);
        if (head - tail >= QueueSize) return false;   // consumer is behind; drop this keystroke
        queue_[head & (QueueSize - 1)] = e;
        head_.store(head + 1, std::memory_order_release);
        return true;
    }

    /// Consumer side (audio thread). Writes `frames` interleaved stereo float frames.
    void render(float* out, uint32_t frames) {
        // 1. Start voices for queued keystrokes.
        uint32_t tail = tail_.load(std::memory_order_relaxed);
        uint32_t head = head_.load(std::memory_order_acquire);
        while (tail != head) {
            startVoice(queue_[tail & (QueueSize - 1)]);
            ++tail;
        }
        tail_.store(tail, std::memory_order_release);

        // 2. Mix.
        const float master = volume_.load(std::memory_order_relaxed);
        for (uint32_t i = 0; i < frames; ++i) {
            float l = 0.0f, r = 0.0f;
            for (Voice& v : voices_) {
                if (!v.clip) continue;
                float s = v.sample();
                l += s * v.gainL; r += s * v.gainR;
                if (!v.advance()) v.clip = nullptr;
            }
            for (Fading& f : fading_) {
                if (!f.voice.clip) continue;
                float k = (float)f.left / (float)fadeFrames_;
                float s = f.voice.sample() * k;
                l += s * f.voice.gainL; r += s * f.voice.gainR;
                if (--f.left <= 0 || !f.voice.advance()) f.voice.clip = nullptr;
            }
            out[2 * i] = softLimit(l * master);
            out[2 * i + 1] = softLimit(r * master);
        }
    }

    /// Not while rendering: drop every voice and pending keystroke.
    void clear() {
        for (Voice& v : voices_) v.clip = nullptr;
        for (Fading& f : fading_) f.voice.clip = nullptr;
        tail_.store(head_.load(std::memory_order_acquire), std::memory_order_release);
    }

    /// Consumer-thread / test helper.
    int activeVoices() const {
        int n = 0;
        for (const Voice& v : voices_) n += v.clip ? 1 : 0;
        return n;
    }

private:
    struct Event {
        const std::vector<float>* clip = nullptr;
        float step = 1.0f, gain = 1.0f, gainL = 1.0f, gainR = 1.0f;
    };
    struct Voice {
        const std::vector<float>* clip = nullptr;
        double pos = 0.0;
        float step = 1.0f, gainL = 1.0f, gainR = 1.0f;
        uint64_t startedAt = 0;
        float sample() const {   // linear interpolation (pitch shift = playback speed)
            size_t i = (size_t)pos;
            const auto& c = *clip;
            float a = c[i];
            float b = (i + 1 < c.size()) ? c[i + 1] : 0.0f;
            return a + (b - a) * (float)(pos - (double)i);
        }
        bool advance() { pos += step; return pos < (double)clip->size(); }
    };
    struct Fading { Voice voice; int left = 0; };

    void startVoice(const Event& e) {
        if (!e.clip || e.clip->empty()) return;
        Voice* slot = nullptr;
        for (Voice& v : voices_) if (!v.clip) { slot = &v; break; }
        if (!slot) {
            // All busy: steal the oldest voice and let it fade out over 2 ms so it doesn't click.
            slot = &voices_[0];
            for (Voice& v : voices_) if (v.startedAt < slot->startedAt) slot = &v;
            Fading* f = &fading_[0];
            for (Fading& x : fading_) if (!x.voice.clip || x.left < f->left) { f = &x; if (!x.voice.clip) break; }
            f->voice = *slot;
            f->left = fadeFrames_;
        }
        slot->clip = e.clip;
        slot->pos = 0.0;
        slot->step = e.step;
        slot->gainL = e.gainL;
        slot->gainR = e.gainR;
        slot->startedAt = ++voiceCounter_;
    }

    /// Transparent below 0.8, then bends smoothly towards 1.0: many simultaneous keys never clip.
    static float softLimit(float x) {
        float a = std::fabs(x);
        if (a <= 0.8f) return x;
        float y = 0.8f + 0.2f * std::tanh((a - 0.8f) / 0.2f);
        return x < 0.0f ? -y : y;
    }

    int sampleRate_;
    int fadeFrames_;
    std::shared_ptr<const SampleBank> bank_;
    float packVolume_ = 1.0f, pitchJitter_ = 0.03f, gainJitterDb_ = 1.5f;
    std::atomic<float> volume_{0.6f};

    // producer-only state
    detail::Lcg rng_;
    int lastClip_[GroupCount] = {-1, -1, -1, -1, -1};

    // ring buffer
    Event queue_[QueueSize];
    std::atomic<uint32_t> head_{0};
    std::atomic<uint32_t> tail_{0};

    // consumer-only state
    Voice voices_[MaxVoices];
    Fading fading_[MaxFading];
    uint64_t voiceCounter_ = 0;
};

} // namespace kuro_sound
