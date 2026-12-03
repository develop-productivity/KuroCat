// Listen to the key-sound engine through the real audio device (shared/KeySoundEngine.hpp).
// Not run in CI (needs speakers). Build and run from the repo root:
//   Linux:   c++ -std=c++17 -O2 -I shared tests/key-sound/play_demo.cpp -o /tmp/play_demo -ldl -lpthread -lm && /tmp/play_demo
//   Windows: cl /std:c++17 /O2 /EHsc /utf-8 /I shared tests\key-sound\play_demo.cpp ole32.lib
// Optional: /tmp/play_demo path/to/sound-pack-folder   (plays a WAV pack instead of the synthesized clicks)
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>
#include "../../shared/KeySoundEngine.hpp"

using namespace kuro_sound;

static void sleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

int main(int argc, char** argv) {
    KeySoundEngine snd;
    snd.setVolume(0.8f);
    snd.setIdleTimeout(1.5);   // short, so the demo can show the device closing and reopening
    if (argc > 1) {
        std::string err;
        if (!snd.loadPackFolder(argv[1], err)) { std::printf("Could not load pack: %s\n", err.c_str()); return 1; }
        std::printf("Pack: %s\n", argv[1]);
    } else {
        snd.useSynthPack();
        std::printf("Pack: built-in %s\n", synthPackName(kuro_i18n::LANG_EN));
    }

    // 1. Typing: "Hello world" with Shift, Space, a typo + Backspace and Enter. Pan follows the keyboard.
    std::printf("\n[1/4] typing demo ...\n");
    struct K { SoundGroup g; float pan; int gapMs; };
    const K typing[] = {
        {SoundGroup::Modifier, -0.30f, 60},  {SoundGroup::Default, 0.10f, 140}, {SoundGroup::Default, -0.15f, 120},
        {SoundGroup::Default, 0.20f, 110},   {SoundGroup::Default, 0.20f, 130}, {SoundGroup::Default, 0.25f, 150},
        {SoundGroup::Space, 0.0f, 170},      {SoundGroup::Default, -0.20f, 120}, {SoundGroup::Default, 0.25f, 110},
        {SoundGroup::Default, -0.10f, 140},  {SoundGroup::Backspace, 0.30f, 260}, {SoundGroup::Default, -0.10f, 130},
        {SoundGroup::Default, 0.20f, 120},   {SoundGroup::Default, -0.15f, 140}, {SoundGroup::Enter, 0.32f, 400},
    };
    for (const K& k : typing) {
        auto t0 = std::chrono::steady_clock::now();
        snd.trigger(k.g, k.pan);
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (ms > 5.0) std::printf("      (opening the device took %.0f ms)\n", ms);
        sleepMs(k.gapMs);
    }
    if (snd.deviceFailed()) { std::printf("No audio device could be opened.\n"); return 1; }
    std::printf("      backend: %s, output buffer ~%.1f ms\n", snd.backendName().c_str(), snd.bufferLatencyMs());

    // 2. Stress: 30 keys in half a second, then 10 keys pressed at the very same moment.
    std::printf("[2/4] fast burst + 10 keys at once ...\n");
    for (int i = 0; i < 30; ++i) { snd.trigger((SoundGroup)(i % 5 == 4 ? 1 : 0), ((i * 7) % 9 - 4) * 0.08f); sleepMs(16); }
    sleepMs(300);
    for (int i = 0; i < 10; ++i) snd.trigger((SoundGroup)(i % GroupCount), (i - 5) * 0.07f);
    sleepMs(500);

    // 3. Idle timeout: the device closes after 1.5 s without keys, and reopens on the next key.
    std::printf("[3/4] idle: waiting for the device to close ...\n");
    for (int i = 0; i < 25 && snd.isDeviceOpen(); ++i) { snd.tick(); sleepMs(100); }
    std::printf("      device %s after idle\n", snd.isDeviceOpen() ? "STILL OPEN (unexpected)" : "closed");
    snd.trigger(SoundGroup::Enter, 0.0f);
    std::printf("      device %s on the next key\n", snd.isDeviceOpen() ? "reopened" : "did NOT reopen (unexpected)");
    sleepMs(400);

    // 4. Pre-opening: after idle, activity (mouse moving) opens the device in the background,
    //    so the next keystroke plays without waiting.
    std::printf("[4/4] pre-open on activity ...\n");
    for (int i = 0; i < 25 && snd.isDeviceOpen(); ++i) { snd.tick(); sleepMs(100); }
    auto k0 = std::chrono::steady_clock::now();
    snd.keepAlive();
    double kaMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - k0).count();
    sleepMs(300);
    auto t0 = std::chrono::steady_clock::now();
    snd.trigger(SoundGroup::Space, 0.0f);
    double trMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("      keepAlive() returned in %.2f ms; device %s; next key waited %.2f ms\n",
                kaMs, snd.isDeviceOpen() ? "open" : "NOT open (unexpected)", trMs);
    sleepMs(400);

    std::printf("\nDone.\n");
    return 0;
}
