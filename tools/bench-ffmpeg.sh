#!/usr/bin/env bash
# Photon ffmpeg benchmark: probe / poster / seek / swscale flag variants.
# Usage: tools/bench-ffmpeg.sh [folder-with-videos]
#   No folder: generates test clips (h264 mp4+mkv, hevc mkv, vp9 webm).
#   Folder:    uses up to 6 largest video files in it (read-only).
# Paste the whole output back. Needs: ffmpeg, ffprobe, python3.
set -u
exec python3 -u - "$@" <<'PYEOF'
import os, subprocess, sys, tempfile, time, statistics, glob

FF = os.environ.get("FFMPEG", "ffmpeg")
FP = os.environ.get("FFPROBE", "ffprobe")
REPS = int(os.environ.get("REPS", "3"))

def run(cmd):
    t0 = time.perf_counter()
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    return (time.perf_counter() - t0) * 1000, p.stdout

def bench(cmd, reps=REPS):
    run(cmd)  # warm cache, untimed
    ts, out = [], b""
    for _ in range(reps):
        ms, out = run(cmd)
        ts.append(ms)
    return statistics.median(ts), out

def cpu():
    try:
        for line in open("/proc/cpuinfo"):
            if line.startswith("model name"):
                return line.split(":", 1)[1].strip()
    except OSError:
        pass
    return "?"

files, tmp = [], None
if len(sys.argv) > 1:
    d = sys.argv[1]
    exts = ("*.mp4", "*.mkv", "*.webm", "*.mov", "*.avi", "*.m4v", "*.ts")
    cand = [f for e in exts for f in glob.glob(os.path.join(d, e))]
    cand += [f for e in exts for f in glob.glob(os.path.join(d, e.upper()))]
    files = sorted(set(cand), key=lambda f: -os.path.getsize(f))[:6]
    if not files:
        sys.exit(f"no videos in {d}")
else:
    tmp = tempfile.mkdtemp(prefix="photon-bench-")
    print(f"generating clips in {tmp} ...", flush=True)
    src = ["-f", "lavfi", "-i", "testsrc2=1280x720:rate=30:duration=20",
           "-f", "lavfi", "-i", "sine=frequency=440:duration=20"]
    jobs = [
        ("h264.mp4",  ["-c:v", "libx264", "-preset", "veryfast", "-g", "250", "-c:a", "aac"]),
        ("h264.mkv",  ["-c:v", "libx264", "-preset", "veryfast", "-g", "250", "-c:a", "aac"]),
        ("hevc.mkv",  ["-vf", "scale=640:360", "-c:v", "libx265", "-preset", "ultrafast", "-x265-params", "log-level=none", "-g", "250", "-c:a", "aac"]),
        ("vp9.webm",  ["-vf", "scale=640:360", "-c:v", "libvpx-vp9", "-b:v", "800k",
                       "-deadline", "realtime", "-cpu-used", "6", "-g", "250", "-c:a", "libopus"]),
    ]
    for name, enc in jobs:
        out = os.path.join(tmp, name)
        p = subprocess.run([FF, "-v", "error", "-y"] + src + enc + [out])
        if p.returncode == 0 and os.path.getsize(out) > 0:
            files.append(out)
        else:
            print(f"  skip {name} (encoder unavailable?)")

ver = subprocess.run([FF, "-version"], capture_output=True, text=True).stdout.splitlines()
print("\n=== photon ffmpeg bench ===")
print("cpu:", cpu(), "| cores:", os.cpu_count())
print(ver[0] if ver else "ffmpeg ?")
print("reps:", REPS, "(median, 1 warmup)")

