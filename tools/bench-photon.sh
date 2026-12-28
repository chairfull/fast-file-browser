#!/usr/bin/env bash
# Photon perf battery: common features end-to-end + hot loops.
# Usage: tools/bench-photon.sh [--quick] [--regen] [--build] [--runs N]
#        [--data DIR]
# Generated testdata in ~/.cache/photon-bench (real disk, not tmpfs).
# Paste whole output back. Needs: python3, ffmpeg (photo/video gen).
set -u
cd "$(dirname "$0")/.."
RUNS=5; REGEN=0; BUILD=0
DATA="${PHOTON_BENCH_DATA:-$HOME/.cache/photon-bench/data}"
while [ $# -gt 0 ]; do
  case "$1" in
    --quick) RUNS=3 ;;
    --regen) REGEN=1 ;;
    --build) BUILD=1 ;;
    --runs) RUNS="$2"; shift ;;
    --data) DATA="$2"; shift ;;
    -h|--help) sed -n '2,7p' "$0"; exit 0 ;;
    *) echo "unknown: $1"; exit 1 ;;
  esac; shift
done
BIN=./build/photon
[ "$BUILD" = 1 ] && ./build.sh
[ -x "$BIN" ] || { echo "no $BIN -- run ./build.sh first (or --build)"; exit 1; }
command -v python3 >/dev/null || { echo "need python3"; exit 1; }
# Generation needs encoders: system ffmpeg (Deckard is decode-only by
# design). Photon itself still resolves Deckard for its own helpers.
FFMPEG="$(command -v ffmpeg || true)"
[ -z "$FFMPEG" ] && [ -x "$HOME/.local/share/photon/deckard-ffmpeg/ffmpeg" ] && \
  FFMPEG="$HOME/.local/share/photon/deckard-ffmpeg/ffmpeg"
[ -n "$FFMPEG" ] || { echo "need ffmpeg"; exit 1; }

if [ "$REGEN" = 1 ] || [ ! -f "$DATA/.ready" ]; then
  echo "generating testdata in $DATA (one-off)..."
  rm -rf "$DATA"; mkdir -p "$DATA/media" "$DATA/small" "$DATA/large" \
    "$DATA/subfolders" "$DATA/search"
  python3 - "$DATA" "$FFMPEG" <<'PY'
import os, random, shutil, subprocess, sys
data, ff = sys.argv[1], sys.argv[2]
random.seed(42)
# Photo-ish source: smooth gradient + noise (compresses like a photo,
# decodes like one). 1600x1200 PPM -> jpg/png/webp/alpha via ffmpeg.
w, h = 1600, 1200
ppm = os.path.join(data, "media/src.ppm")
with open(ppm, "wb") as f:
    f.write(b"P6\n%d %d\n255\n" % (w, h))
    for y in range(h):
        row = bytearray()
        for x in range(w):
            row += bytes(((x * 255 // w + random.randint(-18, 18)) & 255,
                          (y * 255 // h + random.randint(-18, 18)) & 255,
                          ((x + y) * 255 // (w + h) + random.randint(-18, 18)) & 255))
        f.write(row)
def run(*a): subprocess.run([ff, "-v", "quiet", "-y", *a], check=True)
m = os.path.join(data, "media")
run("-i", ppm, "-q:v", "3", m + "/photo.jpg")
run("-i", ppm, m + "/photo.png")
run("-i", ppm, "-c:v", "libwebp", "-quality", "80", m + "/photo.webp")
run("-i", ppm, "-vf", "format=rgba,colorchannelmixer=aa=0.6",
    m + "/alpha.png")
try:
    run("-f", "lavfi", "-i", "testsrc2=size=1280x720:rate=30:duration=6",
        "-c:v", "libx264", "-pix_fmt", "yuv420p", "-preset", "veryfast",
        m + "/clip.mp4")
except subprocess.CalledProcessError:  # no libx264: native mpeg4
    run("-f", "lavfi", "-i", "testsrc2=size=1280x720:rate=30:duration=6",
        "-c:v", "mpeg4", "-pix_fmt", "yuv420p", "-q:v", "4",
        m + "/clip.mp4")
os.remove(ppm)
# Small thumb-sized jpg reused as folder filler (names differ).
small = os.path.join(data, "small-src.jpg")
run("-i", m + "/photo.jpg", "-vf", "scale=640:480", "-q:v", "4", small)
words = ["apple", "fruit", "banana", "cat", "dog", "house", "tree", "car"]
for i in range(20):
    shutil.copy(small, f"{data}/small/{words[i % len(words)]}_{i:02d}.jpg")
for i in range(2000):
    shutil.copy(small, f"{data}/large/{words[i % len(words)]}_fruit_{i:04d}.jpg")
for d in range(60):
    os.makedirs(f"{data}/subfolders/sub{d:02d}")
    for i in range(30):
        shutil.copy(small, f"{data}/subfolders/sub{d:02d}/img_{i:02d}.jpg")
for d in range(200):
    os.makedirs(f"{data}/search/dir{d:03d}")
    for i in range(50):
        open(f"{data}/search/dir{d:03d}/{words[(d + i) % len(words)]}_fruit_{i:02d}.txt", "w").close()
os.remove(small)
open(os.path.join(data, ".ready"), "w").close()
PY
  [ -f "$DATA/.ready" ] || { echo "testdata generation failed"; exit 1; }
fi

export QT_QPA_PLATFORM=offscreen
export XDG_CONFIG_HOME="$(dirname "$DATA")/config"
mkdir -p "$XDG_CONFIG_HOME"
echo "===== paste from here ====="
echo "photon bench $(date '+%Y-%m-%d %H:%M') runs=$RUNS"
echo "cpu: $(grep -m1 'model name' /proc/cpuinfo | cut -d: -f2 | sed 's/^ //') x$(nproc)"
echo "ram: $(free -h | awk '/^Mem:/{print $2}')  disk: $(df -T "$DATA" | tail -1 | awk '{print $2, $7}')"
echo "git: $(git rev-parse --short HEAD 2>/dev/null || echo '?')  ffmpeg: $FFMPEG"
echo "--- cold start (process -> listing -> thumbs, $DATA/small) ---"
python3 - "$BIN" "$DATA/small" "$RUNS" <<'PY'
import statistics, subprocess, sys, time
bin_, dir_, runs = sys.argv[1], sys.argv[2], int(sys.argv[3])
wall, listing, thumbs = [], [], []
for _ in range(runs):
    t = time.time()
    out = subprocess.run([bin_, "--bench-start", dir_],
                         capture_output=True, text=True, timeout=120).stdout
    wall.append((time.time() - t) * 1000)
    for tok in out.split():
        pass
    parts = out.replace("ms", "").split()
    # [bench-start] listing N thumbs M entries=.. loaded=..
    if len(parts) >= 5:
        listing.append(float(parts[2])); thumbs.append(float(parts[4]))
def med(v): return statistics.median(v) if v else -1
print(f"{'cold start wall':<34} {med(wall):9.2f} ms  ({min(wall):.2f}..{max(wall):.2f} n={len(wall)})")
print(f"{'cold start listing (internal)':<34} {med(listing):9.2f} ms")
print(f"{'cold start thumbs (internal)':<34} {med(thumbs):9.2f} ms")
PY
"$BIN" --bench-all "$DATA" "$RUNS"
echo "===== paste to here ====="
