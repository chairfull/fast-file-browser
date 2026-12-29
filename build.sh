#!/bin/sh
# PHOTON_JOBS=2 ./build.sh  # cooler
set -e
cd "$(dirname "$0")"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"${PHOTON_JOBS:-$(nproc)}"
echo "Built: ./build/photon"
