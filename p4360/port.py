#!/usr/bin/env python3
"""Makes the Persona 4 port's source tree out of the Persona 3 FES port's.

The console the game runs on is the same: the same machine, the same SDK, the same modules on its I/O processor. So all of
it comes from p3fes360 (and, through its prepare.py, from the P3FES decomp), with the edits below. What is Persona 4's own
is the game's code, which tools/recompile.py makes from your disc. An edit that no longer matches stops the script.

    python3 -I port.py --p3fes360 DIR --p3 <P3FES-Decompilation> --elf SLUS_217.82 --out DIR"""
import argparse
import hashlib
import pathlib
import re

KEPT = ("CMakeLists.txt", "prepare.py", "cmake", "compat", "host", "overlay", "tests", "runtime")
OWN = ("tools/buttons.py", "tools/mods.py")  # which the tests want; the rest of its tools is Persona 3's

DISPATCHED = """file(GLOB GAME CONFIGURE_DEPENDS ${P4_PROGRAM}/code/fn_*.cpp)
if(NOT GAME)
  message(FATAL_ERROR "set -DP4_PROGRAM=<what tools/recompile.py made>")
endif()
list(APPEND GAME ${P4_PROGRAM}/code/missing_stubs.cpp)
"""


class Tree:
    def __init__(self):
        self.files: dict[str, bytes] = {}

    def edit(self, name: str, *edits) -> None:
        """Each edit: what stands there, what comes in its place, and how often it stands there (once, if not said)."""
        text = self.files[name].decode()
        for old, new, *count in edits:
            want = count[0] if count else 1
            pattern = old if isinstance(old, re.Pattern) else re.compile(re.escape(old))
            text, n = pattern.subn(lambda m: new, text)
            if n != want:
                raise SystemExit(f"{name}: expected {want} of {pattern.pattern!r}, found {n}: is this another version of p3fes360?")
        self.files[name] = text.encode()

    def write(self, out: pathlib.Path) -> None:
        """Files that are the same stay untouched, so that only what changed is compiled again."""
        for old in [f for f in out.rglob("*") if f.is_file()]:
            if str(old.relative_to(out)) not in self.files:
                old.unlink()
        for name, data in self.files.items():
            to = out / name
            if not to.is_file() or to.read_bytes() != data:
                to.parent.mkdir(parents=True, exist_ok=True)
                to.write_bytes(data)


