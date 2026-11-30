// KuroCat key-sound pack model + strict `pack.json` (formatVersion 1) parser, shared by Windows and Linux.
// Design: docs/design/keyboard-sound.md §4. Header-only, C++17, no third-party dependencies.
//
// A sound pack is a folder:  <pack-id>/pack.json  +  the WAV files it lists.
//
//   {
//     "formatVersion": 1,
//     "name": "Cherry MX Blue",          // required; optional "nameEn" / "nameRu"
//     "author": "you", "license": "CC0-1.0",
//     "volume": 1.0,                     // 0..2
//     "pitchJitter": 0.03,               // 0..0.2   random pitch change per keystroke
//     "gainJitterDb": 1.5,               // 0..6     random loudness change per keystroke
//     "groups": {
//       "default":   ["down_01.wav", "down_02.wav"],   // required, every other key falls back to it
//       "space":     ["space_01.wav"],
//       "enter":     ["enter_01.wav"],
//       "backspace": ["bs_01.wav"],
//       "modifier":  ["mod_01.wav"]
//     }
//   }
//
// Only key-down sounds exist for now. Rules match `.kurocat`: numbers are clamped, unknown fields are
// ignored, anything malformed rejects the whole pack with a reason in the current UI language.
#pragma once
#include "SkinSpec.hpp"   // skinjson::Parser / Value, skinparse::trimmedUtf8, kuro_i18n
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace kuro_sound {

enum class SoundGroup : int { Default = 0, Space, Enter, Backspace, Modifier };
constexpr int GroupCount = 5;

/// JSON key of a group inside "groups".
inline const char* groupKey(SoundGroup g) {
    switch (g) {
        case SoundGroup::Space:     return "space";
        case SoundGroup::Enter:     return "enter";
        case SoundGroup::Backspace: return "backspace";
        case SoundGroup::Modifier:  return "modifier";
        default:                    return "default";
    }
}

struct SoundPackSpec {
    static constexpr int FormatVersion = 1;
    static constexpr size_t MaxFileBytes = 64 * 1024;   // pack.json itself
    static constexpr int MaxFilesPerGroup = 16;
    static constexpr size_t MaxFileNameChars = 64;

    std::string name, nameEn, nameRu, author, license;
    float volume = 1.0f;
    float pitchJitter = 0.03f;
    float gainJitterDb = 1.5f;
    std::vector<std::string> files[GroupCount];         // indexed by SoundGroup; [Default] is never empty

    /// Files to play for a group; a group the pack leaves out uses "default".
    const std::vector<std::string>& filesFor(SoundGroup g) const {
        const auto& own = files[(int)g];
        return own.empty() ? files[(int)SoundGroup::Default] : own;
    }

    /// Name in the given UI language (kuro_i18n::LANG_*), falling back to "name".
    const std::string& displayName(int lang) const {
        if (lang == kuro_i18n::LANG_EN && !nameEn.empty()) return nameEn;
        if (lang == kuro_i18n::LANG_RU && !nameRu.empty()) return nameRu;
        return name;
    }

    /// A pack may only point at plain "*.wav" files inside its own folder.
    static bool isSafeFileName(const std::string& f) {
        if (f.empty() || f.size() > MaxFileNameChars || f[0] == '.') return false;
        for (unsigned char c : f) {
            if (c < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') return false;
        }
        if (f.size() < 5) return false;
        std::string ext = f.substr(f.size() - 4);
        for (char& ch : ext) ch = (char)std::tolower((unsigned char)ch);
        return ext == ".wav";
    }

    static bool parse(const std::string& bytes, SoundPackSpec& out, std::string& error);
    static bool loadFile(const std::string& path, SoundPackSpec& out, std::string& error);
};

namespace detail {

inline bool optionalString(const skinjson::Value* v, const char* field, size_t maxChars, std::string& out, std::string& error) {
    using skinjson::Value;
    if (!v || v->type == Value::JNull) return true;
    if (v->type != Value::JString) {
        error = std::string(field) + kuro_i18n::tr(" 必须是字符串", " must be a string", " должно быть строкой");
        return false;
    }
    out = skinparse::trimmedUtf8(v->s, maxChars);
    return true;
}

inline bool optionalNumber(const skinjson::Value* v, const char* field, double lo, double hi, float& out, std::string& error) {
    using skinjson::Value;
    if (!v || v->type == Value::JNull) return true;
    if (v->type != Value::JNumber) {
        error = std::string(field) + kuro_i18n::tr(" 必须是数字", " must be a number", " должно быть числом");
        return false;
    }
    out = (float)std::min(hi, std::max(lo, v->n));
    return true;
}

} // namespace detail

inline bool SoundPackSpec::parse(const std::string& bytes, SoundPackSpec& out, std::string& error) {
    using skinjson::Value;
    if (bytes.size() > MaxFileBytes) { error = kuro_i18n::tr("pack.json 超过 64 KB 上限", "pack.json is larger than the 64 KB limit", "pack.json больше допустимых 64 КБ"); return false; }
    if (bytes.empty()) { error = kuro_i18n::tr("pack.json 是空的", "pack.json is empty", "pack.json пустой"); return false; }
    Value root;
    {
        skinjson::Parser parser(bytes);
        if (!parser.parseDocument(root, error)) return false;
    }
    if (root.type != Value::JObject) { error = kuro_i18n::tr("pack.json 最外层必须是 JSON 对象 { … }", "The top level of pack.json must be a JSON object { … }", "Верхний уровень pack.json должен быть JSON-объектом { … }"); return false; }

    const Value* ver = root.get("formatVersion");
    if (!ver) { error = kuro_i18n::tr("缺少 formatVersion，这不是 KuroCat 音效包", "formatVersion is missing; this is not a KuroCat sound pack", "Нет formatVersion — это не звуковой пакет KuroCat"); return false; }
    if (ver->type != Value::JNumber || ver->n != std::floor(ver->n)) { error = kuro_i18n::tr("formatVersion 必须是整数", "formatVersion must be an integer", "formatVersion должно быть целым числом"); return false; }
    if (ver->n > FormatVersion) { error = kuro_i18n::tr("这个音效包使用了更新的格式（formatVersion ", "This sound pack uses a newer format (formatVersion ", "Звуковой пакет использует более новый формат (formatVersion ") + std::to_string((long long)ver->n) + kuro_i18n::tr("），请先升级 KuroCat", "). Please update KuroCat first", "). Сначала обновите KuroCat"); return false; }
    if (ver->n < 1) { error = kuro_i18n::tr("formatVersion 无效", "formatVersion is invalid", "Недопустимое значение formatVersion"); return false; }

    SoundPackSpec s;
    const Value* name = root.get("name");
    if (!name || name->type != Value::JString) { error = kuro_i18n::tr("缺少音效包名称 name", "The sound pack name (name) is missing", "Не указано название звукового пакета (name)"); return false; }
    s.name = skinparse::trimmedUtf8(name->s, 40);
    if (s.name.empty()) { error = kuro_i18n::tr("音效包名称 name 不能为空", "The sound pack name (name) can't be empty", "Название звукового пакета (name) не может быть пустым"); return false; }
    if (!detail::optionalString(root.get("nameEn"), "nameEn", 40, s.nameEn, error)) return false;
    if (!detail::optionalString(root.get("nameRu"), "nameRu", 40, s.nameRu, error)) return false;
    if (!detail::optionalString(root.get("author"), "author", 40, s.author, error)) return false;
    if (!detail::optionalString(root.get("license"), "license", 64, s.license, error)) return false;
    if (!detail::optionalNumber(root.get("volume"), "volume", 0.0, 2.0, s.volume, error)) return false;
    if (!detail::optionalNumber(root.get("pitchJitter"), "pitchJitter", 0.0, 0.2, s.pitchJitter, error)) return false;
    if (!detail::optionalNumber(root.get("gainJitterDb"), "gainJitterDb", 0.0, 6.0, s.gainJitterDb, error)) return false;

    const Value* groups = root.get("groups");
    if (!groups || groups->type != Value::JObject) { error = kuro_i18n::tr("缺少声音分组 groups", "The sound groups (groups) are missing", "Нет групп звуков (groups)"); return false; }
    for (int gi = 0; gi < GroupCount; ++gi) {
        const char* key = groupKey((SoundGroup)gi);
        const Value* list = groups->get(key);
        if (!list || list->type == Value::JNull) continue;
        std::string field = std::string("groups.") + key;
        if (list->type != Value::JArray) { error = field + kuro_i18n::tr(" 必须是文件名数组 [\"a.wav\", …]", " must be an array of file names [\"a.wav\", …]", " должно быть массивом имён файлов [\"a.wav\", …]"); return false; }
        if ((int)list->items.size() > MaxFilesPerGroup) { error = field + kuro_i18n::tr(" 最多 16 个文件", " can list at most 16 files", " может содержать не более 16 файлов"); return false; }
        for (size_t i = 0; i < list->items.size(); ++i) {
            const Value& f = list->items[i];
            std::string where = field + "[" + std::to_string(i) + "]";
            if (f.type != Value::JString) { error = where + kuro_i18n::tr(" 必须是文件名字符串", " must be a file name string", " должно быть строкой с именем файла"); return false; }
            if (!isSafeFileName(f.s)) { error = where + kuro_i18n::tr(" 必须是同一文件夹里的 .wav 文件名（不能含路径），现在是 \"", " must be the name of a .wav file in the same folder (no paths), got \"", " должно быть именем .wav-файла в той же папке (без пути), а сейчас \"") + skinparse::trimmedUtf8(f.s, 64) + "\""; return false; }
            s.files[gi].push_back(f.s);
        }
    }
    if (s.files[(int)SoundGroup::Default].empty()) { error = kuro_i18n::tr("groups.default 至少要有一个声音文件", "groups.default needs at least one sound file", "В groups.default нужен хотя бы один звуковой файл"); return false; }

    out = std::move(s);
    return true;
}

inline bool SoundPackSpec::loadFile(const std::string& path, SoundPackSpec& out, std::string& error) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { error = kuro_i18n::tr("无法打开 pack.json", "Can't open pack.json", "Не удаётся открыть pack.json"); return false; }
    std::string bytes;
    char buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) {
        bytes.append(buf, n);
        if (bytes.size() > MaxFileBytes) break;
    }
    std::fclose(f);
    return parse(bytes, out, error);
}

} // namespace kuro_sound
