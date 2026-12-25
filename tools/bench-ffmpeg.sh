#!/usr/bin/env bash
# Photon ffmpeg bench: system vs deckard-ffmpeg, everything Photon touches.
# Usage:
#   tools/bench-ffmpeg.sh [--build-deckard] [folder-with-videos]
#   DECKARD_FFMPEG=/path/to/ffmpeg tools/bench-ffmpeg.sh [folder]
# No folder: generated clips. Folder: 6 largest videos (read-only) + generated
# gif/stills/audio. Paste whole output back. Needs: ffmpeg, ffprobe, python3.
# --build-deckard: shallow-clone + LGPL minimal build, cached/resumed in
#   ~/.cache/photon-deckard (override: PHOTON_DECKARD_CACHE). Needs git, gcc,
#   make, nasm/yasm (sudo apt install nasm), zlib1g-dev.
# REPS=5 for tighter numbers (default 3, median, 1 warmup).
set -u

BUILD_DECKARD=0
FOLDER=""
for a in "$@"; do
  case "$a" in
    --build-deckard) BUILD_DECKARD=1 ;;
    -h|--help) sed -n '2,12p' "$0"; exit 0 ;;
    *) FOLDER="$a" ;;
  esac
done

CACHE="${PHOTON_DECKARD_CACHE:-$HOME/.cache/photon-deckard}"
if [ "$BUILD_DECKARD" = 1 ]; then
  SRC="$CACHE/src"; PREFIX="$CACHE/install"
  if [ -x "$PREFIX/bin/ffmpeg" ]; then
    echo "deckard: cached build at $PREFIX/bin/ffmpeg"
  else
    command -v git >/dev/null || { echo "need git"; exit 1; }
    command -v gcc >/dev/null || { echo "need gcc (sudo apt install build-essential nasm zlib1g-dev)"; exit 1; }
    command -v make >/dev/null || { echo "need make"; exit 1; }
    if ! command -v nasm >/dev/null && ! command -v yasm >/dev/null; then
      echo "need nasm for x86 asm (sudo apt install nasm)"; exit 1
    fi
    mkdir -p "$CACHE"
    if [ ! -d "$SRC/.git" ]; then
      echo "deckard: cloning (shallow) ..."
      git clone --depth 1 https://github.com/timsoret/deckard-ffmpeg "$SRC" || exit 1
    else
      echo "deckard: resuming build in $SRC"
    fi
    EXTRA=""
    # Optional libs only if dev packages present; bench rows skip if absent.
    pkg-config --exists libwebp 2>/dev/null && EXTRA="$EXTRA --enable-libwebp --enable-encoder=libwebp"
    pkg-config --exists dav1d 2>/dev/null && EXTRA="$EXTRA --enable-libdav1d"
    CCOPT=""
    command -v ccache >/dev/null && CCOPT="--cc=ccache gcc"
    # LGPL minimal: all decoders/demuxers/filters (the point), almost no
    # encoders/muxers (system ffmpeg generates test media), no network/hwaccel.
    ( cd "$SRC" && ./configure --prefix="$PREFIX" \
        --disable-gpl --disable-nonfree --disable-doc --disable-ffplay \
        --disable-avdevice --disable-network \
        --disable-hwaccels \
        --disable-encoders --enable-encoder=png,mjpeg,wrapped_avframe,pcm_s16le \
        --disable-muxers --enable-muxer=null,image2,image2pipe,wav \
        --disable-protocols --enable-protocol=file,pipe,fd \
        $EXTRA $CCOPT ) >"$CACHE/configure.log" 2>&1 || {
        echo "deckard configure failed, tail of $CACHE/configure.log:"; tail -20 "$CACHE/configure.log"; exit 1; }
    echo "deckard: building with $(nproc) jobs (first time is slow, resumes) ..."
    make -C "$SRC" -j"$(nproc)" >"$CACHE/make.log" 2>&1 || {
        echo "deckard build failed, tail of $CACHE/make.log:"; tail -20 "$CACHE/make.log"; exit 1; }
    make -C "$SRC" install >"$CACHE/install.log" 2>&1 || {
        echo "deckard install failed, tail of $CACHE/install.log:"; tail -20 "$CACHE/install.log"; exit 1; }
    echo "deckard: built $PREFIX/bin/ffmpeg"
  fi
  DECKARD_FFMPEG="$PREFIX/bin/ffmpeg"
  export DECKARD_FFMPEG
