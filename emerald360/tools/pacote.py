#!/usr/bin/env python3
"""Baixa o pacote grafico publico do superdream e o abre numa pasta, conferindo cada parte pelo SHA-256.

pacote.py <pasta de trabalho>   deixa o pacote aberto em <pasta de trabalho>/base

A arte e (c) 2026 Anshu Chimala e os artistas que contribuiram, CC BY-NC 4.0: nada dela fica neste repositorio.
"""
import hashlib
import json
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import brotli
import numpy as np

FRAME = 4 << 20
# O programa do superdream que abre o pacote, na versao com que isto foi testado.
TOOL = "https://raw.githubusercontent.com/achimala/superdream/5beab62c08a8b0bf8cc9766ced636bbb1850378f/ios/Tools/prism_pack.py"
TOOL_SHA256 = "49b6056b9d9da7f1e168bad8ee5d252464d0c107dc81ffa97114f55cc9135fab"


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while block := f.read(1 << 20):
            h.update(block)
    return h.hexdigest()


def fetch(url, path, expected):
    if path.exists() and sha256(path) == expected:
        return
    temporary = path.with_suffix(".baixando")
    subprocess.run(["curl", "-fsSL", "--retry", "5", "--retry-delay", "2", "-o", temporary, url], check=True)
    if sha256(temporary) != expected:
        temporary.unlink()
        sys.exit(f"ERRO: {url} veio diferente do esperado; rode de novo")
    os.replace(temporary, path)
    print("baixado:", path.name, flush=True)


def decode(path, size):
    """As partes sao quadros de 4 MB: brotli, e os vertices ainda em 20 planos de diferencas."""
    data, at, out = path.read_bytes(), 0, []
    while size:
        want = min(FRAME, size)
        mode, length = data[at], int.from_bytes(data[at + 1:at + 5], "little")
        body = data[at + 5:at + 5 + length]
        at += 5 + length
        raw = body if mode == 0 else brotli.decompress(body)
        if mode == 20:
            even = want // 20 * 20
            planes = np.frombuffer(raw, np.uint8, even).reshape(20, -1)
            raw = np.cumsum(planes, axis=1, dtype=np.uint8).T.tobytes() + raw[even:]
        if len(raw) != want:
            sys.exit(f"ERRO: {path.name} tem um quadro do tamanho errado")
        out.append(raw)
        size -= want
    return b"".join(out)


def main():
    work = Path(sys.argv[1])
    base = work / "base"
    if base.exists():
        return
    pack = json.loads((Path(__file__).parent / "pacote.json").read_text(encoding="utf-8"))
    (work / "partes").mkdir(parents=True, exist_ok=True)
    print("Arte:", pack["attribution"], pack["license"])
    files = [work / "partes" / part[2].rsplit("/", 1)[1] for part in pack["parts"]]
    with ThreadPoolExecutor(4) as pool:
        list(pool.map(lambda job: fetch(job[0][2], job[1], job[0][1]), zip(pack["parts"], files)))
    archive, h = work / "pacote.prismpack", hashlib.sha256()
    with open(archive, "wb") as f:
        for part, path in zip(pack["parts"], files):
            raw = decode(path, part[0])
            h.update(raw)
            f.write(raw)
    if h.hexdigest() != pack["sha256"]:
        sys.exit("ERRO: o pacote montado nao confere")
    tool = work / "prism_pack.py"
    fetch(TOOL, tool, TOOL_SHA256)
    subprocess.run([sys.executable, "-I", tool, "extract", archive, base], check=True, stdout=subprocess.DEVNULL)
    archive.unlink()
    print("pacote aberto em", base)


main()
