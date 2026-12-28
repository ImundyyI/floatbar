#!/bin/sh
# Cross-build from Linux or MSYS2 with MinGW-w64.
set -e
cd "$(dirname "$0")"
CXX=${CXX:-x86_64-w64-mingw32-g++}
$CXX -std=c++17 -O2 -Wall -Wextra -Wno-missing-field-initializers -municode -mwindows -static -s FloatMenu.cpp -o FloatMenu.exe \
  -ld2d1 -ldwrite -lwindowscodecs -lole32 -lshell32 -lshcore -lpowrprof -ladvapi32 -lgdi32 -luser32 -luuid
