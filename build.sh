#!/bin/bash
# 交叉编译 wallpaper.exe（llvm-mingw，静态 libc++，与 dist 旧版依赖一致）
set -e
cd "$(dirname "$0")/src"
TC=$PWD/../toolchain/llvm-mingw/bin
mkdir -p /tmp/wpbuild
$TC/x86_64-w64-mingw32-windres app.rc -O coff -o /tmp/wpbuild/app.res
$TC/x86_64-w64-mingw32-clang++ -std=c++17 -O2 -mwindows -static \
  -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00 \
  -I. -Ishim -I../sdk/extract/build/native/include \
  main.cpp manager.cpp engine.cpp preview.cpp /tmp/wpbuild/app.res \
  -L../lib -lWebView2Loader -lgdiplus -lcomdlg32 -lshell32 -lole32 -luuid \
  -luser32 -lgdi32 -ldwmapi -o ../dist/wallpaper.exe
ls -lh ../dist/wallpaper.exe