SCALE = r"scale=w=min(168\,iw):h=min(168\,ih):force_original_aspect_ratio=decrease"
for f in files:
    size_mb = os.path.getsize(f) / 1e6
    _, dur_out = run([FP, "-v", "quiet", "-show_entries", "format=duration",
                      "-of", "csv=p=0", f])
    try:
        dur = float(dur_out.strip())
    except ValueError:
        dur = 0.0
    at = min(dur * 0.10, 60.0) if dur > 20 else (dur * 0.25 if dur > 2 else 0.5)
    print(f"\n-- {os.path.basename(f)}  {size_mb:.1f} MB  dur={dur:.1f}s  poster@{at:.1f}s")

    def probe(extra):
        return [FP, "-v", "quiet"] + extra + ["-show_entries", "format=duration",
                                               "-of", "csv=p=0", f]
    def poster(extra_pre, extra_post, scale=SCALE, accurate=False):
        ss = ["-ss", f"{at:.2f}"]
        cmd = [FF, "-v", "quiet", "-threads", "1"] + extra_pre
        cmd += (["-i", f] + ss) if accurate else (ss + ["-i", f])
        return cmd + extra_post + ["-frames:v", "1", "-vf", scale,
                                   "-f", "image2pipe", "-vcodec", "mjpeg", "-"]

    rows = []
    def add(label, cmd, check=None):
        ms, out = bench(cmd)
        note = ""
        if check == "dur":
            try:
                d2 = float(out.strip())
                note = "dur-ok" if abs(d2 - dur) < 1.0 else f"DUR={d2:.1f}!"
            except ValueError:
                note = "DUR?"
        elif check == "img":
            note = f"{len(out)//1024}KB" if len(out) > 1000 else "NO-IMG!"
        rows.append((label, ms, note))

    add("probe current",            probe([]), "dur")
    add("probe cap 32k/0",          probe(["-probesize", "32768", "-analyzeduration", "0"]), "dur")
    add("probe cap 1M/1s",          probe(["-probesize", "1048576", "-analyzeduration", "1000000"]), "dur")
    add("poster current",           poster([], []), "img")
    add("poster cap 32k/0",         poster(["-probesize", "32768", "-analyzeduration", "0"], []), "img")
    add("poster cap+noaudio",       poster(["-probesize", "32768", "-analyzeduration", "0"],
                                           ["-an", "-sn", "-dn"]), "img")
    add("poster bilinear",          poster([], [], SCALE + ":flags=bilinear"), "img")
    add("poster fast_bilinear",     poster([], [], SCALE + ":flags=fast_bilinear"), "img")
    add("poster keyframe-only",     poster(["-skip_frame", "nokey"], ["-an"]), "img")
    add("poster accurate-seek",     poster([], [], accurate=True), "img")
    add("poster threads-auto",      [FF, "-v", "quiet", "-ss", f"{at:.2f}", "-i", f,
                                     "-frames:v", "1", "-vf", SCALE,
                                     "-f", "image2pipe", "-vcodec", "mjpeg", "-"], "img")
    # swscale / decode: 90 frames scaled to 640 wide, null muxer
    for flags in ("bicubic", "bilinear", "fast_bilinear"):
        add(f"decode60+scale640 {flags}",
            [FF, "-v", "quiet", "-threads", "1", "-i", f, "-frames:v", "60",
             "-vf", f"scale=640:-2:flags={flags}", "-an", "-f", "null", "-"])
    add("decode60+scale640 bilinear threads-auto",
        [FF, "-v", "quiet", "-i", f, "-frames:v", "60",
         "-vf", "scale=640:-2:flags=bilinear", "-an", "-f", "null", "-"])

    base = {r[0]: r[1] for r in rows}
    for label, ms, note in rows:
        ref = ("probe current" if label.startswith("probe")
               else "poster current" if label.startswith("poster")
               else "decode60+scale640 bicubic")
        pct = (ms / base[ref] - 1) * 100 if base.get(ref) else 0
        print(f"  {label:42s} {ms:8.1f} ms  {pct:+6.1f}%  {note}")
print("\n=== end (paste all of the above) ===")
PYEOF
