#!/bin/sh
# Build EchoGuard native (C/Win32) with mingw-w64.
set -e
cd "$(dirname "$0")"
CC=${CC:-x86_64-w64-mingw32-gcc}
RC=${RC:-x86_64-w64-mingw32-windres}
$RC app.rc -O coff -o app.res.o
$CC -std=c11 -O2 -Wall -Wextra -Wno-unused-parameter \
  -finput-charset=UTF-8 -fexec-charset=UTF-8 -fwide-exec-charset=UTF-16LE \
  -DUNICODE -D_UNICODE \
  -o Marra.exe main.c core.c app.res.o \
  -static -s -mwindows -municode -lole32 -luuid -lshell32 -ladvapi32 -lgdi32 -luser32
ls -lh Marra.exe
