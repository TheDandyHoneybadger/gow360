#!/usr/bin/env python3
"""Builds the big-endian source tree from your own checkout of P3FES-Decompilation.

Nothing of the decomp is kept in this repository. This writes adapted copies of the few files that mix guest bytes and
host values into --out, which goes first on the include path; every other file is used where it is. An edit that no
longer matches stops the script: a silent miss would be a wrong byte order at run time.
"""
import argparse
import pathlib
import re
import shutil

TESTED = "78bb577"
HERE = pathlib.Path(__file__).resolve().parent


def sub(text, pattern, repl, count, name):
    text, n = re.subn(pattern, repl, text, flags=re.S)
    if n != count:
        raise SystemExit(f"{name}: expected {count} matches of {pattern!r}, found {n} (tested with {TESTED})")
    return text


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--decomp", type=pathlib.Path, required=True)
    ap.add_argument("--out", type=pathlib.Path, required=True)
    a = ap.parse_args()
    out = a.out
    (out / "p3fes/ee").mkdir(parents=True, exist_ok=True)

    def load(rel):
        return (a.decomp / rel).read_text(encoding="utf-8")

    def save(rel, text):
        dst = out / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        if not dst.exists() or dst.read_text(encoding="utf-8") != text:
            dst.write_text(text, encoding="utf-8")

    guest = "::p3fes::guest_copy("
    shutil.copyfile(HERE / "overlay/p3fes/ee_types.h", out / "p3fes/ee_types.h")

    # EEMemory::read / write: values in guest order.
    name = "runtime/include/p3fes/ee_memory.h"
    save("p3fes/ee_memory.h", sub(load(name), r"std::memcpy\(", guest, 4, name))

    # The adapter's inline and out-of-line loads and stores.
    name = "recomp/include/p3fes_recomp_rt_inline.h"
    save("p3fes_recomp_rt_inline.h", sub(load(name), r"std::memcpy\(", guest, 9, name))
    name = "recomp/include/p3fes_recomp_rt.h"  # includes the inline header by quotes, so it has to sit beside it
    save("p3fes_recomp_rt.h", load(name))
    name = "runtime/rt/rt_mem.cpp"
    save("rt/rt_mem.cpp", sub(load(name), r"std::memcpy\(", guest, 2, name))

    # MMI: the scalar path only, and QFSRV's byte buffer in guest order.
    name = "runtime/include/p3fes/ee/mmi.h"
    t = sub(load(name), r"std::memcpy\(", guest, 3, name)
    t = sub(t, r"#include <emmintrin\.h>\n", "", 1, name)
    t = sub(t, r"namespace sse2 \{.*?\} // namespace sse2\n", "namespace sse2 { using namespace scalar; }\n", 1, name)
    save("p3fes/ee/mmi.h", t)

    # Two tests compute their expected values with the host's memcpy, i.e. for a little-endian host.
    name = "tests/ee/test_core.cpp"
    save("tests/test_core.cpp", sub(load(name), r"std::memcpy\(", guest, 14, name))
    name = "tests/rt/test_rt_mem.cpp"
    save("tests/test_rt_mem.cpp", sub(load(name), r"std::memcpy\(&expect", guest + "&expect", 2, name))
    print(f"prepared {out}")


if __name__ == "__main__":
    main()
