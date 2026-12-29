#!/usr/bin/env python3
"""Puts the files of a mods folder into the disc's pieces that split_iso.py made. The disc image itself is only read.

    python3 mods.py "Persona 3 FES.iso" PIECES MODS [BUTTONS]

A mod keeps the disc's paths below a folder named DATA, BTL or BGM, at any depth: MODS/xbox/DATA/CAMP/X.SPR replaces that
file, MODS/xbox/DATA/CAMP/Y.PAK/z.tmx (or .../CAMP/Y/z.tmx) the file z.tmx inside the archive Y.PAK. A file can't be larger
than the one it replaces: the game's program knows every size. BUTTONS has the pictures of an Xbox 360 pad that take the
place of the PlayStation's (buttons.py); a mod of the same file wins. What an earlier run replaced is first put back."""
import pathlib
import sys

import buttons
from split_iso import PIECE, SECTOR, program

VOLUMES = {"DATA": "DATA.CVM", "BTL": "BTL.CVM", "BGM": "BGM.CVM"}
CVM_HEADER = 0x1800
RECORD = "mods_aplicados.txt"


def listing(f, base: int, where: int, size: int):
    """The entries of a directory: name, byte in the image, size, whether it's a directory."""
    f.seek(base + where * SECTOR)
    data = f.read(size)
    for start in range(0, len(data), SECTOR):
        i = start
        while i < min(start + SECTOR, len(data)) and data[i]:
            entry = data[i:i + data[i]]
            name = entry[33:33 + entry[32]]
            if name not in (b"\0", b"\1"):
                at, length = (int.from_bytes(entry[o:o + 4], "little") for o in (2, 10))
                yield name.split(b";")[0].decode("latin-1").upper().rstrip("."), at, length, bool(entry[25] & 2)
            i += data[i]


def root(f, base: int) -> tuple[int, int]:
    f.seek(base + 16 * SECTOR)
    volume = f.read(SECTOR)
    if volume[1:6] != b"CD001":
        raise SystemExit("o disco não tem os volumes que o jogo usa")
    return tuple(int.from_bytes(volume[156 + o:160 + o], "little") for o in (2, 10))


def disc_files(f) -> dict[tuple[str, ...], tuple[int, int]]:
    """Every file of the game's volumes: (volume, folder..., name) to its byte in the image and its size."""
    outer = {name: at for name, at, _, folder in listing(f, 0, *root(f, 0)) if not folder}
    files = {}
    for volume, name in VOLUMES.items():
        if name not in outer:
            continue
        base = outer[name] * SECTOR + CVM_HEADER
        todo = [((volume,), *root(f, base))]
        while todo:
            path, where, size = todo.pop()
            for name, at, length, folder in list(listing(f, base, where, size)):
                if folder:
                    todo.append((path + (name,), at, length))
                else:
                    files[path + (name,)] = base + at * SECTOR, length
    return files


def members(data: bytes):
    """The files in an archive: a name of 252 bytes, the size, the contents, up to the next 64 bytes."""
    i = 0
    while i + 256 <= len(data) and data[i]:
        name, size = data[i:i + 252].split(b"\0")[0], int.from_bytes(data[i + 252:i + 256], "little")
        if i + 256 + size > len(data) or not all(32 <= c < 127 for c in name):
            return
        yield name.decode("ascii").replace("\\", "/").split("/")[-1].upper(), i + 256, size
        i += 256 + (size + 63 & ~63)


def same_name(archive: str, folder: str) -> bool:
    return folder in (archive, archive.rsplit(".", 1)[0])


def place(data: bytes, inside: tuple[str, ...]) -> tuple[int, int] | None:
    """Where the file at that path is within an archive, archives in it included."""
    for name, at, size in members(data):
        if len(inside) == 1 and name == inside[0]:
            return at, size
        if len(inside) > 1 and same_name(name, inside[0]) and (found := place(data[at:at + size], inside[1:])):
            return at + found[0], found[1]
    return None


def target(f, files, path: tuple[str, ...]) -> tuple[int, int] | None:
    if path in files:
        return files[path]
    for n in range(len(path) - 1, 1, -1):  # an archive on the way
        for whole, (at, size) in files.items():
            if len(whole) == n and whole[:-1] == path[:n - 1] and same_name(whole[-1], path[n - 1]):
                f.seek(at)
                if found := place(f.read(size), path[n:]):
                    return at + found[0], found[1]
    return None


def write(pieces: pathlib.Path, at: int, data: bytes) -> None:
    while data:
        with (pieces / f"p3fes.iso.{at // PIECE:03}").open("r+b") as f:
            f.seek(at % PIECE)
            n = f.write(data[:PIECE - at % PIECE])
        at, data = at + n, data[n:]


def main() -> None:
    if len(sys.argv) not in (4, 5):
        raise SystemExit(__doc__)
    image, pieces, mods, *pad = map(pathlib.Path, sys.argv[1:])
    record = pieces / RECORD
    found = sorted(p for p in mods.rglob("*") if p.is_file()) if mods.is_dir() else []
    pad = [p for p in pad if p.is_dir()]
    if not found and not pad and not record.exists():
        return
    if wrong := program(image)[0]:
        raise SystemExit(f"{image}: {wrong}")
    with image.open("rb") as f:
        for line in record.read_text("utf-8").splitlines() if record.exists() else []:
            at, size = map(int, line.split()[:2])
            f.seek(at)
            write(pieces, at, f.read(size))
        done, ignored = [], 0
        files = disc_files(f) if found or pad else {}
        swapped = buttons.changes(image, files, pad[0], pieces) if pad else []
        for at, data, name in swapped:
            done.append(f"{at} {len(data)} {name} (botões)\n")
        if swapped:
            record.write_text("".join(done), "utf-8")
            for at, data, _ in swapped:
                write(pieces, at, data)
        if pad:
            n = len({name for *_, name in swapped})
            print(f"botões: os do Xbox 360 entraram em {n} arquivos do jogo (lista em botoes_trocados.txt)" if n else
                  "botões: nenhum botão do PlayStation foi reconhecido no disco; as imagens ficam como são")
        for p in found:
            parts = tuple(x.upper() for x in p.relative_to(mods).parts)
            start = next((k for k, x in enumerate(parts[:-1]) if x in VOLUMES), None)
            if start is None:
                ignored += 1
                continue
            path = parts[start:]
            shown = "/".join(path)
            where = target(f, files, path)
            data = p.read_bytes()
            if where is None:
                print(f"mods: {shown}: o disco não tem esse arquivo; pulado")
            elif len(data) > where[1]:
                print(f"mods: {shown}: tem {len(data)} bytes, e no disco só cabem {where[1]}; pulado")
            else:
                done.append(f"{where[0]} {where[1]} {shown}\n")
                record.write_text("".join(done), "utf-8")  # before the pieces change, so a run cut short is put back too
                write(pieces, where[0], data.ljust(where[1], b"\0"))
    if len(done) > len(swapped):
        print(f"mods: {len(done) - len(swapped)} arquivos trocados")
    if not done:
        record.unlink(missing_ok=True)
    if ignored:
        print(f"mods: {ignored} arquivos fora de uma pasta DATA, BTL ou BGM; ignorados")


if __name__ == "__main__":
    main()