fi

exec python3 -u - "$FOLDER" <<'PYEOF'
import os, subprocess, sys, tempfile, time, statistics, glob, shutil

REPS = int(os.environ.get("REPS", "3"))
SYS_FF = os.environ.get("FFMPEG", "ffmpeg")
SYS_FP = os.environ.get("FFPROBE", "ffprobe")
DECK_FF = os.environ.get("DECKARD_FFMPEG", "")
DECK_FP = os.environ.get("DECKARD_FFPROBE", "")
if DECK_FF and not DECK_FP:
    sib = os.path.join(os.path.dirname(os.path.abspath(DECK_FF)), "ffprobe")
    DECK_FP = sib if os.path.exists(sib) else ""

# name -> (ffmpeg, ffprobe or "")
BINS = [("system", SYS_FF, SYS_FP)]
if DECK_FF:
    BINS.append(("deckard", DECK_FF, DECK_FP))

def run(cmd):
    t0 = time.perf_counter()
    try:
        p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                           timeout=120)
        return (time.perf_counter() - t0) * 1000, p.stdout, p.returncode
    except (OSError, subprocess.TimeoutExpired):
        return 0.0, b"", -1

def bench(cmd):
    _, out, rc = run(cmd)  # warm cache, untimed
    if rc != 0:
        return None, out
    ts = []
    for _ in range(REPS):
        ms, out, rc = run(cmd)
        if rc != 0:
            return None, out
        ts.append(ms)
    return statistics.median(ts), out

def cpuinfo():
    model, flags = "?", ""
    try:
        for line in open("/proc/cpuinfo"):
            if line.startswith("model name") and model == "?":
                model = line.split(":", 1)[1].strip()
            if line.startswith("flags") and not flags:
                flags = line.split(":", 1)[1]
    except OSError:
        pass
    isa = [f for f in ("sse4_2", "avx", "avx2", "avx512f", "fma", "bmi2")
           if f" {f} " in f" {flags} "]
    return model, " ".join(isa) or "none-of(avx/avx2/avx512f/fma/bmi2)"

def version(path):
    if not path:
        return "(no ffprobe)"
    _, out, rc = run([path, "-version"])
    lines = out.decode(errors="replace").splitlines()
    return lines[0] if lines else "?"

# ---------- generate test media with system ffmpeg ----------
tmp = tempfile.mkdtemp(prefix="photon-bench-")
print(f"generating test media in {tmp} ...", flush=True)
gen = {}
def make(name, args):
    out = os.path.join(tmp, name)
    p = subprocess.run([SYS_FF, "-v", "error", "-y"] + args + [out],
                       stderr=subprocess.DEVNULL)
    if p.returncode == 0 and os.path.exists(out) and os.path.getsize(out) > 0:
        gen[name] = out
    else:
        print(f"  skip {name} (encoder unavailable?)")
    return gen.get(name)

V = ["-f", "lavfi", "-i", "testsrc2=1280x720:rate=30:duration=20"]
A = ["-f", "lavfi", "-i", "sine=frequency=440:duration=20"]
make("h264.mp4", V + A + ["-c:v", "libx264", "-preset", "veryfast", "-g", "250",
                          "-pix_fmt", "yuv420p", "-c:a", "aac", "-shortest"])
if "h264.mp4" in gen:  # remux: same stream, mkv container/seek behaviour
    make("h264.mkv", ["-i", gen["h264.mp4"], "-c", "copy"])
