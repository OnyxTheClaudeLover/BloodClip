#!/bin/sh
# Builds engine_test.exe and ui_test.exe into build/ (needs engine/build.sh first).
set -e; cd "$(dirname "$0")"; CXX=${CXX:-x86_64-w64-mingw32-g++}; F="-std=c++17 -O2 -static -s -mwindows -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00"; L="-ld3d11 -ldxgi -lwinmm -lpsapi -lgdi32 -lgdiplus -ldwmapi -lole32 -luuid"
$CXX $F -o ../build/engine_test.exe engine_test.cpp ../build/bloodcap.lib $L
$CXX $F -o ../build/ui_test.exe ui_test.cpp $L -loleaut32 -lpdh -lshell32 -ladvapi32
