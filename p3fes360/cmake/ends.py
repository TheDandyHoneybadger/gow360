"""Run by GCC in place of each of its programs (-wrapper python3,ends.py): has a word of zeros follow every function.

Xenia finds a function's end by reading on from its beginning. A jump forward at a function's end, to another function, it
takes for one inside, and translates everything in between as well: a VU1 program's blocks, which go on to one another that
way, came to megabytes and seconds each, on the first use. At a word of zeros it stops. The console never gets there.
"""
import re
import subprocess
import sys
from pathlib import Path

command = sys.argv[1:]
if Path(command[0]).stem.split("-")[-1] == "as":
    for name in command[1:]:
        if not name.endswith(".s") or not Path(name).is_file():
            continue
        file = Path(name)
        text = file.read_text(encoding="utf-8", errors="surrogateescape")
        functions = set(re.findall(r"^\t\.type\t(\S+), ?@function$", text, re.M))
        file.write_text(re.sub(r"^\t\.size\t(\S+), ?\.-\1$", lambda m: ("\t.long\t0\n" if m[1] in functions else "") + m[0], text, flags=re.M),
                        encoding="utf-8", errors="surrogateescape")
sys.exit(subprocess.run(command).returncode)
