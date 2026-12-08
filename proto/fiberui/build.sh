#!/bin/sh
set -e
cd "$(dirname "$0")"
sh deps.sh
windres fiberui.rc -O coff -o fiberui.res
for f in app fiber layout theme menu source autopilot; do
    gcc -std=c23 -O2 -g -Wall -Wextra -fsanitize=bounds -fsanitize-undefined-trap-on-error \
        -isystem deps/scintilla-5.7.0/scintilla/include -isystem deps/lexilla-5.6.0/lexilla/include \
        -c $f.c -o $f.o
done
# g++ only as the linker, for the static C++ runtime Scintilla and Lexilla need.
g++ app.o fiber.o layout.o theme.o menu.o source.o autopilot.o fiberui.res -o fiberui.exe \
    -static-libstdc++ -static-libgcc -static -Ldeps -lscintilla -llexilla \
    -lcomctl32 -lcomdlg32 -ldwmapi -lgdi32 -lshlwapi -luxtheme \
    -limm32 -lole32 -luuid -loleaut32 -ladvapi32 -loleacc
