#!/bin/sh
# Needs MinGW-w64: "x86_64-w64-mingw32-g++" on Linux, or g++ from MSYS2 on Windows.
set -e
cd "$(dirname "$0")"
CXX=${CXX:-x86_64-w64-mingw32-g++}
mkdir -p dist
$CXX -std=c++17 -O2 -Wall -s -static -Wl,--no-insert-timestamp src/main.cpp src/parts.cpp -o dist/PCCrasher.exe \
  -ld3d11 -ldxgi -ldxguid -luuid -lole32 -lsetupapi -lwinhttp -luser32 -ladvapi32
