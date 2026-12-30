#!/usr/bin/env python3
"""What the recompiler has to know of Persona 4's program beside its bytes: where each function is, what of the code is
data, and where each `switch` can go. The Persona 3 FES decomp has that from IDA; here it comes from the program itself and
the list of functions of Raikaru/Persona4-Decompilation.

    python3 -I program.py --elf SLUS_217.82 --decomp <checkout> --recomp <p3fes_recomp> --out DIR

DIR receives functions.json, function_chunks.txt and jumptables.json, in the form p3fes_recomp reads, and report.txt."""
import argparse
import bisect
import collections
import hashlib
import json
import pathlib
import re
import struct
import subprocess

SHA1 = "4eeec0360cf2715535d9f7e52eb69d786fb0158c"  # the USA disc's SLUS_217.82 (config/target.json of the decomp)
REGS = ("$zero $at $v0 $v1 $a0 $a1 $a2 $a3 $t0 $t1 $t2 $t3 $t4 $t5 $t6 $t7 "
        "$s0 $s1 $s2 $s3 $s4 $s5 $s6 $s7 $t8 $t9 $k0 $k1 $gp $sp $fp $ra").split()
LOST_IN_CALLS = {*range(1, 16), 24, 25, 31}
MOST_CASES = 4096


def signed(v: int) -> int:
    return v - 0x10000 if v & 0x8000 else v


class Elf:
    def __init__(self, data: bytes):
        if data[:6] != b"\x7fELF\x01\x01" or struct.unpack_from("<H", data, 18)[0] != 8:
            raise SystemExit("não é um programa de PlayStation 2")
        self.entry, at = struct.unpack_from("<II", data, 24)
        step, count = struct.unpack_from("<HH", data, 42)
        self.segments = []
        for k in range(count):
            kind, offset, va, _, size = struct.unpack_from("<5I", data, at + k * step)
            if kind == 1 and size:
                size &= ~3
                self.segments.append((va, va + size, struct.unpack_from(f"<{size // 4}I", data, offset)))

    def word(self, va: int):
        for lo, hi, words in self.segments:
            if lo <= va < hi and not va & 3:
                return words[(va - lo) >> 2]
        return None


# Control flow, all this file needs to know of an instruction's meaning before it looks at a switch.
def flow(w: int, pc: int):
    """(kind, target) of an instruction that goes elsewhere, or None. Kinds: branch, always, call, jump, reg, callreg, return, end."""
    op, rs, rt = w >> 26, w >> 21 & 31, w >> 16 & 31
    near = (pc + 4 + (signed(w & 0xFFFF) << 2)) & 0xFFFFFFFF
    if op == 0:
        if w & 63 == 8:
            return ("return", None) if rs == 31 else ("reg", None)
        return ("callreg", None) if w & 63 == 9 else None
    if op == 1:
        if rt in (0, 1, 2, 3):
            return ("always" if rt == 1 and rs == 0 else "branch"), near
        return ("branch", near) if rt in (16, 17, 18, 19) else None
    if op in (2, 3):
        return ("jump" if op == 2 else "call"), (pc + 4 & 0xF0000000) | (w & 0x03FFFFFF) << 2
    if op in (4, 20) and rs == rt:
        return "always", near
    if op in (4, 5, 6, 7, 20, 21, 22, 23):
        return "branch", near
    if op in (16, 17, 18) and rs == 8:
        return "branch", near
    return ("end", None) if w == 0x42000018 else None  # eret


def written(w: int):
    """The general register an instruction sets, or None."""
    op, rs, rt, rd = w >> 26, w >> 21 & 31, w >> 16 & 31, w >> 11 & 31
    if op == 0:
        f = w & 63
        return None if f in (8, 12, 13, 15, 17, 19, 41) or 48 <= f <= 55 else rd or None
    if op == 28:
        return rd or None
    if 8 <= op <= 15 or op in (24, 25, 26, 27, 30, 55) or 32 <= op <= 39:
        return rt or None
    if op in (16, 17, 18) and rs in (0, 1, 2):
        return rt or None
    return 31 if op == 3 else None


