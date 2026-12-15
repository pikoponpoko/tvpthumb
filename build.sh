#!/bin/sh
# MinGW-w64 で 64 ビット・32 ビットの DLL と動作確認用の exe を作る（Linux。Windows では MSYS2 の MinGW でも同じ）
#   sudo apt-get install g++-mingw-w64-x86-64-posix g++-mingw-w64-i686-posix libz-mingw-w64-dev
#   sh build.sh [出力先=dist]
set -e
cd "$(dirname "$0")"
OUT=${1:-dist}
mkdir -p "$OUT"
FLAGS="-O2 -std=c++17 -Wall -Wextra -Wno-unused-parameter -Wno-cast-function-type -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0601"
LINK="-static -static-libgcc -static-libstdc++ -s"
LIBS="-l:libz.a -lole32 -loleaut32 -luuid -lgdi32 -luser32 -lshlwapi -lshell32 -ladvapi32 -lmsimg32"
for arch in x86_64 i686; do
  case $arch in x86_64) tag=x64; FIX= ;; i686) tag=x86; FIX=-Wl,--enable-stdcall-fixup ;; esac
  CXX=$arch-w64-mingw32-g++
  $CXX $FLAGS -shared -o "$OUT/tvpthumb_$tag.dll" src/dll.cpp src/tvpp.cpp src/label.cpp src/tvpthumb.def $LINK $FIX $LIBS
  $CXX $FLAGS -municode -o "$OUT/tvpthumb_test_$tag.exe" test/wintest.cpp $LINK $LIBS
done
(cd "$OUT" && sha256sum tvpthumb_*.dll tvpthumb_test_*.exe install.bat 2>/dev/null > SHA256SUMS.txt || true)
ls -l "$OUT"