make("hevc.mkv", ["-f", "lavfi", "-i", "testsrc2=960x540:rate=30:duration=12"] + A +
     ["-c:v", "libx265", "-preset", "ultrafast", "-x265-params", "log-level=none",
      "-g", "250", "-pix_fmt", "yuv420p10le", "-c:a", "aac", "-shortest"])
make("vp9.webm", ["-f", "lavfi", "-i", "testsrc2=640x360:rate=30:duration=12"] + A +
     ["-c:v", "libvpx-vp9", "-b:v", "800k", "-deadline", "realtime",
      "-cpu-used", "6", "-g", "250", "-c:a", "libopus", "-shortest"])
make("av1.mkv", ["-f", "lavfi", "-i", "testsrc2=640x360:rate=30:duration=8"] + A +
     ["-c:v", "libsvtav1", "-preset", "12", "-g", "250", "-c:a", "aac", "-shortest"])
if "av1.mkv" not in gen:
    make("av1.mkv", ["-f", "lavfi", "-i", "testsrc2=640x360:rate=30:duration=8"] + A +
         ["-c:v", "libaom-av1", "-cpu-used", "8", "-usage", "realtime",
          "-g", "250", "-c:a", "aac", "-shortest"])
make("anim.gif", ["-f", "lavfi", "-i", "testsrc2=640x360:rate=15:duration=6",
                  "-vf", "split[s0][s1];[s0]palettegen[p];[s1][p]paletteuse",
                  "-loop", "0"])
STILL = ["-f", "lavfi", "-i", "testsrc2=1920x1080:rate=1:duration=1",
         "-vf", "noise=alls=18:allf=t", "-frames:v", "1"]
make("still.png", STILL)
make("still.jpg", STILL + ["-q:v", "3"])
make("still.webp", STILL + ["-c:v", "libwebp", "-quality", "80"])
make("still-lossless.webp", STILL + ["-c:v", "libwebp", "-lossless", "1"])
AUD = ["-f", "lavfi", "-i", "sine=frequency=440:duration=30",
       "-f", "lavfi", "-i", "anoisesrc=duration=30:amplitude=0.3",
       "-filter_complex", "[0][1]amix=inputs=2"]
make("audio.flac", AUD + ["-c:a", "flac"])
make("audio.m4a", AUD + ["-c:a", "aac", "-b:a", "192k"])

folder_files = []
folder = sys.argv[1] if len(sys.argv) > 1 else ""
if folder:
    exts = ("*.mp4", "*.mkv", "*.webm", "*.mov", "*.avi", "*.m4v", "*.ts",
            "*.gif", "*.webp", "*.png", "*.jpg", "*.jpeg")
    cand = [f for e in exts for f in glob.glob(os.path.join(folder, e))]
    cand += [f for e in exts for f in glob.glob(os.path.join(folder, e.upper()))]
    folder_files = sorted(set(cand), key=lambda f: -os.path.getsize(f))[:6]
    if not folder_files:
        sys.exit(f"no media in {folder}")

model, isa = cpuinfo()
print("\n=== photon ffmpeg bench: system vs deckard ===")
print("cpu:", model, "| cores:", os.cpu_count(), "| isa:", isa)
for name, ff, fp in BINS:
    print(f"{name} ffmpeg: {version(ff)}")
    print(f"{name} ffprobe: {version(fp)}")
if not DECK_FF:
    print("deckard: NOT TESTED (rerun with --build-deckard or DECKARD_FFMPEG=/path)")
print("reps:", REPS, "(median, 1 warmup)  deckard% = deckard vs system, negative=faster")

SCALE168 = r"scale=w=min(168\,iw):h=min(168\,ih):force_original_aspect_ratio=decrease"
results = []  # (group, label, {bin: ms})

def add(group, label, cmd_for):
    """cmd_for(ff, fp) -> argv or None to skip that binary."""
    row = {}
    for name, ff, fp in BINS:
        cmd = cmd_for(ff, fp)
        if cmd is None:
            continue
        ms, _ = bench(cmd)
        if ms is not None:
            row[name] = ms
    results.append((group, label, row))

