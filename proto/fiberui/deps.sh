#!/bin/sh
# Downloads pinned Scintilla and Lexilla releases into deps/ (only if missing) and builds
# deps/libscintilla.a and deps/liblexilla.a. Lexilla is trimmed to the C++ lexer.
# No scripts from the archives are run; the sources are compiled directly (no make here).
set -e
cd "$(dirname "$0")"
SCI=5.7.0 SCI_ZIP=scintilla570.zip SCI_SHA=3c295e5d84694b35e5cb7094b78fad617fcc0287390935e381ec2b66d09bb32e
LEX=5.6.0 LEX_ZIP=lexilla560.zip LEX_SHA=141f6b226e537205ae42ebbc847d912884aff7b6dc3a0b2b63a1225348ac2fb9
mkdir -p deps

if [ -f deps/libscintilla.a ] && [ -f deps/liblexilla.a ]; then
    exit 0
fi

fetch() {   # zip sha dir
    [ -f "deps/$1" ] || curl -sSfL -o "deps/$1" "https://www.scintilla.org/$1"
    echo "$2 *deps/$1" | sha256sum -c --quiet -
    if [ ! -d "deps/$3" ]; then
        rm -rf "deps/$3.part"
        mkdir "deps/$3.part"
        unzip -q "deps/$1" -d "deps/$3.part"
        mv "deps/$3.part" "deps/$3"
    fi
}
fetch $SCI_ZIP $SCI_SHA scintilla-$SCI
fetch $LEX_ZIP $LEX_SHA lexilla-$LEX

S=deps/scintilla-$SCI/scintilla
L=deps/lexilla-$LEX/lexilla
O=deps/obj
rm -rf $O
mkdir -p $O/sci $O/lex

# Lexilla's catalogue with only the C++ lexer (the generated lists are one entry per line).
awk '/^extern const LexerModule lm/ && !/lmCPP;/ {next} /^\t\t&lm/ && !/&lmCPP,/ {next} {print}' \
    $L/src/Lexilla.cxx > $O/lex/Lexilla.cxx

CXX="g++ -std=c++20 -O2 -w -DNDEBUG -DLEXILLA_NO_EXPORT -I$S/include -I$S/src -I$S/win32 -I$L/include -I$L/lexlib"
pids=
for f in $S/src/*.cxx $S/win32/HanjaDic.cxx $S/win32/PlatWin.cxx $S/win32/ListBox.cxx \
         $S/win32/SurfaceGDI.cxx $S/win32/SurfaceD2D.cxx $S/win32/ScintillaWin.cxx; do
    $CXX -c $f -o $O/sci/$(basename $f .cxx).o &
    pids="$pids $!"
done
for f in $L/lexlib/*.cxx $L/lexers/LexCPP.cxx $O/lex/Lexilla.cxx; do
    $CXX -c $f -o $O/lex/$(basename $f .cxx).o &
    pids="$pids $!"
done
for p in $pids; do wait $p; done
ar rcs deps/libscintilla.a $O/sci/*.o
ar rcs deps/liblexilla.a $O/lex/*.o
