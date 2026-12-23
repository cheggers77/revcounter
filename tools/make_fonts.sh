#!/bin/bash
# Regenerates the Montserrat font headers in firmware/src/fonts.
# Usage: tools/make_fonts.sh <folder with Montserrat-Bold.ttf, -SemiBold.ttf, -Medium.ttf>
# Montserrat is SIL OFL 1.1: https://github.com/JulietaUla/Montserrat (fonts/ttf)
set -e
SRC="${1:?folder with the Montserrat .ttf files}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PY="${PYTHON:-python3}"
OUT="$ROOT/firmware/src/fonts"
gen() { "$PY" "$ROOT/tools/gfxfont.py" "$SRC/Montserrat-$1.ttf" "$2" "Montserrat_$3$1_$2" "$OUT/Montserrat_$3$1_$2.h" $4; }

# Full ASCII text fonts.
gen SemiBold 18
gen Medium 24
gen Bold 28
gen Bold 36
gen Bold 52

# Numbers only (% & ' ( ) * + , - . / 0-9 :), so the big sizes stay small.
gen Bold 40 Num 0x25-0x3A
gen Bold 52 Num 0x25-0x3A
gen Bold 80 Num 0x25-0x3A
gen Bold 90 Num 0x25-0x3A
gen Bold 100 Num 0x25-0x3A
gen Bold 150 Num 0x25-0x3A
gen Medium 30 Num 0x25-0x3A
