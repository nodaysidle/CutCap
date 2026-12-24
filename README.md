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

![CutCap editing a photo sequence with transitions and captions under Omarchy’s Tokyo Night theme](docs/cutcap.png)

## Try it

1. Press `Ctrl+O` and choose videos, photos and music together. CutCap appends pictures to V1 and sound files to A1. Drag from Media to V2 to add an overlay.
2. Drag clip edges to trim, press `S` to split, or change **Photo duration** in the inspector. Use `Shift+Z` to fit the edit to the window.
3. Click **+** where two shots meet. Choose a transition, set its length in the inspector and scrub through the cut.
4. Select a song for **Fade in**, **Fade out** and **Trim audio to picture**. Add captions or a voiceover, then press `Ctrl+E` to export.

## Install

Download the [latest Arch package](https://github.com/nodaysidle/CutCap/releases/latest) for x86-64 or build from source.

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

Qt Multimedia and GPU shaders power the viewer. FFmpeg renders the final video locally. CutCap follows your Omarchy theme and Hyprland rounding without a restart.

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
- One main picture track, one overlay track, a title and caption track and one audio track. Overlapping audio clips mix together.
- Audio cleanup runs on export. Automatic captions require a local transcription engine, and synthesized speech requires Piper or eSpeak. Manual captions and microphone recording work without those tools.
- Project files reference the original media by absolute path. Keep the files in place when reopening a project.

## Documentation

- [Release notes for 0.2.0](docs/v0.2.0.md)
- [DESIGN.md](DESIGN.md) — the design system: tokens, type scale, spacing, accent budget, enforced by tests
- [HANDOFF.md](HANDOFF.md) — audit history, what was fixed, open work
- [plans/](plans/) — the 15 implementation plans from the last audit round

## Screenshot credits

NASA photographs via Wikimedia Commons include [The Blue Marble](https://commons.wikimedia.org/wiki/File:The_Earth_seen_from_Apollo_17.jpg), [Earthrise](https://commons.wikimedia.org/wiki/File:NASA-Apollo8-Dec24-Earthrise.jpg) and [Apollo 11 at Tranquility Base](https://commons.wikimedia.org/wiki/File:Aldrin_Apollo_11_original.jpg).

## License

[MIT](LICENSE)
