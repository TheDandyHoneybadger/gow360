#!/bin/bash
# O zip pronto, do que esta no ultimo commit, com o port do Persona 3 FES dentro:  make_zip.sh <arquivo.zip> <pasta do p3fes360>
# O p3fes360 e um repositorio privado: o zip e so para voce.
set -euo pipefail
ZIP="$(realpath -m "${1:?uso: make_zip.sh <arquivo.zip> <pasta do p3fes360>}")"
P3PORT="$(cd "${2:?uso: make_zip.sh <arquivo.zip> <pasta do p3fes360>}" && pwd)"
HERE="$(cd "$(dirname "$0")/.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/persona4/p3fes360"
# Dentro de uma subpasta do repositorio, o git archive leva so ela
git -C "$HERE" archive HEAD | tar x -C "$TMP/persona4"
git -C "$P3PORT" archive HEAD | tar x -C "$TMP/persona4/p3fes360"
rm -f "$ZIP"
python3 - "$TMP" "$ZIP" <<'PYEOF'
import pathlib, sys, zipfile
top = pathlib.Path(sys.argv[1])
with zipfile.ZipFile(sys.argv[2], "w", zipfile.ZIP_DEFLATED) as z:
    for f in sorted(top.rglob("*")):
        if f.is_file():
            z.write(f, f.relative_to(top))
PYEOF
