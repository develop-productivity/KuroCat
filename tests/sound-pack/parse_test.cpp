// Key-sound checks: strict `pack.json` parser (shared/SoundPackSpec.hpp) and the built-in synthesized
// clicks (shared/KeySoundSynth.hpp). No GUI, no audio device. Run from the repo root:
//   c++ -std=c++17 -O2 -I shared tests/sound-pack/parse_test.cpp -o /tmp/sound_test && /tmp/sound_test
// To listen to the synthesized clicks, also write them out as WAV files:
//   /tmp/sound_test --write-wavs /tmp/kurocat-clicks
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include "../../shared/SoundPackSpec.hpp"
#include "../../shared/KeySoundSynth.hpp"

using namespace kuro_sound;

static int failures = 0;
#define CHECK(cond, msg) do { if (!(cond)) { std::printf("FAIL: %s\n", msg); ++failures; } } while (0)

static void rejects(const std::string& json, const char* fragment) {
    SoundPackSpec s; std::string err;
    bool ok = SoundPackSpec::parse(json, s, err);
    if (ok) { std::printf("FAIL: accepted invalid pack: %s\n", json.substr(0, 80).c_str()); ++failures; return; }
    if (err.find(fragment) == std::string::npos) { std::printf("FAIL: error for %s\n      was \"%s\", expected to mention \"%s\"\n", json.substr(0, 60).c_str(), err.c_str(), fragment); ++failures; }
}

static SoundPackSpec accepts(const std::string& json) {
    SoundPackSpec s; std::string err;
    if (!SoundPackSpec::parse(json, s, err)) { std::printf("FAIL: rejected valid pack (%s): %s\n", err.c_str(), json.substr(0, 80).c_str()); ++failures; }
    return s;
}

static bool writeWav(const std::string& path, const std::vector<float>& samples, int sampleRate) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    uint32_t dataBytes = (uint32_t)samples.size() * 2;
    std::fwrite("RIFF", 1, 4, f); u32(36 + dataBytes); std::fwrite("WAVE", 1, 4, f);
    std::fwrite("fmt ", 1, 4, f); u32(16); u16(1); u16(1); u32((uint32_t)sampleRate); u32((uint32_t)sampleRate * 2); u16(2); u16(16);
    std::fwrite("data", 1, 4, f); u32(dataBytes);
    for (float s : samples) {
        float c = std::max(-1.0f, std::min(1.0f, s));
        u16((uint16_t)(int16_t)std::lround(c * 32767.0f));
    }
    std::fclose(f);
    return true;
}

