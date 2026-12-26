# Photon

Lightning-fast file browser for Kubuntu. Experimental. Keep Dolphin.

![grid](docs/grid.png)

Hover = full preview. Video plays. Alt+wheel scrubs.

![hover](docs/hover.png)

Space = focus. Zoom, pan, flip, rotate.

![focus](docs/focus.png)

Tabs. Split. Places. F4 terminal. Session restored.

![split](docs/split.png)

## Fast because

- Previews cached per folder: `.photon.pack`. Travels with the folder. Encrypted inside vaults.
- Visible items only. Scroll reprioritises.
- One poster per video. No storyboard database.
- Optional [Deckard ffmpeg](https://github.com/timsoret/deckard-ffmpeg) bundle: ~2× faster helpers + playback on old CPUs.

## Also

- Filter per pane: fuzzy, `*.mp4`, `type:video`, `size:>100mb`, colour, similarity, meaning + OCR.
- Folder hover previews contents. ←/→ cycles inside.
- Text, PDF, audio waveform, archive previews.
- Drag = move. Ctrl = copy. Esc cancels. Conflicts decided first. Ctrl+Z undoes.
- Transfer progress in KDE notifications.
- Pinboards. Duplicates finder. Face search for specific people.
- Optional models (Edit → Debug): DINOv2 + MobileCLIP. Indexing opt-in per folder, recursive, cool by default.

## Build

```sh
sudo apt install qt6-base-dev libmpv-dev cmake ninja-build g++ ffmpeg poppler-utils tesseract-ocr
./build.sh && ./build/photon
```

Deckard bundle (optional): extract `deckard-ffmpeg/` from the `deckard-binary` branch into `~/.local/share/photon/`. 🚀 = active. Falls back to system.

## Safety

Browsing writes `.photon.pack` (toggleable). Moves never overwrite undecided. Cross-drive copies verify before deleting. Young code: test on copies.

MIT. MobileCLIP weights: Apple AMLR, personal/research only, never bundled. DINOv2: Apache 2.0.