class Program:
    def __init__(self, elf: Elf, windows: dict[int, int], invalid: set[int], gp: int):
        self.elf, self.invalid, self.gp = elf, invalid, gp
        self.starts = sorted(windows)
        self.ends = {va: va + size for va, size in windows.items()}
        self.reached: set[int] = set()
        self.bad: set[int] = set()       # reached, but no instruction the recompiler knows
        self.tables: dict[int, dict] = {}
        self.no_table: dict[int, str] = {}  # indirect jumps that are no switch, and why
        self.found: list[int] = []       # functions the list does not have
        self.outside: set[tuple[int, int]] = set()

    def owner(self, va: int):
        k = bisect.bisect_right(self.starts, va) - 1
        return self.starts[k] if k >= 0 and va < self.ends[self.starts[k]] else None

    def walk(self, roots):
        todo = list(roots)
        while todo:
            pc = todo.pop()
            while pc not in self.reached:
                if self.owner(pc) is None:
                    break
                w = self.elf.word(pc)
                self.reached.add(pc)
                if w is None or pc in self.invalid:
                    self.bad.add(pc)
                    break
                go = flow(w, pc)
                if not go:
                    pc += 4
                    continue
                kind, target = go
                if kind == "end":
                    break
                self.reached.add(pc + 4)
                if pc + 4 in self.invalid:
                    self.bad.add(pc + 4)
                if target is not None:
                    if self.owner(target) is None:
                        self.outside.add((pc, target))
                    todo.append(target)
                if kind == "reg":
                    todo += self.switch(pc, w >> 21 & 31)
                if kind not in ("branch", "call", "callreg"):
                    break
                pc += 8

    # The value of a register before `pc`: a number plus multiples of what is not known, each named so that the same
    # thing read twice has the same name.
    def value(self, reg: int, pc: int, depth: int = 0):
        unknown = lambda *name: (0, ((name, 1),))
        if reg == 0:
            return 0, ()
        if reg == 28:
            return self.gp, ()
        first = self.owner(pc)
        at = pc - 4
        while first is not None and at >= first and depth < 24:
            w = self.elf.word(at)
            if reg in LOST_IN_CALLS and (go := flow(w, at)) and go[0] in ("call", "callreg"):
                return unknown("call", at, reg)
            if written(w) != reg:
                at -= 4
                continue
            op, rs, rt, imm = w >> 26, w >> 21 & 31, w >> 16 & 31, w & 0xFFFF
            of = lambda r: self.value(r, at, depth + 1)
            if op == 15:
                return imm << 16, ()
            if op in (9, 25):
                return add(of(rs), (signed(imm), ()))
            if op == 13 and not (v := of(rs))[1]:
                return v[0] | imm, ()
            if op == 0 and w & 63 in (33, 45):
                return add(of(rs), of(rt))
            if op == 0 and w & 63 == 37 and 0 in (rs, rt):
                return of(rs or rt)
            if op == 0 and w & 63 in (0, 56):
                times = 1 << (w >> 6 & 31)
                n, names = of(rt)
                if times <= 16:
                    return n * times, tuple((name, k * times) for name, k in names)
            if op == 12:
                return unknown("and", imm, of(rs))
            if 32 <= op <= 39 or op == 55:
                return unknown("load", op, add(of(rs), (signed(imm), ())))
            return unknown("set", at)
        return unknown("given", first, reg)

    def switch(self, pc: int, reg: int):
        """Where `jr reg` at `pc` can go, when it takes its target from a table."""
        def no(why):
            self.no_table[pc] = why
            return []

        first, at = self.owner(pc), pc - 4
        while at >= first and written(self.elf.word(at)) != reg:
            at -= 4
        w = self.elf.word(at) if at >= first else 0
        if w >> 26 not in (35, 39):
            return no("the target is not read from memory just before")
        n, names = add(self.value(w >> 21 & 31, at), (signed(w & 0xFFFF), ()))
        if len(names) != 1 or names[0][1] != 4:
            return no("a pointer to a function" if not names or names[0][1] == 1 else "not a table of words")
        index = names[0][0]
        base, count, how = n & 0xFFFFFFFF, None, "read to its end"
        look = pc - 4
        while look >= first and count is None:
            t = self.elf.word(look)
            op, rs, rt = t >> 26, t >> 21 & 31, t >> 16 & 31
            most = signed(t & 0xFFFF) if op in (10, 11) else None
            if op == 0 and t & 63 in (42, 43) and not (v := self.value(rt, look))[1]:
                most = v[0]
            if most is not None and 0 < most <= MOST_CASES:
                shift, seen = self.value(rs, look)
                if seen == ((index, 1),):
                    base, count, how = (n - 4 * shift) & 0xFFFFFFFF, most, "bounds checked"
            look -= 4
        if count is None and index[0] == "and" and index[1] < MOST_CASES:
            count, how = index[1] + 1, "masked"
        limit = MOST_CASES if count is None else count
        targets = []
        for k in range(limit):
            t = self.elf.word(base + 4 * k)
            good = t is not None and not t & 3 and self.owner(t) is not None and (count is not None or first <= t < self.ends[first])
            if not good:
                break
            targets.append(t)
        if count is not None and len(targets) != count:
            return no(f"its table at {base:08x} has {count} cases, but number {len(targets)} is no code")
        if len(targets) < (1 if count else 2):
            return no(f"no table at {base:08x}")
        self.tables[pc] = {"base": base, "reg": reg, "targets": targets, "how": how}
        self.no_table.pop(pc, None)
        return targets

    # Functions the list leaves inside another's window: code nothing reaches, right behind the end of other code, whose
    # address the program has somewhere.
    def hidden(self):
        pointers = {w for lo, hi, words in self.elf.segments for w in words if w and not w & 3 and self.owner(w) is not None}
        for pc in sorted(self.reached):
            w = self.elf.word(pc)
            if w is not None and w >> 26 in (9, 25) and w >> 21 & 31 != 28:
                n, names = self.value(w >> 21 & 31, pc, 20)
                if not names and n:
                    pointers.add(n + signed(w & 0xFFFF) & 0xFFFFFFFF)
        new = []
        for va in sorted(pointers):
            if va & 3 or va in self.reached or va in self.invalid or self.owner(va) in (None, va) or not self.elf.word(va):
                continue
            before = va - 4
            while self.elf.word(before) == 0 and before not in self.reached:
                before -= 4
            go = flow(self.elf.word(before - 4) or 0, before - 4)
            if before in self.reached and go and go[0] in ("return", "always", "jump", "reg", "end"):
                new.append(va)
        for va in new:
            first = self.owner(va)
            self.ends[va], self.ends[first] = self.ends[first], va
            bisect.insort(self.starts, va)
        self.found += new
        return new


