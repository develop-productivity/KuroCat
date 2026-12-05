// Key-sound engine for Windows and Linux: KeySoundMixer + a miniaudio playback device + sound-pack loading.
// Design: docs/design/keyboard-sound.md §2. Header-only, C++17.
//
// IMPORTANT: this header compiles the miniaudio implementation, so include it from exactly ONE .cpp file
// per program (KuroCat's Windows and Linux apps are single translation units, so that is main.cpp).
// Linux: link with -ldl -lpthread -lm (audio libraries are loaded at runtime, no new package dependencies).
//
// Typical use:
//   KeySoundEngine snd;            snd.useSynthPack();   snd.setVolume(0.6f);   snd.setEnabled(true);
//   on each real key-down:         snd.trigger(SoundGroup::Space, pan);         // any thread, see trigger()
//   while the user is active:      snd.keepAlive();   // mouse moving / typing: opens the device early, in the background
//   about once per second:         snd.tick();        // closes the device after 30 s without activity
#pragma once

// ---- miniaudio: only what we use ----
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_MP3
#define MA_NO_FLAC
#define MA_ENABLE_ONLY_SPECIFIC_BACKENDS
#if defined(_WIN32)
  #define MA_ENABLE_WASAPI
  #define MA_ENABLE_WINMM
#elif defined(__APPLE__)
  #define MA_ENABLE_COREAUDIO
#else
  #define MA_ENABLE_PULSEAUDIO   // also PipeWire, through pipewire-pulse
  #define MA_ENABLE_ALSA
#endif
#define MINIAUDIO_IMPLEMENTATION
#include "../third_party/miniaudio/miniaudio.h"

#include "KeySoundMixer.hpp"
#include "SoundPackSpec.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#if defined(_WIN32)
  #include <windows.h>
#endif

namespace kuro_sound {

/// Sound group for a key. `Key` is the platform's PhysicalKey enum (Windows and Linux use the same names),
/// so all ports map keys identically.
template <typename Key>
inline SoundGroup soundGroupForKey(Key k) {
    switch (k) {
        case Key::Space: return SoundGroup::Space;
        case Key::Enter: return SoundGroup::Enter;
        case Key::Backspace:
        case Key::ForwardDelete: return SoundGroup::Backspace;
        case Key::LeftShift: case Key::RightShift:
        case Key::LeftControl: case Key::RightControl:
        case Key::LeftOption: case Key::RightOption:
        case Key::LeftCommand: case Key::RightCommand:
        case Key::CapsLock: case Key::Fn: return SoundGroup::Modifier;
        default: return SoundGroup::Default;
    }
}

class KeySoundEngine {
public:
    static constexpr int SampleRate = 48000;
    static constexpr size_t MaxWavBytes = 1024 * 1024;   // per file
    static constexpr double MaxClipSeconds = 2.0;

    KeySoundEngine() : mixer_(SampleRate) {}
    ~KeySoundEngine() {
        if (opener_.joinable()) opener_.join();
        std::lock_guard<std::mutex> lk(mu_);
        closeDevice();
    }
    KeySoundEngine(const KeySoundEngine&) = delete;
    KeySoundEngine& operator=(const KeySoundEngine&) = delete;

    // ---- settings ----

    /// When disabled the audio device is closed and keystrokes are ignored (zero cost).
    void setEnabled(bool on) {
        std::lock_guard<std::mutex> lk(mu_);
        enabled_ = on;
        if (!on) { closeDevice(); mixer_.clear(); }
    }
    bool enabled() const { return enabled_; }

    /// 0..1, applies immediately.
    void setVolume(float v) { mixer_.setVolume(v); }

    /// Seconds without keystrokes or keepAlive() before the device is closed (default 30).
    void setIdleTimeout(double seconds) { idleTimeout_ = seconds; }

    /// Use the built-in synthesized clicks.
    void useSynthPack() {
        std::lock_guard<std::mutex> lk(mu_);
        closeDevice();
        mixer_.setBank(SampleBank::synth(SampleRate));
    }

