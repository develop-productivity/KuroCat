# miniaudio (vendored)

Audio output for KuroCat's key sounds on Windows and Linux (`shared/KeySoundEngine.hpp`).

| | |
|---|---|
| Project | https://github.com/mackron/miniaudio |
| Version | **0.11.26** (tag `0.11.26`, released 2026-10-31) |
| Files | `miniaudio.h`, `LICENSE`, copied unmodified from the tag |
| License | Public Domain (Unlicense) or MIT No Attribution, at your choice — see `LICENSE` |
| `miniaudio.h` SHA-256 | `6b376c7fbb1352ba1e0e432ab66069b335ea9405e45cb6c30b97ef0f3c9c3e0e` |
| `LICENSE` SHA-256 | `457f1b500e0adf6bc059edddfa78a2f62012e7c3bb43476c20e0bd23b25ba0eb` |

Do not edit these files. To upgrade, replace both files with the ones from a newer tag, update this table,
and rebuild Windows and Linux (check the Windows exe size budget in `docs/design/keyboard-sound.md`).

Only the parts KuroCat needs are compiled in; the configuration macros live in `shared/KeySoundEngine.hpp`
(playback device + WAV decoding; no encoder, engine, node graph, resource manager, MP3 or FLAC;
Windows uses WASAPI with WinMM fallback, Linux uses PulseAudio/PipeWire with ALSA fallback, loaded at
runtime with `dlopen`, so no new package dependencies).
