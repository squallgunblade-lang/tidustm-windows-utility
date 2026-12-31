#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p dist
ZIG="${ZIG:-zig}"
python3 ../tools/make_icons.py
llvm-rc-23 /fo dist/app.res src/app.rc
"$ZIG" c++ -target x86_64-windows-gnu -std=c++17 -O2 -Wall -Wextra \
  -municode -Wl,--subsystem,windows -static \
  src/main.cpp dist/app.res -o dist/SbloccaDiscoUSB.exe \
  -lcomctl32 -lshell32 -lole32 -luuid -lrstrtmgr -ladvapi32 -lgdi32 \
  -lsetupapi -lcfgmgr32
rm -f dist/SbloccaDiscoUSB.pdb
cp README.txt dist/LEGGIMI.txt
