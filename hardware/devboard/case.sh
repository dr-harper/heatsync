#!/usr/bin/env bash
# Build the case from the board: features (KiCad's Python), the populated board's STEP
# (kicad-cli), the base and lid (case/*.step, *.stl), then the clearance check, which fails if the
# case meets the board anywhere but its supports, and the renders (docs/case-*.png).
#
#   ./case.sh
#
# Needs KiCad 10 and uv; CadQuery runs in a throwaway environment (nothing installed globally).
# KICAD_APP overrides where KiCad is (default ~/Applications/KiCad/KiCad.app, then /Applications).
set -euo pipefail
cd "$(dirname "$0")"

KICAD_APP="${KICAD_APP:-$HOME/Applications/KiCad/KiCad.app}"
[ -d "$KICAD_APP" ] || KICAD_APP=/Applications/KiCad/KiCad.app
KICAD_CLI="$KICAD_APP/Contents/MacOS/kicad-cli"
KICAD_PYTHON="$KICAD_APP/Contents/Frameworks/Python.framework/Versions/Current/bin/python3"
export KICAD10_3DMODEL_DIR="${KICAD10_3DMODEL_DIR:-$KICAD_APP/Contents/SharedSupport/3dmodels}"
CADQUERY=(uvx --python 3.12 --with cadquery python)

mkdir -p build/case
"$KICAD_PYTHON" tools/case_features.py
"$KICAD_CLI" pcb export step --force -o build/case/board.step kicad/board.kicad_pcb > /dev/null
"${CADQUERY[@]}" tools/case.py
"${CADQUERY[@]}" tools/case_render.py > build/case/render.log 2>&1 & render=$!
check=0; "${CADQUERY[@]}" tools/case_check.py || check=$?
drawn=0; wait "$render" || drawn=$?
grep -v -i warning build/case/render.log || true
[ "$check" -eq 0 ] && [ "$drawn" -eq 0 ]
