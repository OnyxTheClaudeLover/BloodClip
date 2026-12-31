#!/bin/sh
# Cross/native build of bloodcap.dll with MinGW-w64 g++ (13+). Usage: engine/build.sh [outdir]
set -e
cd "$(dirname "$0")"; OUT=${1:-../build}; mkdir -p "$OUT"
CXX=${CXX:-x86_64-w64-mingw32-g++}; RC=${WINDRES:-x86_64-w64-mingw32-windres}
"$RC" res.rc -O coff -o "$OUT/res.o"
for f in capture audio save shell feedback voice library player spool api; do
  "$CXX" -std=c++17 -O2 -Wall -Wno-unknown-pragmas -Wno-misleading-indentation -Wno-attributes -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00 -DNTDDI_VERSION=0x0A00000C -DUNICODE -D_UNICODE -I. -c $f.cpp -o "$OUT/$f.o" &
done; wait
cd "$OUT"; "$CXX" -shared -static -s -o bloodcap.dll capture.o audio.o save.o shell.o feedback.o voice.o library.o player.o spool.o api.o res.o -Wl,--out-implib,bloodcap.lib \
  -ld3d11 -ldxgi -lmfplat -lmfreadwrite -lmfuuid -lmf -lole32 -loleaut32 -luuid -lruntimeobject -lwinmm -lavrt -lgdiplus -lgdi32 -lcomctl32 -ldwmapi -lpdh -lpsapi -lshell32 -lshlwapi -ladvapi32 -lstrmiids -lsapi -lpropsys -lksuser -luser32 -lshcore