int main(int argc, char** argv) {
    // ---- pack.json parser ----
    SoundPackSpec min = accepts(R"({"formatVersion":1,"name":"Blue","groups":{"default":["a.wav"]}})");
    CHECK(min.name == "Blue" && min.files[0].size() == 1, "minimal pack");
    CHECK(min.volume == 1.0f && min.pitchJitter == 0.03f && min.gainJitterDb == 1.5f, "defaults kept");
    CHECK(&min.filesFor(SoundGroup::Space) == &min.files[(int)SoundGroup::Default], "missing group falls back to default");

    SoundPackSpec full = accepts(R"({"formatVersion":1,"name":"  青轴  ","nameEn":"Blue","nameRu":"Синий","author":"me","license":"CC0-1.0",
        "volume":9,"pitchJitter":-1,"gainJitterDb":2,"unknownField":{"x":1},
        "groups":{"default":["a.wav","B.WAV"],"space":["s.wav"],"enter":null,"backspace":["bs.wav"],"modifier":["m.wav"],"mouse":["x.wav"]}})");
    CHECK(full.name == "青轴", "name is trimmed");
    CHECK(full.displayName(kuro_i18n::LANG_EN) == "Blue" && full.displayName(kuro_i18n::LANG_RU) == "Синий" && full.displayName(kuro_i18n::LANG_ZH) == "青轴", "display name per language");
    CHECK(full.volume == 2.0f && full.pitchJitter == 0.0f && full.gainJitterDb == 2.0f, "numbers are clamped");
    CHECK(full.files[0].size() == 2 && full.filesFor(SoundGroup::Space)[0] == "s.wav", "groups read");
    CHECK(full.filesFor(SoundGroup::Enter)[0] == "a.wav", "null group falls back to default");

    // Malformed input is rejected with a Chinese reason (default UI language)
    rejects("", "空");
    rejects("{", "JSON");
    rejects("[1]", "JSON 对象");
    rejects(R"({"name":"x","groups":{"default":["a.wav"]}})", "formatVersion");
    rejects(R"({"formatVersion":2,"name":"x","groups":{"default":["a.wav"]}})", "升级");
    rejects(R"({"formatVersion":1.5,"name":"x","groups":{"default":["a.wav"]}})", "整数");
    rejects(R"({"formatVersion":1,"groups":{"default":["a.wav"]}})", "name");
    rejects(R"({"formatVersion":1,"name":"  ","groups":{"default":["a.wav"]}})", "不能为空");
    rejects(R"({"formatVersion":1,"name":"x","author":5,"groups":{"default":["a.wav"]}})", "author");
    rejects(R"({"formatVersion":1,"name":"x","volume":"loud","groups":{"default":["a.wav"]}})", "volume");
    rejects(R"({"formatVersion":1,"name":"x"})", "groups");
    rejects(R"({"formatVersion":1,"name":"x","groups":{}})", "groups.default");
    rejects(R"({"formatVersion":1,"name":"x","groups":{"default":[]}})", "groups.default");
    rejects(R"({"formatVersion":1,"name":"x","groups":{"default":"a.wav"}})", "数组");
    rejects(R"({"formatVersion":1,"name":"x","groups":{"default":[1]}})", "groups.default[0]");
    rejects(R"({"formatVersion":1,"name":"x","groups":{"default":["a.wav"],"space":["../a.wav"]}})", "groups.space[0]");
    rejects(R"({"formatVersion":1,"name":"x","groups":{"default":["sub/a.wav"]}})", "路径");
    rejects(R"({"formatVersion":1,"name":"x","groups":{"default":["C:\\a.wav"]}})", "路径");
    rejects(R"({"formatVersion":1,"name":"x","groups":{"default":["a.ogg"]}})", ".wav");
    rejects(R"({"formatVersion":1,"name":"x","groups":{"default":[".wav"]}})", ".wav");
    rejects(R"({"formatVersion":1,"name":"x","groups":{"default":["a.wav","a.wav","a.wav","a.wav","a.wav","a.wav","a.wav","a.wav","a.wav","a.wav","a.wav","a.wav","a.wav","a.wav","a.wav","a.wav","a.wav"]}})", "16");

    // Error messages follow the UI language
    kuro_i18n::currentLanguage() = kuro_i18n::LANG_EN;
    rejects(R"({"formatVersion":1,"name":"x","groups":{}})", "needs at least one");
    kuro_i18n::currentLanguage() = kuro_i18n::LANG_RU;
    rejects(R"({"formatVersion":1,"name":"x","groups":{}})", "хотя бы один");
    kuro_i18n::currentLanguage() = kuro_i18n::LANG_ZH;

    // ---- synthesized clicks ----
    const int rates[] = {44100, 48000};
    for (int rate : rates) {
        for (int g = 0; g < GroupCount; ++g) {
            for (int v = 0; v < SynthVariants; ++v) {
                std::vector<float> a = synthClick((SoundGroup)g, v, rate);
                char label[96];
                std::snprintf(label, sizeof label, "synth %s #%d @%d", groupKey((SoundGroup)g), v, rate);
                float expectMs = synthRecipe((SoundGroup)g).lengthMs;
                bool lengthOk = std::fabs((float)a.size() - expectMs * 0.001f * rate) <= 1.0f;
                float peak = 0.0f; bool finite = true;
                for (float s : a) { peak = std::max(peak, std::fabs(s)); finite = finite && std::isfinite(s); }
                if (!lengthOk) { std::printf("FAIL: %s has %zu samples\n", label, a.size()); ++failures; }
                if (!finite) { std::printf("FAIL: %s contains NaN/Inf\n", label); ++failures; }
                if (!(peak > 0.3f && peak <= 1.0f)) { std::printf("FAIL: %s peak %.3f out of range\n", label, peak); ++failures; }
                if (std::fabs(a.back()) > 0.01f || std::fabs(a.front()) > 0.01f) { std::printf("FAIL: %s does not start/end near silence\n", label); ++failures; }
                CHECK(synthClick((SoundGroup)g, v, rate) == a, "synth is deterministic");
            }
            CHECK(synthClick((SoundGroup)g, 0, rate) != synthClick((SoundGroup)g, 1, rate), "variants differ");
        }
    }
    CHECK(synthClick(SoundGroup::Default, 5, 48000) == synthClick(SoundGroup::Default, 1, 48000), "variant wraps around");
    CHECK(std::string(synthPackName(kuro_i18n::LANG_EN)) == "Synth Click", "synth pack name");

    // Optional: write every click as WAV so a human can listen to them.
    for (int i = 1; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], "--write-wavs") != 0) continue;
        std::string dir = argv[i + 1];
        for (int g = 0; g < GroupCount; ++g) {
            for (int v = 0; v < SynthVariants; ++v) {
                std::string path = dir + "/" + groupKey((SoundGroup)g) + "_" + std::to_string(v + 1) + ".wav";
                if (!writeWav(path, synthClick((SoundGroup)g, v, 48000), 48000)) { std::printf("FAIL: can't write %s (does the folder exist?)\n", path.c_str()); ++failures; }
            }
        }
        // A short "typing" demo: default keys with Space / Enter / Backspace / Shift mixed in.
        const SoundGroup seq[] = {SoundGroup::Modifier, SoundGroup::Default, SoundGroup::Default, SoundGroup::Default, SoundGroup::Space,
                                  SoundGroup::Default, SoundGroup::Default, SoundGroup::Backspace, SoundGroup::Default, SoundGroup::Default,
                                  SoundGroup::Space, SoundGroup::Default, SoundGroup::Default, SoundGroup::Default, SoundGroup::Enter};
        std::vector<float> demo((size_t)(48000 * 2.4), 0.0f);
        size_t pos = 2400;
        int variant = 0;
        for (SoundGroup g : seq) {
            std::vector<float> c = synthClick(g, variant++, 48000);
            for (size_t k = 0; k < c.size() && pos + k < demo.size(); ++k) demo[pos + k] += c[k];
            pos += (size_t)(48000 * (0.11 + 0.05 * ((variant * 37) % 7) / 6.0));   // uneven, human-ish rhythm
        }
        std::string path = dir + "/typing_demo.wav";
        if (!writeWav(path, demo, 48000)) { std::printf("FAIL: can't write %s\n", path.c_str()); ++failures; }
        else std::printf("wrote %d clicks + typing_demo.wav to %s\n", GroupCount * SynthVariants, dir.c_str());
    }

    if (failures) { std::printf("%d check(s) failed\n", failures); return 1; }
    std::printf("All sound pack checks passed.\n");
    return 0;
}