def duration(f):
    _, out, rc = run([SYS_FP, "-v", "quiet", "-show_entries", "format=duration",
                      "-of", "csv=p=0", f])
    try:
        return float(out.strip())
    except ValueError:
        return 0.0

def video_rows(group, f):
    dur = duration(f)
    at = min(dur * 0.10, 60.0) if dur > 20 else (dur * 0.25 if dur > 2 else 0.5)
    late = max(dur * 0.9, 0.5)
    exact = max(dur * 0.75, 0.5)
    print(f"\n-- {group}  {os.path.getsize(f)/1e6:.1f} MB  dur={dur:.1f}s")
    add(group, "probe/cold-open (ffprobe)",
        lambda ff, fp: [fp, "-v", "quiet", "-show_entries",
                        "format=duration:stream=codec_name,width,height",
                        "-of", "csv=p=0", f] if fp else None)
    add(group, "cold-open first frame",
        lambda ff, fp: [ff, "-v", "quiet", "-threads", "1", "-i", f,
                        "-frames:v", "1", "-an", "-f", "null", "-"])
    add(group, f"poster keyframe-only @{at:.0f}s (photon)",
        lambda ff, fp: [ff, "-v", "quiet", "-threads", "1", "-skip_frame", "nokey",
                        "-ss", f"{at:.2f}", "-i", f, "-an", "-sn", "-dn",
                        "-frames:v", "1", "-vf", SCALE168,
                        "-f", "image2pipe", "-vcodec", "mjpeg", "-"])
    add(group, f"poster accurate @{at:.0f}s",
        lambda ff, fp: [ff, "-v", "quiet", "-threads", "1", "-i", f,
                        "-ss", f"{at:.2f}", "-an", "-frames:v", "1",
                        "-vf", SCALE168, "-f", "image2pipe", "-vcodec", "mjpeg", "-"])
    add(group, f"seek late @{late:.0f}s first frame",
        lambda ff, fp: [ff, "-v", "quiet", "-threads", "1", "-ss", f"{late:.2f}",
                        "-i", f, "-an", "-frames:v", "1", "-f", "null", "-"])
    add(group, f"exact seek @{exact:.0f}s +30f scale640",
        lambda ff, fp: [ff, "-v", "quiet", "-threads", "1", "-i", f,
                        "-ss", f"{exact:.2f}", "-an", "-frames:v", "30",
                        "-vf", "scale=640:-2", "-f", "null", "-"])
    for flags in ("bicubic", "bilinear", "lanczos"):
        add(group, f"decode60+scale640 {flags}",
            lambda ff, fp, flags=flags: [ff, "-v", "quiet", "-threads", "1",
                                         "-i", f, "-an", "-frames:v", "60",
                                         "-vf", f"scale=640:-2:flags={flags}",
                                         "-f", "null", "-"])
    add(group, "decode60+scale640 bilinear threads-auto",
        lambda ff, fp: [ff, "-v", "quiet", "-i", f, "-an", "-frames:v", "60",
                        "-vf", "scale=640:-2:flags=bilinear", "-f", "null", "-"])

for name in ("h264.mp4", "h264.mkv", "hevc.mkv", "vp9.webm", "av1.mkv"):
    if name in gen:
        video_rows(name, gen[name])

if "anim.gif" in gen:
    f = gen["anim.gif"]
    print(f"\n-- anim.gif  {os.path.getsize(f)/1e6:.1f} MB")
    add("anim.gif", "gif decode all frames",
        lambda ff, fp: [ff, "-v", "quiet", "-threads", "1", "-i", f,
                        "-f", "null", "-"])
    add("anim.gif", "gif decode+scale168 first frame",
        lambda ff, fp: [ff, "-v", "quiet", "-threads", "1", "-i", f,
                        "-frames:v", "1", "-vf", SCALE168,
                        "-f", "image2pipe", "-vcodec", "mjpeg", "-"])
    add("anim.gif", "gif decode60+scale320 bilinear",
        lambda ff, fp: [ff, "-v", "quiet", "-threads", "1", "-i", f,
                        "-frames:v", "60", "-vf", "scale=320:-2:flags=bilinear",
                        "-f", "null", "-"])

