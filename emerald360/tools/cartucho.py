#!/usr/bin/env python3
"""Confere o cartucho e o copia para a pasta de saida: cartucho.py <.gba ou .zip> <pasta de saida>"""
import hashlib
import shutil
import sys
import zipfile
from pathlib import Path

EMERALD = "f3ae088181bf583e55daf962a92bb46f4f1d07b7"  # Pokemon - Emerald Version (USA, Europe)


def main():
    source, out = Path(sys.argv[1]), Path(sys.argv[2])
    if zipfile.is_zipfile(source):
        with zipfile.ZipFile(source) as z:
            names = [n for n in z.namelist() if n.lower().endswith(".gba")]
            if len(names) != 1:
                sys.exit("ERRO: o .zip precisa ter um arquivo .gba, e so um")
            rom = z.read(names[0])
    else:
        rom = source.read_bytes()
    if len(rom) < 0xC0 or rom[0xB2] != 0x96 or len(rom) > 32 << 20:
        sys.exit("ERRO: isto nao e um cartucho de GBA")
    title, code = rom[0xA0:0xAC].decode("ascii", "replace").strip("\0 "), rom[0xAC:0xB0].decode("ascii", "replace")
    if code != "BPEE":
        sys.exit(f"ERRO: este e o {title} ({code}); precisa ser o Pokemon Emerald americano (BPEE)")
    if hashlib.sha1(rom).hexdigest() == EMERALD:
        print("cartucho: Pokemon Emerald (USA, Europe), original")
    else:
        print("AVISO: e um Pokemon Emerald modificado (traducao ou hack). Se ele mudou mapas ou o lugar das coisas na")
        print("       memoria, o 3D pode sair errado; o botao Y volta para a imagem do GBA.")
    (out / "emerald.gba").write_bytes(rom)
    save = source.with_suffix(".sav")
    if save.exists() and not (out / "emerald.sav").exists():
        shutil.copyfile(save, out / "emerald.sav")
        print("save:", save.name, "copiado junto")


main()
