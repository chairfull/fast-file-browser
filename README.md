# Photon — a lightning-fast file browser for Ubuntu/Kubuntu

**Photon is a free and open-source test project** (MIT licensed) aiming at one
thing: a file browser for Ubuntu/Kubuntu that feels instant — benchmarked
against the speed of light, not against other file browsers. Opens instantly,
searches instantly, shows previews instantly, and stays cool on old hardware
(spinning HDDs, decade-old CPUs/GPUs) and inside encrypted SiriKali/gocryptfs
mounts where Dolphin regenerates previews and overheats the machine.

It is an experiment, not a Dolphin replacement (yet). Expect rough edges,
keep Dolphin installed, and test on copies of anything precious — see
"Safety" below.

![Photon browsing a photos folder](screenshot-photos.png)


## Build & run (Kubuntu/Ubuntu)

```sh
sudo apt install qt6-base-dev libmpv-dev cmake ninja-build g++ ffmpeg poppler-utils
./build.sh
./build/photon            # opens at Home with the Places sidebar
./build/photon ~/some/folder   # or start in a specific folder
```

## What's in v1

- **Places sidebar** (F9 to toggle), Dolphin-style: Home/Desktop/Documents/
  Downloads/Pictures/Music/Videos/Trash/Root, your KDE bookmarks read from
  `user-places.xbel`, mounted drives with free space, and SiriKali/FUSE
  encrypted mounts as their own section. Ctrl+click opens in a new tab.
  No folder argument needed — it opens at Home.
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
  scaled to fit screen. The preview never takes mouse input — sweep across
  items and previews swap instantly; it vanishes when the mouse leaves.
  Video literally plays (libmpv, hardware decode when available, **no audio
  track by default** for exact seeks). Wheel = scrub relative to duration
  (~1% per notch, Shift ~6%), Space pause, M unmute, ←/→ step to prev/next
  media, Esc closes.
- **Fuzzy filter** (Ctrl+I, like Dolphin but smarter): filters the current
  folder as you type. Words match in any order — `fruit apple` finds
  `apple fruit.jpg` and `fruit_2323_apple.mp4` — with fuzzy subsequence
  fallback (`aple frut` still finds them), globs (`*.mp4`), and operators
  `type:video|image|audio|text|dir|file`, `ext:mkv`, `size:>100mb`. Best
  matches first. Esc clears. Also works over search results. Filter, search
  and the 🎨 colour button live in an always-visible bottom line.
- **Sound toggle** in the menu bar (🔇 Muted / 🔊 Sound, remembered): ON loads
  and plays preview audio — hover music/SFX to audition (waveform thumbnails,
  wheel scrub, Space pause); OFF never loads the audio track, snappier previews.
- **Sorting**: right-click a tab for sort by name/modified/size/type +
  folders-first toggle (per tab).
- **Cheap content tags** in the filter: `tag:face` (skin tones), `tag:plants`,
  `tag:sky`, `tag:busy`/`tag:buildings` (edge density), `tag:bright`,
  `tag:dark`, `tag:calm`. No model — colour/texture heuristics over the
  thumbnail, ranked by strength. Combines with text/colour/search.
- **Folder + text previews**: folders show a 2×2 mini-grid montage of their
  first image/video contents clipped into a folder silhouette (hover: 3×3),
  and show their recursive file count instead of "folder". Text files show a
  monospace rendering of their first lines (hover: full-page readable
  preview). View toggles (remembered): show/hide size + folder count, and
  hide file extensions — both give the filename more room.
- **Colour filter/search** (🎨 button): palette picker + hue strip + "at
  least N%" amount slider. Works over the current folder, the Ctrl+I filter,
  and Ctrl+F search results (colours read from sidecar thumbnails, so search
  results need previews generated once). Best colour matches first.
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
./build/photon --bench-filter <dir> "fruit apple"
./build/photon --bench-color <dir> red
./build/photon <dir> --screenshot out.png
```

## Known v1 limits

- Search results read thumbnails from each result folder's sidecar pack but
  don't generate new ones (no cross-directory sidecar writes yet).
- Terminal panel strips ANSI; full-screen TUI apps (vim/top) won't render properly.
- No split view, no network protocols, no Baloo/tags — Dolphin stays as fallback.
- HEVC/VP9/AV1 decode is software on R9 270X (no hardware path); H.264 is VAAPI.

## Safety

Photon is a prototype. What it writes, and what to trust:

- **Browsing** writes one thing: `.previews.pack`, a hidden thumbnail cache
  inside each folder you view (toggle off in the View menu if you don't want
  writes). Inside a gocryptfs vault it stays encrypted with your files.
  Search indexing is in-memory only.
- **File operations** (rename, trash, copy/cut/paste, drag & drop, delete)
  are implemented but young. Paste never overwrites existing files, delete
  asks first, trash uses the system trash. Still: test on copies first, and
  keep using Dolphin for anything irreplaceable until Photon earns trust.
- Hover previews decode media with libmpv/ffmpeg, same as any media player.

## License

MIT — free to use, copy, modify, and share. See [LICENSE](LICENSE).
