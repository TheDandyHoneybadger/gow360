#!/usr/bin/env python3
"""The programs of VU1 (the 3D geometry) in Persona 4's program, for the P3FES decomp's generator to translate to C++.

    python3 -I vu1.py --elf SLUS_217.82 --p3 <checkout of P3FES-Decompilation> --out DIR

RenderWare keeps each as a DMA packet of its own: a `ret` tag, then the VIF codes that put the program in VU1's memory.
DIR receives one .bin for each, named by its address, and census.json. A program Persona 3 FES has too, byte for byte,
goes under its address there: by that the port knows the meshes it draws without VU1 (compat/meshes.cpp)."""
import argparse
import hashlib
import json
import pathlib
import struct

from program import Elf

NOT_P3 = 0x10000000  # added to the address of a program that is the game's own, which one of P3's could have there


def packet(words, k: int):
    """The VU1 program of the packet at words[k], and which word of it is the first; None where there is none."""
    low = words[k]
    size = low & 0xFFFF
    if low >> 28 != 6 or low & 0x0FFF0000 or not size or k + 4 + size * 4 > len(words):
        return None
    at, end, code, first = k + 2, k + 4 + size * 4, [], None
    while at < end:
        w = words[at]
        at += 1
        if not w:
            continue
        if w >> 24 & 0x7F != 0x4A:
            return None
        count = (w >> 16 & 0xFF or 256) * 2
        if (w & 0xFFFF) * 2 != len(code) or at + count > end:
            return None
        first = at if first is None else first
        code += words[at:at + count]
        at += count
    return (code, first) if code and len(code) <= 4096 else None


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--elf", type=pathlib.Path, required=True)
    ap.add_argument("--p3", type=pathlib.Path, required=True)
    ap.add_argument("--out", type=pathlib.Path, required=True)
    a = ap.parse_args()
    known = {p["sha256_16"]: p for p in json.loads((a.p3 / "symbols/vu1_micro_census.json").read_text())["programs"]}
    a.out.mkdir(parents=True, exist_ok=True)
    for old in a.out.glob("*.bin"):
        old.unlink()
    rows, seen, shared = [], set(), 0
    for lo, _, words in Elf(a.elf.read_bytes()).segments:
        for k in range(-(lo >> 2) % 4, len(words) - 4, 4):
            got = packet(words, k)
            if not got:
                continue
            code = struct.pack(f"<{len(got[0])}I", *got[0])
            sha = hashlib.sha256(code).hexdigest()[:16]
            if sha in seen:
                continue
            seen.add(sha)
            p3 = known.get(sha)
            shared += p3 is not None
            va = int(p3["code_va"], 16) if p3 else lo + got[1] * 4 + NOT_P3
            family = p3["family"] if p3 else "p4"
            (a.out / f"{va:08x}.bin").write_bytes(code)
            rows.append({"name": f"vu1_prog_{len(rows):03}_{family}", "code_va": f"0x{va:x}", "p4_va": f"0x{lo + got[1] * 4:x}",
                         "bytes": len(code), "sha256_16": sha})
    (a.out / "census.json").write_text("[\n" + ",\n".join(map(json.dumps, rows)) + "\n]\n")
    print(f"VU1: {len(rows)} programs, {shared} of them Persona 3 FES's too")


if __name__ == "__main__":
    main()
