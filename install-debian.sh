#!/bin/sh
set -eu
cd "$(dirname "$0")"
if [ "$(id -u)" = 0 ]; then echo "Run as your desktop user"; exit 1; fi
sudo apt-get update
sudo apt-get install build-essential cmake linux-libc-dev libsdl2-dev libgl-dev libturbojpeg0-dev libasound2-dev libfltk1.3-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DLUMENOX_DESKTOP=ON
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure
cmake --install build --prefix "$HOME/.local"