    /// Load `<dir>/pack.json` and its WAV files (UTF-8 path). On failure the current pack stays.
    bool loadPackFolder(const std::string& dir, std::string& error) {
        SoundPackSpec spec;
        std::string bytes;
        if (!readFile(dir + "/pack.json", SoundPackSpec::MaxFileBytes, bytes)) {
            error = kuro_i18n::tr("找不到 pack.json", "pack.json was not found", "Файл pack.json не найден");
            return false;
        }
        if (!SoundPackSpec::parse(bytes, spec, error)) return false;

        auto bank = std::make_shared<SampleBank>();
        for (int g = 0; g < GroupCount; ++g) {
            for (const std::string& file : spec.files[g]) {
                std::vector<float> clip;
                if (!decodeWav(dir + "/" + file, clip, error)) { error = file + ": " + error; return false; }
                bank->clips[g].push_back(std::move(clip));
            }
        }
        std::lock_guard<std::mutex> lk(mu_);
        closeDevice();
        mixer_.setBank(bank, spec.volume, spec.pitchJitter, spec.gainJitterDb);
        return true;
    }

    // ---- runtime ----

    /// Play a key-down sound. `pan` -1 (left) .. +1 (right).
    /// Thread-safe, but blocks briefly (tens of ms) when it has to open the audio device after a pause,
    /// so call it from the input thread, never from an audio callback.
    void trigger(SoundGroup g, float pan = 0.0f) {
        std::lock_guard<std::mutex> lk(mu_);
        if (!enabled_) return;
        lastActivity_ = now();
        if (!deviceOpen_) {
            if (deviceFailed_) return;        // no device; tick() allows a retry after 10 s
            openDevice();
            if (!deviceOpen_) return;
        }
        mixer_.trigger(g, pan);               // the callback picks it up on its next buffer
    }

    /// The user is active (mouse moving, typing): keep the device open, and if it is closed start opening it
    /// on a background thread so the next keystroke doesn't wait for it. Never blocks; call from any thread.
    void keepAlive() {
        std::lock_guard<std::mutex> lk(mu_);
        if (!enabled_) return;
        lastActivity_ = now();
        if (deviceOpen_ || deviceFailed_ || opening_) return;
        opening_ = true;
        if (opener_.joinable()) opener_.join();   // the previous opener already finished (opening_ was false)
        opener_ = std::thread([this] {
            std::lock_guard<std::mutex> lk2(mu_);
            if (enabled_ && !deviceOpen_ && !deviceFailed_) openDevice();
            opening_ = false;
        });
    }

    /// Call periodically (e.g. once per second) from any thread: closes the device after the idle timeout,
    /// and retries a failed device every 10 s (e.g. headphones plugged in later).
    void tick() {
        std::lock_guard<std::mutex> lk(mu_);
        double t = now();
        if (deviceOpen_ && t - lastActivity_ > idleTimeout_) closeDevice();
        if (deviceFailed_ && t - lastFailure_ > 10.0) deviceFailed_ = false;
    }

    /// Close the device now (system going to sleep, app quitting). It reopens on the next keystroke.
    void suspend() {
        std::lock_guard<std::mutex> lk(mu_);
        closeDevice();
    }

    bool isDeviceOpen() const { return deviceOpen_; }
    bool deviceFailed() const { return deviceFailed_; }

    /// e.g. "PulseAudio", "WASAPI"; empty while the device is closed.
    std::string backendName() const {
        std::lock_guard<std::mutex> lk(mu_);
        if (!deviceOpen_) return {};
        return ma_get_backend_name(device_.pContext->backend);
    }

    /// Approximate output buffer latency in milliseconds; 0 while closed.
    double bufferLatencyMs() const {
        std::lock_guard<std::mutex> lk(mu_);
        if (!deviceOpen_) return 0.0;
        double frames = (double)device_.playback.internalPeriodSizeInFrames * (double)device_.playback.internalPeriods;
        return frames * 1000.0 / (double)device_.playback.internalSampleRate;
    }

private:
    static double now() {
        using namespace std::chrono;
        return duration<double>(steady_clock::now().time_since_epoch()).count();
    }

    static void dataCallback(ma_device* device, void* out, const void*, ma_uint32 frames) {
        auto* self = static_cast<KeySoundEngine*>(device->pUserData);
        self->mixer_.render(static_cast<float*>(out), frames);
    }

