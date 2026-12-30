#!/usr/bin/env python3
"""Checks your disc image and cuts it into the pieces the console reads: persona4.iso.000, persona4.iso.001, ... of 1 GiB.

    python3 split_iso.py "Persona 4.iso" FOLDER
    python3 split_iso.py --elf "Persona 4.iso" FILE    # only the game's program

Copy the pieces beside persona4.xex. (A file on the console's drive ends at 4 GB; the disc has 4.1 GiB.)"""
import hashlib
import pathlib
import sys

PIECE = 1 << 30
CHUNK = 1 << 24
SECTOR = 2048
PROGRAM = b"SLUS_217.82"
SHA1 = "4eeec0360cf2715535d9f7e52eb69d786fb0158c"  # the USA disc's: config/target.json in the P4 decomp


def program(image: pathlib.Path) -> tuple[str, bytes]:
    """What is wrong with the image, or nothing and the game's program."""
    if image.stat().st_size % SECTOR:
        return "não é uma ISO simples (o tamanho não é múltiplo de 2048)", b""
    with image.open("rb") as f:
        f.seek(16 * SECTOR)
        volume = f.read(SECTOR)
        if volume[:6] != b"\x01CD001":
            return "não é uma ISO de DVD (se for .bin ou .zip, converta para .iso)", b""
        at, size = (int.from_bytes(volume[156 + o:160 + o], "little") for o in (2, 10))
        f.seek(at * SECTOR)
        root = f.read(min(size, CHUNK))
        names = []
        for start in range(0, len(root), SECTOR):  # an entry never crosses a sector; a length of 0 ends one
            i = start
            while i < min(start + SECTOR, len(root)) and root[i]:
                name = root[i + 33:i + 33 + root[i + 32]].split(b";")[0]
                names.append(name)
                if name == PROGRAM:
                    where, length = (int.from_bytes(root[i + o:i + o + 4], "little") for o in (2, 10))
                    f.seek(where * SECTOR)
                    elf = f.read(min(length, 4 * CHUNK))
                    if hashlib.sha1(elf).hexdigest() == SHA1:
                        return "", elf
                    return "o SLUS_217.82 foi modificado; é preciso a ISO original", b""
                i += root[i]
    found = [n.decode("ascii", "replace") for n in names if n[4:5] == b"_"]
    return f"não é Persona 4 americano (SLUS_217.82); achei {', '.join(found) or 'outro disco'}", b""


def main() -> None:
    args = sys.argv[1:]
    if only_elf := args[:1] == ["--elf"]:
        del args[0]
    if len(args) != 2:
        raise SystemExit(__doc__)
    image, to = map(pathlib.Path, args)
    wrong, elf = program(image)
    if wrong:
        raise SystemExit(f"{image}: {wrong}")
    if only_elf:
        to.write_bytes(elf)
        return
    size = image.stat().st_size
    to.mkdir(parents=True, exist_ok=True)
    pieces = (size + PIECE - 1) // PIECE
    if (to / f"persona4.iso.{pieces:03}").exists():
        raise SystemExit(f"{to}: já tem pedaços de outra imagem; apague os persona4.iso.* dali")
    with image.open("rb") as src:
        for k in range(pieces):
            left = min(PIECE, size - k * PIECE)
            with (to / f"persona4.iso.{k:03}").open("wb") as dst:
                while left:
                    data = src.read(min(CHUNK, left))
                    if not data:
                        raise SystemExit(f"{image}: acabou antes da hora")
                    dst.write(data)
                    left -= len(data)
            print(f"persona4.iso.{k:03} ({k + 1} de {pieces})", flush=True)


if __name__ == "__main__":
    main()