def add(a, b):
    names = collections.Counter(dict(a[1]))
    for name, k in b[1]:
        names[name] += k
    return a[0] + b[0], tuple(sorted(((name, k) for name, k in names.items() if k), key=repr))


def write_lists(out: pathlib.Path, p: Program, names: dict[int, str]) -> None:
    label = lambda va: re.sub(r"\W", "_", names.get(va, f"func_{va:08x}"))
    (out / "functions.json").write_text(json.dumps([{"a": hex(va), "s": p.ends[va] - va, "n": label(va)} for va in p.starts]))
    lines = []
    for va in p.starts:
        data = [f"{pc:x}:4" for pc in range(va, p.ends[va], 4) if pc not in p.reached and p.elf.word(pc)]
        lines.append(f"{va:x} {label(va)} C {va:x}-{p.ends[va]:x}" + (" D " + " ".join(data) if data else ""))
    (out / "function_chunks.txt").write_text("\n".join(lines) + "\n")
    (out / "jumptables.json").write_text(json.dumps({
        "resolved": [{"jr_ea": hex(pc), "func_ea": hex(p.owner(pc)), "reg": REGS[t["reg"]], "table_ea": hex(t["base"]), "elem_size": 4,
                      "default_ea": None, "targets": [hex(v) for v in t["targets"]]} for pc, t in sorted(p.tables.items())],
        "unresolved": [{"jr_ea": hex(pc)} for pc in sorted(p.no_table)]}))


