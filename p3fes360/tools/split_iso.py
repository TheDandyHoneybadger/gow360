#!/usr/bin/env python3
"""Cuts your disc image into the pieces the console reads: p3fes.iso.000, p3fes.iso.001, ... of 1 GiB.

    python3 split_iso.py "Persona 3 FES.iso" FOLDER

Copy the pieces beside p3fes.xex. (A file on the console's drive ends at 4 GB; the disc has 4.6.)"""
import pathlib
import sys

PIECE = 1 << 30
CHUNK = 1 << 24


def main() -> None:
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    image, folder = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
    size = image.stat().st_size
    if size % 2048:
        raise SystemExit(f"{image}: not a plain ISO (its size is not a multiple of 2048)")
    folder.mkdir(parents=True, exist_ok=True)
    pieces = (size + PIECE - 1) // PIECE
    if (folder / f"p3fes.iso.{pieces:03}").exists():
        raise SystemExit(f"{folder}: holds pieces of another image; remove them first")
    with image.open("rb") as src:
        for k in range(pieces):
            left = min(PIECE, size - k * PIECE)
            with (folder / f"p3fes.iso.{k:03}").open("wb") as dst:
                while left:
                    data = src.read(min(CHUNK, left))
                    if not data:
                        raise SystemExit(f"{image}: ended early")
                    dst.write(data)
                    left -= len(data)
            print(f"p3fes.iso.{k:03}")


if __name__ == "__main__":
    main()
