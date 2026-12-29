#!/usr/bin/env python3
"""Runs a program built with the console's compiler and xsdk under qemu-system-ppc64, on the stand-in kernel beside this
file: 32-bit mode, 64-bit registers and the console's calling convention, as on the Xenon, but not its kernel, GPU or
timing. No video or sound; files live in memory, and those the program must find are given with --file.

    run.py --xsdk DIR --toolchain DIR [--timeout S] PROGRAM.elf [ARGUMENTS...]"""
import argparse
import os
import pathlib
import re
import struct
import subprocess
import sys
import tempfile
import threading

HERE = pathlib.Path(__file__).resolve().parent
IMAGE = 0x82000000


def main() -> int:
    p = argparse.ArgumentParser()
    p.add_argument("--xsdk", required=True, type=pathlib.Path)
    p.add_argument("--toolchain", required=True, type=pathlib.Path)
    p.add_argument("--timeout", type=float, default=300)
    p.add_argument("--file", action="append", default=[], type=pathlib.Path, help="a file it finds by this name")
    p.add_argument("--icount", action="store_true", help="time is counted in instructions: 2 ns each")
    p.add_argument("program", type=pathlib.Path)
    p.add_argument("arguments", nargs=argparse.REMAINDER)
    a = p.parse_args()
    tool = str(a.toolchain / "bin" / "powerpc-xsdk-elf-")

    with tempfile.TemporaryDirectory(prefix="p3xenon-") as tmp:
        out = pathlib.Path(tmp)

        def run(*cmd):
            return subprocess.run([str(c) for c in cmd], check=True, capture_output=True, text=True).stdout

        # The kernel, at the bottom of memory.
        run(tool + "gcc", "-mcpu=cell", "-O2", "-w", "-ffreestanding", "-nostdlib", "-Wl,-Ttext=0,-e,_start", "-I", a.xsdk / "include",
            HERE / "start.S", HERE / "kernel.c", "-lc", "-lgcc", "-o", out / "kernel.elf")
        symbols = {n: int(v, 16) for v, _, n in (l.split() for l in run(tool + "nm", "--defined-only", out / "kernel.elf").splitlines())}
        run(tool + "objcopy", "-O", "binary", out / "kernel.elf", out / "kernel.bin")
        kernel = bytearray((out / "kernel.bin").read_bytes())

        # The program, its imports pointed at the kernel's functions.
        run(tool + "objcopy", "-O", "binary", "--dump-section", f".xsdk.imports={out / 'imports'}", a.program, out / "image.bin")
        image = bytearray((out / "image.bin").read_bytes())
        headers = run(tool + "readelf", "-hl", a.program)
        first = min(int(m, 16) for m in re.findall(r"LOAD\s+0x\w+\s+0x(\w+)", headers))
        entry = int(re.search(r"Entry point address:\s+0x(\w+)", headers)[1], 16)
        sections = run(tool + "readelf", "-SW", a.program)
        base = min(int(m, 16) for m in re.findall(r"\s(?:PROGBITS|INIT_ARRAY)\s+(8\w{7})\s", sections))
        assert first >= IMAGE
        names = {}
        for line in (a.xsdk / "imports" / "imports.txt").read_text().splitlines():
            f = line.split()
            if len(f) >= 3 and f[1].startswith("0x"):
                names[f[0], int(f[1], 16)] = f[2]
        records = (out / "imports").read_bytes()
        table = []
        for slot, thunk, ordinal, _, library in struct.iter_unpack(">IIII16s", records):
            name = names[library.rstrip(b"\0").decode(), ordinal]
            target = symbols.get("k_" + name)
            if thunk:
                # A missing one loads its place in the table instead.
                value = target if target is not None else len(table)
                words = struct.pack(">II", 0x3D600000 | value >> 16, 0x616B0000 | value & 0xFFFF)
                image[thunk - base:thunk - base + 8] = words
                if target is None:
                    k = symbols["k_missing"]
                    image[thunk - base + 8:thunk - base + 16] = struct.pack(">II", 0x48000002 | k, 0x60000000)  # ba
            if slot:
                image[slot - base:slot - base + 4] = struct.pack(">I", target or 0)
            table.append(name)
        (out / "image.bin").write_bytes(image)

        def poke(symbol, data):
            kernel[symbols[symbol]:symbols[symbol] + len(data)] = data

        poke("k_entry", struct.pack(">I", entry))
        poke("k_ExLoadedCommandLine", " ".join(f'"{x}"' for x in ["test.xex", *a.arguments]).encode() + b"\0")
        given = []
        for i, path in enumerate(a.file):  # FILE_BASE, FILE_SPACE and File in kernel.c
            at = symbols["k_files"] + i * 264
            kernel[at:at + 264] = struct.pack(">256sII", path.name.encode(), path.stat().st_size, 2)
            given += ["-device", f"loader,file={path},addr={0x08000000 + i * 0x03C00000:#x},force-raw=on"]
        (out / "kernel.bin").write_bytes(kernel)

        q = subprocess.Popen(["qemu-system-ppc64", "-M", "pseries,cap-cfpc=broken,cap-sbbc=broken,cap-ibs=broken", "-cpu", "power8", "-m", "3G",
                              *(["-icount", "shift=1"] if a.icount else []), "-nographic", "-nodefaults", "-serial", "stdio", "-monitor", "none", "-bios", str(out / "kernel.bin"),
                              "-device", f"loader,file={out / 'image.bin'},addr={base:#x},force-raw=on", *given],
                             stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=sys.stderr)
        late = threading.Timer(a.timeout, q.kill)
        late.start()
        status = 1
        try:
            said = None
            for line in q.stdout:
                line = line.replace(b"\r", b"")
                if m := re.match(rb"exit: status (\d+)$", line.strip()):
                    said = int(m[1])  # xsdk logs it, then hands over to the dashboard without it
                if line.startswith(b"@@exit "):
                    status = min(int(line.split()[1], 16), 255) or said or 0
                    break
                if line.startswith(b"@@no import: "):
                    index = int(line.split()[2], 16)
                    line = line.rstrip() + b" " + table[index].encode() + b"\n"
                sys.stdout.buffer.write(line)
        finally:
            late.cancel()
            q.kill()
            q.wait()
            sys.stdout.flush()
        return status


if __name__ == "__main__":
    sys.exit(main())