def tree(p3fes360: pathlib.Path, p3: pathlib.Path, sha256: str) -> Tree:
    t = Tree()
    for name in KEPT + OWN:
        top = p3fes360 / name
        for f in [top] if top.is_file() else sorted(top.rglob("*")):
            if f.is_file() and "__pycache__" not in f.parts:
                t.files[str(f.relative_to(p3fes360))] = f.read_bytes()
    if "host/machine.cpp" not in t.files:
        raise SystemExit(f"{p3fes360}: não é a pasta do port do Persona 3 FES")
    for f in sorted((p3 / "recomp/src").iterdir()):
        t.files[f"recomp/src/{f.name}"] = f.read_bytes()
    t.files["hle/disc_source.cpp"] = (p3 / "runtime/hle/disc_source.cpp").read_bytes()
    t.files["overlay/p3fes/hle/disc_source.h"] = (p3 / "runtime/include/p3fes/hle/disc_source.h").read_bytes()

    # Which program and which disc.
    t.edit("recomp/src/elf_image.h", (re.compile(r'(?<=kSlusSha256\[\] = ")[0-9a-f]{64}'), sha256))
    t.edit("recomp/src/elf_image.cpp", ("not the expected SLUS_216.21 (docs/INVENTORY.md)", "not the SLUS_217.82 the port was made from"))
    t.edit("overlay/p3fes/hle/disc_source.h", ('kExpectedBoot2 = "cdrom0:\\\\SLUS_216.21;1"', 'kExpectedBoot2 = "cdrom0:\\\\SLUS_217.82;1"'))
    t.edit("hle/disc_source.cpp", ("SLUS_216.21;1 (not Persona 3 FES NTSC-U; the port needs that disc)", "SLUS_217.82;1 (not Persona 4 NTSC-U; the port needs that disc)"))
    t.edit("host/machine.cpp",
           ("SLUS_216.21", "SLUS_217.82", 2),
           # A folder with the disc's files goes by a table of where Persona 3's lie.
           (re.compile(r"            auto d = hle::open_user_disc\(opt_\.disc\);\n.*?            disc_ = std::move\(d\)\.value\(\);\n", re.S),
            '            return opt_.disc + ": the disc has to be an image, not a folder";\n'),
           # The picture's shape is one number here too, at the same place from $gp: gAspectRatio in the P4 decomp, which
           # k_view.c and h_cdvd_inferred_00456e40.c make every camera's view from.
           ("(sub_1A4580 and\n    // kwlnSetupMainCameraViewport in the decomp)", "(gAspectRatio in the decomp)"),
           ("kAspect = 0x7CAD1C", "kAspect = 0x76111C"),
           # The memory card's messages are others, elsewhere.
           (re.compile(r"    if \(!wording::apply[^\n]*\n"), ""),
           ('#include "wording.h"\n', ""),
           # What the kernel hands the program as its own name, and where its code ends: there is some at 0x70C850 too.
           ("    hle::KernelOptions ko;\n", '    hle::KernelOptions ko;\n    ko.argv = {std::string("cdrom0:\\\\") + kProgram};\n    ko.code_end = 0x0070E140;\n'))
    t.edit("host/machine.h", ("SLUS_216.21", "SLUS_217.82"))

    t.edit("prepare.py", ('"p3fes/ee_types.h", "p3fes360/words.h"', '"p3fes/ee_types.h", "p3fes/hle/disc_source.h", "p3fes360/words.h"'))
    t.edit("CMakeLists.txt",
           ("${H}/disc_source.cpp", "hle/disc_source.cpp"),
           (re.compile(r"file\(GLOB_RECURSE GAME .*?\nendforeach\(\)\n", re.S), DISPATCHED),
           ("target_include_directories(p3_game PRIVATE ${D}/game/include)", "target_include_directories(p3_game PRIVATE ${P4_PROGRAM}/code)"),
           ("target_sources(p3_game PRIVATE ${BE}/game/dispatch.cpp)", "target_sources(p3_game PRIVATE ${P4_PROGRAM}/dispatch.cpp)"),
           ("${D}/recomp/src", "recomp/src", 2),
           ('set(P3FES_DECOMP "" CACHE', 'set(P4_PROGRAM "" CACHE PATH "what tools/recompile.py made")\nset(P3FES_DECOMP "" CACHE'),
           # Its tests are of Persona 3's disc.
           (re.compile(r"p3_lib_test\(disc_tests [^\n]*\n"), ""),
           ("p3_test(wording_test tests/wording.cpp)\n", ""),
           ("add_executable(p3fes EXCLUDE", "add_executable(persona4 EXCLUDE"),
           ("target_include_directories(p3fes PRIVATE", "target_include_directories(persona4 PRIVATE"),
           ("target_link_libraries(p3fes PRIVATE", "target_link_libraries(persona4 PRIVATE"),
           ("xsdk_add_shaders(p3fes ", "xsdk_add_shaders(persona4 "),
           ('xsdk_add_xex(p3fes TITLE_ID 0x50334645 NAME "Persona 3 FES")', 'xsdk_add_xex(persona4 TITLE_ID 0x50345053 NAME "Persona 4")'),
           ("list(APPEND PROGRAMS p3fes)", "list(APPEND PROGRAMS persona4)"),
           ("p3boot", "p4boot", 4))
    t.edit("host/boot.cpp", ("p3boot", "p4boot", t.files["host/boot.cpp"].count(b"p3boot")), ("SLUS_216.21", "SLUS_217.82"))
    for name in ("screen", "xenos"):  # named after the target
        t.edit(f"host/xenon/{name}.cpp", ('"p3fes_shaders.h"', '"persona4_shaders.h"'))
    main = "host/xenon/xenon_main.cpp"
    t.edit(main,
           (re.compile(r"\bp3fes(?=\.(iso|ps2|txt|log|tmp)\b)"), "persona4", len(re.findall(rb"\bp3fes(?=\.(?:iso|ps2|txt|log|tmp)\b)", t.files[main]))),
           ("Persona 3 FES", "Persona 4", 2),
           # Not by itself yet: what the game draws flat, its menus and dialogues, would come out wider.
           ("bool wide = true;  ", "bool wide = false; "))
    return t


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--p3fes360", type=pathlib.Path, required=True)
    ap.add_argument("--p3", type=pathlib.Path, required=True)
    ap.add_argument("--elf", type=pathlib.Path, required=True)
    ap.add_argument("--out", type=pathlib.Path, required=True)
    a = ap.parse_args()
    t = tree(a.p3fes360, a.p3, hashlib.sha256(a.elf.read_bytes()).hexdigest())
    t.write(a.out)


if __name__ == "__main__":
    main()
