"""Run by GCC in place of each of its programs (-wrapper python3,ends.py): has a word of zeros follow every function.

Xenia finds a function's end by reading on from its beginning. A jump forward at a function's end, to another function, it
takes for one inside, and translates everything in between as well: a VU1 program's blocks, which go on to one another that
way, came to megabytes and seconds each, on the first use. At a word of zeros it stops. The console never gets there.

Xenia also translates each function when it first runs, on the thread that wants it: for the game's, up to 29 ms for one,
and hundreds are new at a change of scene. So those that take the game's context alone (`void f(EEContext&)`) and are not
small return at once when that is null, and are listed in a section, for a thread that has nothing else to do to call them
so beforehand (compat/vu1/ahead.cpp). Not smaller ones, which hold the game up for less than half a millisecond each: what
Xenia translates it keeps in 256 MB, never lets go of, and when they are full it crashes.
"""
import re
import subprocess
import sys
from pathlib import Path

SMALL = 512  # instructions


def callable_ahead(text: str) -> str:
    listed = []
    weak = set(re.findall(r"^\t\.weak\t(\S+)$", text, re.M))

    def guard(m):
        name, body = m[1], m[2]
        size = len(re.findall(r"^\t[a-z]", body, re.M))
        # The two instructions change condition register 0, which GCC may know a function to leave alone: only where it doesn't.
        if name in weak or size < SMALL or not re.search(r"^\tcmp[a-z]+ (0,)?\d+,-?\w+$", body, re.M):
            return m[0]
        listed.append((name, size))
        return f"{name}:\n\tcmplwi 0,3,0\n\tbeqlr 0\n{body}\t.size\t{name},"

    text = re.sub(r"^(_Z\w*E(?:RNS_9EEContextE|RN5p3fes9EEContextE)):\n(.*?)\t\.size\t\1,", guard, text, flags=re.M | re.S)
    if listed:
        text += '\t.section\tp3fes_ahead,"a",@progbits\n\t.align 2\n' + "".join(f"\t.long\t{name}\n\t.long\t{size}\n" for name, size in listed)
    return text


command = sys.argv[1:]
if Path(command[0]).stem.split("-")[-1] == "as":
    for name in command[1:]:
        if not name.endswith(".s") or not Path(name).is_file():
            continue
        file = Path(name)
        text = file.read_text(encoding="utf-8", errors="surrogateescape")
        text = callable_ahead(text)
        functions = set(re.findall(r"^\t\.type\t(\S+), ?@function$", text, re.M))
        file.write_text(re.sub(r"^\t\.size\t(\S+), ?\.-\1$", lambda m: ("\t.long\t0\n" if m[1] in functions else "") + m[0], text, flags=re.M),
                        encoding="utf-8", errors="surrogateescape")
sys.exit(subprocess.run(command).returncode)
