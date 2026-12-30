#!/bin/sh
# PHOTON_JOBS=6 ./build.sh  # faster, hotter, may freeze desktop
# PHOTON_TESTS=1 ./build.sh # include --test-transfer suite
# PHOTON_O2=1 ./build.sh    # -O2 instead of default -O1 (hotter)
set -e
cd "$(dirname "$0")"

# Each g++ -O2 TU peaks 0.65-0.82GB and saturates a core; -j$(nproc)
# froze 6-core/16GB desktops (all cores + swap/HDD thrash). Default:
# max 3 jobs, and at most one job per 2GB currently available.
# Incremental builds (1-2 TUs) are unaffected.
if [ -n "$PHOTON_JOBS" ]; then
    jobs=$PHOTON_JOBS
else
    jobs=$(nproc 2>/dev/null || echo 2)
    [ "$jobs" -gt 3 ] && jobs=3
    avail_kb=$(awk '/^MemAvailable:/ {print $2}' /proc/meminfo 2>/dev/null)
    if [ -n "$avail_kb" ]; then
        ram_jobs=$((avail_kb / 2097152))
        [ "$ram_jobs" -lt 1 ] && ram_jobs=1
        [ "$jobs" -gt "$ram_jobs" ] && jobs=$ram_jobs
    fi
fi
case $jobs in ''|*[!0-9]*|0) echo "bad PHOTON_JOBS: $jobs" >&2; exit 1;; esac

tests=OFF
[ "$PHOTON_TESTS" = 1 ] && tests=ON
o2=OFF
[ "$PHOTON_O2" = 1 ] && o2=ON
# ccache: cheap compression, generous cap; identical rebuilds and
# branch switches become near-free. Respect user's own settings.
if command -v ccache >/dev/null 2>&1; then
    : "${CCACHE_MAXSIZE:=2G}" "${CCACHE_COMPRESSLEVEL:=1}"
    export CCACHE_MAXSIZE CCACHE_COMPRESSLEVEL
fi
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DPHOTON_TESTS=$tests -DPHOTON_O2=$o2
# nice/ionice: desktop stays responsive even while compiling.
if command -v ionice >/dev/null 2>&1; then
    nice -n 10 ionice -c 2 -n 7 cmake --build build -j"$jobs"
else
    nice -n 10 cmake --build build -j"$jobs"
fi
echo "Built: ./build/photon"
