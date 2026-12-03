// Type in the terminal and hear each key through the key-sound engine — to judge how "in time" the
// sound feels on a given machine (e.g. native macOS vs WSL). Not run in CI. macOS / Linux terminals only.
// Build and run from the repo root:
//   macOS: c++ -std=c++17 -O2 -I shared tests/key-sound/type_test.cpp -o /tmp/type_test
//              -framework CoreFoundation -framework CoreAudio -framework AudioToolbox && /tmp/type_test
//          (one line)
//   Linux: c++ -std=c++17 -O2 -I shared tests/key-sound/type_test.cpp -o /tmp/type_test -ldl -lpthread -lm && /tmp/type_test
// Optional arguments: [pack folder] — plays a WAV pack instead of the built-in synthesized clicks.
// Space, Enter and Backspace use their own sounds; every other key the normal one. Esc quits.
// Note: the terminal repeats a held key, so holding a key repeats the sound (the real app plays once per press).
#include <cstdio>
#include <string>
#include <poll.h>
#include <termios.h>
#include <unistd.h>
#include "../../shared/KeySoundEngine.hpp"

using namespace kuro_sound;

static termios g_saved;
static void restoreTerminal() { tcsetattr(STDIN_FILENO, TCSANOW, &g_saved); }

int main(int argc, char** argv) {
    KeySoundEngine snd;
    snd.setVolume(0.8f);
    if (argc > 1) {
        std::string err;
        if (!snd.loadPackFolder(argv[1], err)) { std::printf("Could not load pack: %s\n", err.c_str()); return 1; }
        std::printf("Pack: %s\n", argv[1]);
    } else {
        snd.useSynthPack();
        std::printf("Pack: built-in %s\n", synthPackName(kuro_i18n::LANG_EN));
    }
    snd.trigger(SoundGroup::Default);   // open the device now (and play one click), not on the first key
    if (snd.deviceFailed()) { std::printf("No audio device could be opened.\n"); return 1; }
    std::printf("Audio: %s, output buffer ~%.1f ms\n", snd.backendName().c_str(), snd.bufferLatencyMs());
    std::printf("Type anything (Space / Enter / Backspace have their own sounds). Esc quits.\n");
    std::fflush(stdout);

    if (tcgetattr(STDIN_FILENO, &g_saved) != 0) { std::printf("stdin is not a terminal.\n"); return 1; }
    termios raw = g_saved;
    raw.c_lflag &= ~(ICANON | ECHO);   // one byte at a time, no echo
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSANOW, &raw);
    std::atexit(restoreTerminal);

    int keys = 0;
    for (;;) {
        pollfd p{ STDIN_FILENO, POLLIN, 0 };
        int r = poll(&p, 1, 1000);
        if (r == 0) { snd.tick(); continue; }   // idle second: lets the engine close the device after 30 s
        unsigned char c = 0;
        if (read(STDIN_FILENO, &c, 1) != 1) break;
        if (c == 0x1B) {
            // A lone Esc quits; Esc followed by more bytes is an arrow/function key.
            pollfd more{ STDIN_FILENO, POLLIN, 0 };
            if (poll(&more, 1, 30) <= 0) break;
            unsigned char seq[8];
            (void)!read(STDIN_FILENO, seq, sizeof seq);
            snd.trigger(SoundGroup::Default);
        } else if (c == ' ') {
            snd.trigger(SoundGroup::Space);
        } else if (c == '\r' || c == '\n') {
            snd.trigger(SoundGroup::Enter);
        } else if (c == 0x7F || c == 0x08) {
            snd.trigger(SoundGroup::Backspace);
        } else if ((c & 0xC0) == 0x80) {
            continue;                           // UTF-8 continuation byte: same character, no extra sound
        } else {
            snd.trigger(SoundGroup::Default);
        }
        ++keys;
    }
    std::printf("\n%d keys. Bye.\n", keys);
    return 0;
}
