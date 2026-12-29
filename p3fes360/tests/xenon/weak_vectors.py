#!/usr/bin/env python3
"""Finds shared (weak) functions that use v14 to v31 or r14 to r30 in the objects of the compiled VU1 programs.

Those files are compiled to lose these registers. A weak function in them may be the copy the linker takes for the whole
program, and a caller elsewhere expects them kept. Usage: weak_vectors.py OBJDUMP NM OBJECT...
"""
import re
import subprocess
import sys


def run(*args):
    return subprocess.run(args, check=True, capture_output=True, text=True).stdout


objdump, nm, objects = sys.argv[1], sys.argv[2], sys.argv[3:]
bad, seen, uses = set(), set(), 0
for obj in objects:
    weak = {line.split()[-1] for line in run(nm, obj).splitlines() if re.search(r" [Ww] ", line)}
    name = ""
    for line in run(objdump, "-d", obj).splitlines():
        if m := re.match(r"[0-9a-f]+ <(.*)>:$", line):
            name = m[1]
            if name in weak:
                seen.add(name)
        elif re.search(r"\t\S+ +.*\b(v(1[4-9]|2\d|3[01])|r(1[4-9]|2\d|30))\b", line):
            uses += 1
            if name in weak:
                bad.add(name)
print(f"{len(objects)} objects, {len(seen)} weak functions, {uses} uses of v14 to v31 and r14 to r30")
for name in sorted(bad):
    print("weak, and loses registers it must keep:", name)
sys.exit(bool(bad) or not objects)
