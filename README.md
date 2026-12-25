# Photon

A lightning-fast file browser for Ubuntu/Kubuntu.
Free, open, experimental. Not a Dolphin replacement yet. Keep Dolphin installed.

Benchmark: the speed of light. Opens instantly. Searches instantly. Previews instantly.
Built for old hardware, spinning disks, and SiriKali/gocryptfs vaults.

![Photon](screenshot-photos.png)

## Why it's fast

- Previews cached in each folder (`.photon.pack`). No redoing. No plaintext thumbnails leaking from vaults.
- Only visible items generate previews. Scrolling reprioritises.
- Virtualised grid. No per-item widgets.
- Filename index in memory. Search ranks exact matches first.
- One poster frame per video. No storyboard database.

## Features

- Tabs. Split view (drag tab down, or Ctrl+\). Places sidebar. F4 terminal.
- Imagus-style hover: full image/video at cursor, video actually plays, wheel scrubs. Preview never blocks the mouse.
- Q/W/E/I flip/rotate/invert preview. P properties overlay. Shift/Ctrl suppresses previews.
- Tight grid. Name overlaid on preview. Folder mini-grids. Text previews with syntax highlighting. Audio waveforms. PDF first pages.
- Filter always visible (Ctrl+I): fuzzy, any word order, `*.mp4`, `type:video`, `size:>100mb`, `tag:face`, colour picker, similarity, `sem:beach`.
- Per-folder type hiding + sort. Hidden items always announced. Never fake-empty.
- Multi-select. Drag = move, Ctrl = copy, Esc cancels. Conflicts decided before anything moves. Replace goes to Trash. Ctrl+Z undoes.
- Embeddings (optional download, Edit → Debug): DINOv2 similarity + MobileCLIP text search. Cached in-folder. Background indexing, toggleable, progress bottom-right. Pink dot = indexed.

## Build

```sh
sudo apt install qt6-base-dev libmpv-dev cmake ninja-build g++ ffmpeg poppler-utils tesseract-ocr
./build.sh
./build/photon
```

Optional Deckard ffmpeg (faster helpers): extract `deckard-ffmpeg/` beside the binary or into `~/.local/share/photon/`, or set `PHOTON_FFMPEG_DIR`. Falls back to system ffmpeg.

## Safety

- Browsing writes `.photon.pack` per folder (toggleable). Embedding packs too, if models downloaded.
- Move/copy never overwrites without your pre-scanned decision. Cross-drive copies verify before deleting source.
- File operations are young. Test on copies. Dolphin for irreplaceable stuff.
- `./build/photon --test-transfer` runs sandbox transfer tests.

## Limits

- No network protocols. No Baloo/tags/ratings.
- Terminal is basic. No full-screen TUIs.
- Huge cross-drive copies have no progress bar yet.
- `sem:` search is coarse. Similarity is good, not Yandex.
- MobileCLIP weights are Apple AMLR (personal/research only, never bundled). DINOv2 is Apache 2.0.

## Licence

MIT. See [LICENSE](LICENSE).