def report(p: Program, names: dict[int, str]) -> str:
    where = lambda pc: f"{pc:08x} in {names.get(p.owner(pc)) or f'{p.owner(pc):08x}'}"
    how = collections.Counter(t["how"] for t in p.tables.values())
    lines = [f"functions: {len(p.starts)}, {len(p.found)} of them found here",
             f"instructions reached: {len(p.reached)}",
             f"switches: {len(p.tables)} ({', '.join(f'{n} {what}' for what, n in how.most_common()) or 'none'})"]
    lines += [f"  found: {va:08x}" for va in p.found]
    lines += [f"  read to its end: {where(pc)}, {len(t['targets'])} cases at {t['base']:08x}" for pc, t in sorted(p.tables.items()) if t["how"] == "read to its end"]
    lines.append(f"other indirect jumps: {len(p.no_table)}")
    lines += [f"  {where(pc)}: {why}" for pc, why in sorted(p.no_table.items())]
    lines.append(f"instructions the recompiler does not know: {len(p.bad)}")
    lines += [f"  {where(pc)}: {p.elf.word(pc) or 0:08x}" for pc in sorted(p.bad)]
    lines.append(f"jumps to no function: {len(p.outside)}")
    lines += [f"  {where(pc)}: to {to:08x}" for pc, to in sorted(p.outside)]
    return "\n".join(lines) + "\n"


def analyse(elf: Elf, windows: dict[int, int], invalid: set[int], gp: int) -> Program:
    p = Program(elf, windows, invalid, gp)
    p.walk(p.starts)
    while new := p.hidden():
        p.walk(new)
    return p


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--elf", type=pathlib.Path, required=True)
    ap.add_argument("--decomp", type=pathlib.Path, required=True, help="checkout of Persona4-Decompilation, or a test's stand-in for it")
    ap.add_argument("--recomp", type=pathlib.Path, required=True)
    ap.add_argument("--out", type=pathlib.Path, required=True)
    a = ap.parse_args()
    data = a.elf.read_bytes()
    target = json.loads((a.decomp / "config/target.json").read_text())["elf"]
    if hashlib.sha1(data).hexdigest() != target["sha1"]:
        raise SystemExit(f"{a.elf}: não é o SLUS_217.82 original da versão americana")
    listed = json.loads((a.decomp / "tools/slus21782_functions.json").read_text())["windows"]
    windows = {int(va, 16): size for va, size in listed.items()}
    names = {int(m[2], 16): m[1] for m in re.finditer(r"^([^\s/]\S*) = (0x[0-9A-Fa-f]+);", (a.decomp / "config/symbol_addrs.txt").read_text(), re.M)}
    a.out.mkdir(parents=True, exist_ok=True)
    elf = Elf(data)

    # The recompiler's own decoder says what is an instruction: a second one here could disagree with it.
    everything = a.out / "all.json"
    everything.write_text(json.dumps([{"a": hex(va), "s": size, "n": "f"} for va, size in sorted(windows.items())]))
    dump = a.out / "decoded.txt"
    dump.unlink(missing_ok=True)
    ran = subprocess.run([a.recomp, "--elf", a.elf, "--functions", everything, "--dump-decode", dump], capture_output=True, text=True)
    if not dump.is_file():
        raise SystemExit(ran.stderr)
    with dump.open() as f:
        invalid = {int(line[:8], 16) for line in f if line.split()[2] == "<invalid>"}
    dump.unlink()
    everything.unlink()

    p = analyse(elf, windows, invalid, int(target["gp"], 16))
    write_lists(a.out, p, names)
    text = report(p, names)
    (a.out / "report.txt").write_text(text)
    print("\n".join(line for line in text.splitlines() if not line.startswith("  ")))


if __name__ == "__main__":
    main()
