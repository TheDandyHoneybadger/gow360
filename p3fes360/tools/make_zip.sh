#!/bin/bash
# O zip pronto, do que esta no ultimo commit: uma pasta so, com o .bat, o port e o que ele usa do resto do repositorio.
#   make_zip.sh <arquivo.zip>
set -euo pipefail
ZIP="$(realpath -m "$1")"
cd "$(dirname "$0")/../.."
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
git archive --prefix=tudo/ HEAD p3fes360 runtime/rt_fiber.c runtime/rt_fiber.h runtime/x360/xenon/blit.vert runtime/x360/xenon/blit.frag LICENSE | tar -x -C "$TMP"
mv "$TMP/tudo/p3fes360" "$TMP/p3fes360"
mv "$TMP/tudo/runtime" "$TMP/tudo/LICENSE" "$TMP/p3fes360/"
rm -f "$ZIP"
python3 -I - "$TMP" "$ZIP" <<'PYEOF'
import pathlib
import sys
import zipfile

top = pathlib.Path(sys.argv[1])
with zipfile.ZipFile(sys.argv[2], "w", zipfile.ZIP_DEFLATED) as z:
    for f in sorted((top / "p3fes360").rglob("*")):
        if f.is_file():
            z.write(f, f.relative_to(top))
PYEOF
