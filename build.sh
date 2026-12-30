#!/bin/bash
# Linux cross-build of everything in dist/. Needs: blood 0.0.28, mingw-w64 (g++ 13), clang 18 + lld, wine (icon step).
#   BLOOD_CC : a clang wrapper at <prefix>/bin/clang with real MinGW headers in <prefix>/include. For *.c sources it rewrites the
#              windows-msvc triple to windows-gnu; for links it adds -L<libs> and -Xlinker -lldmingw.
#   LIB      : folder of import libraries named the MSVC way (kernel32.lib, ucrt.lib, msvcrt.lib with the MinGW startup, d3d12.lib, ...).
set -e; cd "$(dirname "$0")"; : "${BLOOD_CC:?set BLOOD_CC, see comments}" "${LIB:?set LIB, see comments}"
X=x86_64-w64-mingw32; WINE=${WINE:-wine}
engine/build.sh ../build; mkdir -p dist/BloodClip/assets/sounds app/native; cp build/bloodcap.lib app/native/; cp build/bloodcap.dll dist/BloodClip/
blood check app; blood test app
blood build bloodclip.main --target x86_64-pc-windows-msvc -o dist/BloodClip/BloodClip.exe
cp assets/logo.rgba dist/BloodClip/assets/; cp assets/sounds/*.wav dist/BloodClip/assets/sounds/; cp README.md LICENSES.txt dist/BloodClip/
$X-gcc -O2 -static -s -o build/seticon.exe tools/seticon.c; (cd build; $WINE seticon.exe ../dist/BloodClip/BloodClip.exe ../assets/bloodclip.ico)
(cd tools; $X-windres uninstaller.rc -O coff -o ../build/uninstaller.o)
$X-g++ -std=c++17 -O2 -static -s -mwindows -municode -D_WIN32_WINNT=0x0A00 -o build/Uninstall.exe tools/installer.cpp build/uninstaller.o -lole32 -luuid -lshell32 -lcomctl32
(cd tools; $X-windres installer.rc -O coff -o ../build/installer.o)
$X-g++ -std=c++17 -O2 -static -s -mwindows -municode -D_WIN32_WINNT=0x0A00 -o dist/BloodClip-Setup.exe tools/installer.cpp build/installer.o -lole32 -luuid -lshell32 -lcomctl32
tests/build.sh; g++ -O1 -o build/mp4_test tests/mp4_test.cpp
(cd dist; rm -rf BloodClip/data BloodClip/clips BloodClip-portable.zip; zip -qr BloodClip-portable.zip BloodClip)
ls -la dist