    // mu_ held
    void openDevice() {
        ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
        cfg.playback.format = ma_format_f32;
        cfg.playback.channels = 2;
        cfg.sampleRate = SampleRate;
        cfg.dataCallback = &KeySoundEngine::dataCallback;
        cfg.pUserData = this;
        cfg.performanceProfile = ma_performance_profile_low_latency;
        cfg.periodSizeInMilliseconds = 10;
        cfg.noPreSilencedOutputBuffer = MA_TRUE;   // render() writes every sample
        if (ma_device_init(nullptr, &cfg, &device_) != MA_SUCCESS) { markFailed(); return; }
        if (ma_device_start(&device_) != MA_SUCCESS) { ma_device_uninit(&device_); markFailed(); return; }
        deviceOpen_ = true;
    }

    // mu_ held. Fully uninitialises the device: an open-but-idle stream would keep Windows from sleeping.
    void closeDevice() {
        if (!deviceOpen_) return;
        ma_device_uninit(&device_);   // waits for the callback to finish
        deviceOpen_ = false;
        mixer_.clear();
    }

    void markFailed() {
        deviceFailed_ = true;
        lastFailure_ = now();
        mixer_.clear();
    }

    static bool readFile(const std::string& utf8Path, size_t maxBytes, std::string& out) {
#if defined(_WIN32)
        int wn = MultiByteToWideChar(CP_UTF8, 0, utf8Path.c_str(), -1, nullptr, 0);
        if (wn <= 0) return false;
        std::wstring wpath((size_t)wn, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, utf8Path.c_str(), -1, &wpath[0], wn);
        FILE* f = nullptr;
        if (_wfopen_s(&f, wpath.c_str(), L"rb") != 0) f = nullptr;
#else
        FILE* f = std::fopen(utf8Path.c_str(), "rb");
#endif
        if (!f) return false;
        out.clear();
        char buf[8192];
        size_t n;
        bool tooBig = false;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) {
            out.append(buf, n);
            if (out.size() > maxBytes) { tooBig = true; break; }
        }
        std::fclose(f);
        return !tooBig;
    }

    /// Decode a WAV file to mono float at SampleRate.
    static bool decodeWav(const std::string& path, std::vector<float>& clip, std::string& error) {
        std::string bytes;
        if (!readFile(path, MaxWavBytes, bytes)) {
            error = kuro_i18n::tr("无法读取，或文件超过 1 MB", "can't be read, or is larger than 1 MB", "не читается или больше 1 МБ");
            return false;
        }
        ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, 1, SampleRate);
        cfg.encodingFormat = ma_encoding_format_wav;
        ma_decoder dec;
        if (ma_decoder_init_memory(bytes.data(), bytes.size(), &cfg, &dec) != MA_SUCCESS) {
            error = kuro_i18n::tr("不是有效的 WAV 音频", "is not a valid WAV file", "не является корректным WAV-файлом");
            return false;
        }
        const size_t maxFrames = (size_t)(MaxClipSeconds * SampleRate);
        clip.assign(maxFrames, 0.0f);
        ma_uint64 got = 0;
        ma_decoder_read_pcm_frames(&dec, clip.data(), maxFrames, &got);
        ma_decoder_uninit(&dec);
        clip.resize((size_t)got);
        if (clip.empty()) {
            error = kuro_i18n::tr("没有音频数据", "contains no audio", "не содержит звука");
            return false;
        }
        // 2 ms fade-out so a truncated or untrimmed clip never ends with a click.
        size_t fade = std::min(clip.size(), (size_t)(SampleRate / 500));
        for (size_t i = 0; i < fade; ++i) clip[clip.size() - 1 - i] *= (float)i / (float)fade;
        return true;
    }

    mutable std::mutex mu_;
    KeySoundMixer mixer_;
    ma_device device_{};
    std::atomic<bool> deviceOpen_{false};
    std::atomic<bool> deviceFailed_{false};
    std::atomic<bool> enabled_{true};
    std::thread opener_;          // background device open started by keepAlive()
    bool opening_ = false;        // mu_
    double lastActivity_ = 0.0;   // last trigger() or keepAlive()
    double lastFailure_ = 0.0;
    double idleTimeout_ = 30.0;
};

} // namespace kuro_sound
