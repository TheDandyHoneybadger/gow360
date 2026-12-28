#!/usr/bin/env python3
"""The GS's shaders as the console would run them, on xsdk's simulator of the Xenos's shader core, against the maths
host/gpu/model.cpp does for the same numbers. Usage: shaders.py <xsdk> <glslang>"""
import itertools
import pathlib
import random
import subprocess
import sys
import tempfile

XSDK, GLSLANG = pathlib.Path(sys.argv[1]), sys.argv[2]
HERE = pathlib.Path(__file__).resolve().parent.parent / "host/xenon/shaders"
sys.path.insert(0, str(XSDK / "xenos-toolchain"))
import xdis.simulate as simulate  # noqa: E402
import xsc.native as native  # noqa: E402
from xasm.program import XSDK_REGISTERS  # noqa: E402

TEXEL = 255 / 128


def build(name, work):
    out = pathlib.Path(work) / (name + ".spv")
    subprocess.run([GLSLANG, "-V", "-o", out, HERE / name], check=True, stdout=subprocess.DEVNULL)
    # As xsdk's build_shaders.py does it.
    blob, literals, _ = native.compile_spirv(out.read_bytes(), XSDK_REGISTERS.pixel, XSDK_REGISTERS.vertex, optimize=True)
    return blob, literals


def cut(v, lo=0.0, hi=1.0):
    return min(max(v, lo), hi)


def pixel(textured, k, color, stq, fog, texel):
    """What a pixel comes to: its colour or None, and where the texture was read."""
    uv, edge, mix, alphas, fogc, test, finish = k
    va, at = color[3] * TEXEL, None
    a, c = va, list(color[:3])
    if textured:
        at = [cut(stq[i] / stq[2] * uv[i] + uv[i + 2], edge[i], edge[i + 2]) for i in range(2)]
        ta = texel[3] * mix[2] + mix[3]
        c = [cut(texel[i] * (1 + (color[i] * TEXEL - 1) * mix[0]) + va * 128 / 255 * mix[1]) for i in range(3)]
        a = min(alphas[0] * ta * va + alphas[1] * ta + alphas[2] * va, TEXEL)
    if (a - test[0]) * (test[1] - a) * test[2] < 0:
        return None, at
    c = [fogc[i] + (c[i] - fogc[i]) * fog for i in range(3)]
    return [cut(v * (a * finish[0] + finish[1])) for v in c] + [cut(a * finish[2] + finish[3])], at


def main():
    r = random.Random(1)
    with tempfile.TemporaryDirectory() as work:
        programs = {name: build(name, work) for name in ("gs.vert", "gs.frag", "gs_plain.frag")}
    for name in ("gs.frag", "gs_plain.frag"):
        blob, literals = programs[name]
        killed = 0
        for case in range(3000):
            one = lambda: r.choice((0.0, 1.0))
            low = r.choice((-1.0, r.random() * 1.5))
            k = [[r.uniform(0.2, 2) for _ in range(2)] + [r.uniform(-0.5, 0.5) for _ in range(2)],
                 r.choice(([-1e6, -1e6, 1e6, 1e6], [0.1, 0.2, 0.7, 0.8])),
                 [one(), one(), r.choice((TEXEL, 1.0, 0.0)), r.choice((0.0, 0.5))], [one(), one(), one(), 0.0],
                 [r.random() for _ in range(3)] + [0.0], [low, r.choice((1000.0, low + 0.3)), r.choice((1.0, -1.0)), 0.0],
                 r.choice(([0.0, 1.0], [1.0, 0.0], [-1.0, 1.0])) + r.choice(([1.0, 0.0], [0.0, 1.0], [128.0, -127.0]))]
            color, texel = [r.random() for _ in range(4)], [r.random() for _ in range(4)]
            q = r.uniform(0.1, 5)
            stq, fog, read = [r.uniform(-1, 2) * q, r.uniform(-1, 2) * q, q], r.random(), []
            constants = dict(enumerate(k))
            constants.update({reg: list(v) for reg, v in literals})
            got = simulate.run(blob, {0: color, 1: stq + [fog]}, constants, texture_fetch=lambda slot, at: read.append(at) or texel)
            want, at = pixel(name == "gs.frag", k, color, stq, fog, texel)
            killed += got.killed
            values = None if got.killed else got.exports[0]
            near_edge = want is None or got.killed
            if (values is None) != (want is None):
                sys.exit(f"FAIL: {name} case {case}: {values}, not {want}")
            if not near_edge and any(abs(a - b) > 2e-3 for a, b in zip(values, want)):
                sys.exit(f"FAIL: {name} case {case}: {values}, not {want}")
            if at and any(abs(a - b) > 1e-4 for a, b in zip(read[0], at)):
                sys.exit(f"FAIL: {name} case {case}: read at {read}, not {at}")
        print(f"{name}: 3000 pixels as the model has them, {killed} of them dropped by the test")
    blob, literals = programs["gs.vert"]
    place, color, stq = [100.5, 200.25, 0.75, 0.5], [0.1, 0.2, 0.3, 0.4], [1.5, 2.5, 3.5, 0.0]
    constants = {0: [2 / 640, -2 / 448, -1.0, 1.0]}
    constants.update({reg: list(v) for reg, v in literals})
    want = {62: [100.5 * 2 / 640 - 1, 1 - 200.25 * 2 / 448, 0.75, 1.0], 0: color, 1: stq[:3] + [0.5]}
    # xsdk tells the program's fetches apart by their usages, the simulator by their order, which is the compiler's.
    runs = [simulate.run(blob, {0: [0.0] * 4}, constants, vertex_fetch=lambda n, fetch, index: order[n]).exports
            for order in itertools.permutations((place, color, stq))]
    if not any(all(abs(a - b) < 1e-6 for reg in want for a, b in zip(e[reg], want[reg])) for e in runs):
        sys.exit(f"FAIL: gs.vert: {runs}")
    print("gs.vert: the place, the colour, the texture's and the fog")


main()
