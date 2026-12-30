#!/usr/bin/env python3
"""The whole way from a PlayStation 2 program to the port, with a small program in the game's place (program.c, program.S):
what it computes on the port, on this machine and on a PowerPC, against the same C compiled for this machine.

    python3 whole_way.py --p3fes360 DIR --p3 <P3FES-Decompilation> --work DIR [--ppc]

Needs gcc-mipsel-linux-gnu; --ppc also g++-powerpc-linux-gnu and qemu-user."""
import argparse
import hashlib
import json
import pathlib
import re
import struct
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parent / "tools")]
from disc import image  # noqa: E402
from program import Elf  # noqa: E402

LAYOUT = """ENTRY(_start)
SECTIONS {
  . = 0x100000;
  .text : { *(.text .text.*) }
  . = ALIGN(16);
  .data : { *(.rodata .rodata.*) *(.data .data.*) }
  . = ALIGN(16);
  _gp = . + 0x7ff0;
  .bss : { *(.sdata .sbss .bss .bss.* COMMON) }
  /DISCARD/ : { *(.reginfo .MIPS.abiflags .pdr .comment .note.* .gnu.attributes .eh_frame) }
}
"""


def run(*command, **more) -> str:
    done = subprocess.run([str(c) for c in command], capture_output=True, text=True, **more)
    if done.returncode:
        raise SystemExit(f"{' '.join(map(str, command))}\n{done.stdout[-6000:]}{done.stderr[-6000:]}")
    return done.stdout


def make_program(work: pathlib.Path) -> tuple[pathlib.Path, dict[str, int]]:
    """The program, and a stand-in for the P4 decomp beside it. Gives its symbols too."""
    elf = work / "SLUS_217.82"
    (work / "layout.ld").write_text(LAYOUT)
    run("mipsel-linux-gnu-gcc", "-march=r5900", "-mabi=32", "-mno-abicalls", "-fno-pic", "-G0", "-O2", "-ffreestanding", "-nostdlib", "-static", "-fno-tree-vectorize",
        "-msingle-float", "-mhard-float", "-fno-builtin", "-Wl,--build-id=none", "-Wl,-T," + str(work / "layout.ld"), HERE / "program.S", HERE / "program.c", "-o", elf)
    symbols, functions = {}, []
    for line in run("mipsel-linux-gnu-readelf", "-sW", elf).splitlines():
        if m := re.match(r"\s*\d+: ([0-9a-f]+)\s+(\d+) (\w+)\s+\w+\s+\w+\s+(\S+) (\S+)$", line):
            symbols[m[5]] = int(m[1], 16)
            if m[3] == "FUNC":
                functions.append((int(m[1], 16), m[5]))
    functions.sort()
    text_end = min(v for n, v in symbols.items() if n in ("table_a",))
    ends = [va for va, _ in functions[1:]] + [functions[-1][0] + 4096]
    windows = {}
    last = Elf(elf.read_bytes()).segments[0]
    for (va, _), end in zip(functions, ends):
        windows[f"{va:08x}"] = min(end, last[1], text_end) - va
    decomp = work / "p4"
    (decomp / "config").mkdir(parents=True, exist_ok=True)
    (decomp / "tools").mkdir(exist_ok=True)
    (decomp / "config/target.json").write_text(json.dumps({"elf": {"sha1": hashlib.sha1(elf.read_bytes()).hexdigest(), "gp": hex(symbols["_gp"])}}))
    (decomp / "tools/slus21782_functions.json").write_text(json.dumps({"windows": windows}))
    (decomp / "config/symbol_addrs.txt").write_text("// names\n" + "".join(f"{n} = 0x{va:08X}; // type:func\n" for va, n in functions))
    return elf, symbols


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--p3fes360", type=pathlib.Path, required=True)
    ap.add_argument("--p3", type=pathlib.Path, required=True)
    ap.add_argument("--work", type=pathlib.Path, required=True)
    ap.add_argument("--ppc", action="store_true")
    a = ap.parse_args()
    work = a.work.resolve()
    work.mkdir(parents=True, exist_ok=True)

    (work / "native.c").write_text(f'#include "{HERE / "program.c"}"\n#include <stdio.h>\n'
                                   'int main(void) { u32 n = test_main(), k; for (k = 0; k < n; ++k) printf("%u\\n", results[k]); return 0; }\n')
    run("gcc", "-O1", "-ffp-contract=off", work / "native.c", "-o", work / "native")
    want = [int(v) for v in run(work / "native").split()]

    elf, symbols = make_program(work)
    print(run(sys.executable, "-I", HERE.parent / "tools/recompile.py", "--elf", elf, "--p3fes360", a.p3fes360, "--p3", a.p3, "--p4", work / "p4", "--out", work), end="")
    report = (work / "program/report.txt").read_text()
    for line in ("1 of them found here", f"  found: {symbols['hidden']:08x}", "3 bounds checked, 1 masked", "other indirect jumps: 1\n",
                 "instructions the recompiler does not know: 0", "jumps to no function: 0"):
        assert line in report, f"{line!r} is not in the report:\n{report}"
    assert len(json.loads((work / "vu1/census.json").read_text())) == 1, "the VU1 program was not found"

    disc = work / "disc.iso"
    disc.write_bytes(image({"SYSTEM.CNF": b"BOOT2 = cdrom0:\\SLUS_217.82;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n", "SLUS_217.82": elf.read_bytes()}))
    for name, options, before in [("x86", [], [])] + ([("ppc", ["-DCMAKE_TOOLCHAIN_FILE=" + str(work / "src/cmake/ppc-linux.cmake")], ["qemu-ppc", "-L", "/usr/powerpc-linux-gnu"])] if a.ppc else []):
        build = work / name
        run("cmake", "-S", work / "src", "-B", build, "-G", "Ninja", f"-DP3FES_DECOMP={a.p3.resolve()}", f"-DP4_PROGRAM={work / 'program'}",
            f"-DP3FES_VU1_DUMPS={work / 'vu1'}", *options)
        run("ninja", "-C", build, "p4boot")
        said = run(*before, build / "p4boot", "--disc", disc, "--vblanks", "4", "--out", work / f"{name}-out", "--quiet")
        ram = (work / f"{name}-out/eeMemory.bin").read_bytes()
        count = struct.unpack_from("<I", ram, symbols["finished"])[0]
        got = list(struct.unpack_from(f"<{len(want)}I", ram, symbols["results"]))
        assert count == len(want) and got == want, f"{name}: {count} results\n got {got}\nwant {want}\n{said}"
        print(f"{name}: {count} results as they should be")


if __name__ == "__main__":
    main()
