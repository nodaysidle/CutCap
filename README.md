<div align="center">
  <img src="pkgbuild/cutcap.svg" width="128" alt="CutCap icon">
  <h1>CutCap</h1>
  <p><strong>A local-first video editor for Arch Linux, Omarchy, and Hyprland.</strong></p>
  <p>Cut clips on a multi-track timeline, grade the look, add captions and voiceover, export. Everything runs on your machine — no cloud, no account, no telemetry.</p>

  <p>
    <img src="https://img.shields.io/badge/Qt-6-41CD52?style=flat-square&logo=qt&logoColor=white" alt="Qt 6">
    <img src="https://img.shields.io/badge/C%2B%2B-QML-00599C?style=flat-square&logo=cplusplus&logoColor=white" alt="C++17 + QML">
    <img src="https://img.shields.io/badge/ffmpeg-local-007ACC?style=flat-square&logo=ffmpeg&logoColor=white" alt="ffmpeg, local">
    <img src="https://img.shields.io/badge/Arch%20%2F%20Omarchy-Wayland-1793D1?style=flat-square&logo=archlinux&logoColor=white" alt="Arch / Omarchy / Wayland">
    <img src="https://img.shields.io/badge/telemetry-none-4c8c6b?style=flat-square" alt="No telemetry">
    <img src="https://img.shields.io/badge/license-MIT-blue?style=flat-square" alt="MIT">
  </p>
</div>

## Try it

- Import a clip (or drop files in) and drag it onto the V1 timeline lane.
- Trim it, split it at the playhead with `S`, grade it in the inspector.
- Auto-generate captions with local whisper, or add a voiceover with local TTS — then export with `Ctrl+E`.

## Install

Arch Linux / Omarchy. Requires Qt 6.12+, qmake6, ffmpeg, and a C++17 compiler.

```bash
git clone https://github.com/nodaysidle/CutCap.git
cd CutCap
./bin/build    # qmake6 + make into ./build
./bin/test     # QtTest suite, offscreen (QT_QPA_PLATFORM=offscreen)
./bin/install  # build + makepkg -fsi (Arch package, shows in the Omarchy menu)
```

No keys, no accounts, nothing to configure. Launch it from the Omarchy launcher or run `cutcap`.

Verify it works:

```bash
cutcap capabilities [--json]   # lists local tools: ffmpeg, whisper, tts, rembg
```

## How it works

```text
Import media (or drop files / a .cutcap project)
  -> probe + thumbnails + filmstrip + waveform (async, GUI never blocks)
  -> drag clips onto V1 / V2 / A1 lanes, trim, split, group-move
  -> grade each clip: brightness, contrast, saturation, blur, vignette, chroma key (GPU shader)
  -> add transitions at clip junctions (xfade)
  -> auto-captions (local whisper) or TTS voiceover (local piper / espeak)
  -> export with presets and codecs (h264 / h265 / av1)
```

Preview and export use the same filtergraph, so what you see is what you get. The app follows your live Omarchy theme and Hyprland rounding with no restart.

## Privacy

| | |
| --- | --- |
| Storage | Local `.cutcap` project files; media stays where it is |
| Account | None |
| Telemetry | None |
| Network | None — ffmpeg, whisper and TTS all run locally |
| Keys | None needed |

## Known limits

- Arch Linux / Omarchy only; other distributions are untested.
- No releases published yet — install from source with `./bin/build` and `./bin/install`.
- Captions and voiceover need local whisper / piper / espeak tools installed; check with `cutcap capabilities`.
- No demo GIF or screenshot in the repo yet — one is on the way.

## Documentation

- [DESIGN.md](DESIGN.md) — the design system: tokens, type scale, spacing, accent budget, enforced by tests
- [HANDOFF.md](HANDOFF.md) — audit history, what was fixed, open work
- [plans/](plans/) — the 15 implementation plans from the last audit round

## License

[MIT](LICENSE)