for name in ("still.png", "still.jpg", "still.webp", "still-lossless.webp"):
    if name not in gen:
        continue
    f = gen[name]
    print(f"\n-- {name} 1920x1080  {os.path.getsize(f)/1e6:.2f} MB")
    add(name, "decode full",
        lambda ff, fp, f=f: [ff, "-v", "quiet", "-threads", "1", "-i", f,
                             "-f", "null", "-"])
    add(name, "decode+scale168 thumb ->jpeg",
        lambda ff, fp, f=f: [ff, "-v", "quiet", "-threads", "1", "-i", f,
                             "-vf", SCALE168, "-f", "image2pipe",
                             "-vcodec", "mjpeg", "-"])
    add(name, "decode+scale168 thumb ->webp q75",
        lambda ff, fp, f=f: [ff, "-v", "quiet", "-threads", "1", "-i", f,
                             "-vf", SCALE168, "-f", "image2pipe",
                             "-vcodec", "libwebp", "-quality", "75", "-"])
    add(name, "decode+scale168 thumb ->png",
        lambda ff, fp, f=f: [ff, "-v", "quiet", "-threads", "1", "-i", f,
                             "-vf", SCALE168, "-f", "image2pipe",
                             "-vcodec", "png", "-"])
    add(name, "decode+scale 4K lanczos (swscale)",
        lambda ff, fp, f=f: [ff, "-v", "quiet", "-threads", "1", "-i", f,
                             "-vf", "scale=3840:2160:flags=lanczos",
                             "-f", "null", "-"])
    add(name, "decode+scale 4K bilinear (swscale)",
        lambda ff, fp, f=f: [ff, "-v", "quiet", "-threads", "1", "-i", f,
                             "-vf", "scale=3840:2160:flags=bilinear",
                             "-f", "null", "-"])

for name in ("audio.flac", "audio.m4a"):
    if name not in gen:
        continue
    f = gen[name]
    print(f"\n-- {name} 30s  {os.path.getsize(f)/1e6:.2f} MB")
    add(name, "audio decode full",
        lambda ff, fp, f=f: [ff, "-v", "quiet", "-threads", "1", "-i", f,
                             "-f", "null", "-"])
    add(name, "waveform showwavespic (photon)",
        lambda ff, fp, f=f: [ff, "-v", "quiet", "-threads", "1", "-i", f,
                             "-filter_complex",
                             "[0:a]showwavespic=s=640x180:colors=0x88aaff",
                             "-frames:v", "1", "-f", "image2pipe",
                             "-vcodec", "png", "-"])

for f in folder_files:
    video_rows("folder:" + os.path.basename(f), f)

# ---------- report ----------
print("\n=== results (ms median) ===")
cur = None
wins = []
for group, label, row in results:
    if group != cur:
        cur = group
        print(f"\n[{group}]")
    sys_ms = row.get("system")
    deck_ms = row.get("deckard")
    cells = []
    for name, _, _ in BINS:
        cells.append(f"{name} {row[name]:8.1f}" if name in row else f"{name}      n/a")
    pct = ""
    if sys_ms and deck_ms:
        p = (deck_ms / sys_ms - 1) * 100
        pct = f"  deckard {p:+.1f}%"
        wins.append(p)
    print(f"  {label:44s} {'  '.join(cells)}{pct}")
if wins:
    print(f"\ndeckard vs system: median {statistics.median(wins):+.1f}%  "
          f"mean {statistics.mean(wins):+.1f}%  "
          f"faster {sum(1 for w in wins if w < -2)}/{len(wins)}  "
          f"slower {sum(1 for w in wins if w > 2)}/{len(wins)}  "
          f"(within noise {sum(1 for w in wins if -2 <= w <= 2)})")
print("=== end (paste all of the above) ===")
shutil.rmtree(tmp, ignore_errors=True)
PYEOF
