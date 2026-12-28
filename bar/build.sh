#!/bin/sh
# Cross-compile from Linux or MSYS2 with MinGW-w64
set -e
P=${PREFIX-x86_64-w64-mingw32-}
${P}windres FloatBar.rc -O coff -o FloatBar.res.o
${P}g++ -std=c++17 -O2 -Wall -Wextra -Wno-missing-field-initializers -municode -mwindows -static -s -ffunction-sections -Wl,--gc-sections \
  FloatBar.cpp live.cpp weather.cpp default_settings.cpp FloatBar.res.o -o FloatBar.exe \
  -lole32 -loleaut32 -luuid -lshell32 -lshlwapi -ldwmapi -lcomdlg32 -lwtsapi32 -lpsapi -ladvapi32 -lgdi32 -luser32
rm -f FloatBar.res.o
