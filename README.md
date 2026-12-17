# Photon — speed-of-light file browser (prototype v1)

A Dolphin-inspired replacement built for an old PC (FX-6300 / R9 270X / spinning HDD)
and for browsing inside SiriKali/gocryptfs mounts.

## Build & run (Kubuntu/Ubuntu)

```sh
sudo apt install qt6-base-dev libmpv-dev cmake ninja-build g++ ffmpeg
./build.sh
./build/photon ~/some/folder
```

## What's in v1

- **Tabs** (Ctrl+T/W), breadcrumbs, path bar (Ctrl+L), back/forward/up, history.
- **Grid/list views**, virtualized painting (only visible cells drawn), type-ahead jump.
- **Sidecar preview pack**: thumbnails/posters are stored in `.previews.pack`
  *inside each folder* — one append-only file, relative-path keys. Inside a
  gocryptfs vault previews stay encrypted, travel with the vault, and survive
  SiriKali mount-point changes. Nothing is written to `~/.cache/thumbnails`.
  Toggle in View menu. Only visible items generate previews (2 workers max,
  stale work dropped on navigation) — heat budget.
- **One poster frame per video.** No storyboard/sampling database.
- **Imagus hover**: dwell on an image/video → full preview anchored to cursor,
  scaled to fit screen. Video literally plays (libmpv, hardware decode when
  available, **no audio track by default** for exact seeks). Wheel = scrub
  (Shift = 30s steps), drag progress bar, Space pause, M unmute,
  ←/→ step to prev/next media, Esc closes.
- **Instant ranked search** (Ctrl+F): filename index built once per folder in
  the background, then ranked per keystroke — exact > prefix > word > substring
  > fuzzy, like web search. Status bar shows ranking time.
- **F4 terminal panel** (real PTY, follows folder; minimal VT handling in v1).
- File ops: open, rename (F2), trash (Del), permanent delete (Shift+Del),
  copy/cut/paste, drag & drop, new folder, properties. Folder watching is
  signal-based (inotify), no polling.
- Status bar perf readout: items, cached previews, folder paint ms.

## Benchmarks (headless)

```sh
./build/photon --bench-search <dir> apple   # index build + ranked query time
./build/photon --bench-folder <dir>         # listing + sidecar scan time
./build/photon <dir> --screenshot out.png
```

## Known v1 limits

- Search results don't generate thumbnails (no cross-directory sidecar writes yet).
- Terminal panel strips ANSI; full-screen TUI apps (vim/top) won't render properly.
- No split view, no network protocols, no Baloo/tags — Dolphin stays as fallback.
- HEVC/VP9/AV1 decode is software on R9 270X (no hardware path); H.264 is VAAPI.
