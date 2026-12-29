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


def pixel(textured, k, color, stq, fog, texel, under=1.0, sign=1.0):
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
    if (under - 254.5 / 255) * sign < 0:
        return None, at
    c = [fogc[i] + (c[i] - fogc[i]) * fog for i in range(3)]
    return [cut(v * (a * finish[0] + finish[1])) for v in c] + [cut(a * finish[2] + finish[3])], at


def main():
    r = random.Random(1)
    drawing = ("gs.frag", "gs_plain.frag", "gs_over.frag", "gs_open.frag", "gs_plain_open.frag", "gs_usual.frag")
    with tempfile.TemporaryDirectory() as work:
        programs = {name: build(name, work) for name in ("gs.vert", "gs_over.vert", "gs_mean.frag") + drawing}
    for name in drawing:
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
            textured, under, sign = "plain" not in name, 1.0, 1.0
            if name in ("gs_open.frag", "gs_plain_open.frag", "gs_usual.frag"):  # for draws that ask nothing of a pixel
                k[5] = [-1.0, 1000.0, 1.0, 0.0]
            if name == "gs_usual.frag":
                k[1], k[2][:2], k[3][1] = [-1e6, -1e6, 1e6, 1e6], [1.0, 0.0], 0.0
            if name == "gs_over.frag":
                textured, under, sign = r.random() < 0.7, r.choice((0.0, 0.5, 254 / 255, 1.0)), r.choice((-1.0, 1.0))
                k[3][3], k[4][3] = sign, float(textured)
            place, reads = [r.random(), r.random()], []
            constants = dict(enumerate(k))
            constants.update({reg: list(v) for reg, v in literals})
            def fetch(slot, at):
                if slot == 1:
                    reads.append(at)
                    return [0.0, 0.0, 0.0, under]
                read.append(at)
                return texel
            got = simulate.run(blob, {0: color, 1: stq + [fog], 2: place + [0.0, 0.0]}, constants, texture_fetch=fetch)
            want, at = pixel(textured, k, color, stq, fog, texel, under, sign)
            if reads and any(abs(a - b) > 1e-6 for a, b in zip(reads[0], place)):
                sys.exit(f"FAIL: {name} case {case}: what is there read at {reads}, not {place}")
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
    blob, literals = programs["gs_mean.frag"]
    for case in range(1000):
        uv, edge = [r.uniform(0.2, 1) for _ in range(2)] + [r.uniform(0, 0.2) for _ in range(2)], [0.1, 0.15, 0.8, 0.9]
        apart, fogc, fog, place = [r.random() * 0.1 for _ in range(2)], [r.random() for _ in range(3)], r.random(), [r.random(), r.random()]
        constants = {0: uv, 1: edge, 4: fogc + [0.0], 5: apart + [0.0, 0.0]}
        constants.update({reg: list(v) for reg, v in literals})
        picture = lambda at: [at[0], at[1], at[0] * at[1], 0.3]
        got = simulate.run(blob, {0: [1.0] * 4, 1: place + [1.0, fog]}, constants, texture_fetch=lambda slot, at: picture(at)).exports[0]
        around = [picture([cut(place[i] * uv[i] + uv[i + 2] + way[i] * apart[i], edge[i], edge[i + 2]) for i in range(2)])
                  for way in itertools.product((-1, 1), repeat=2)]
        want = [cut((sum(p[i] for p in around) / 4 - fogc[i]) * fog + fogc[i]) for i in range(3)] + [1.0]
        if any(abs(a - b) > 1e-4 for a, b in zip(got, want)):
            sys.exit(f"FAIL: gs_mean.frag case {case}: {got}, not {want}")
    print("gs_mean.frag: the mean of four readings")
    for name in ("gs.vert", "gs_over.vert"):
        blob, literals = programs[name]
        place, color, stq = [100.5, 200.25, 0.75, 0.5], [0.1, 0.2, 0.3, 0.4], [1.5, 2.5, 3.5, 0.0]
        constants = {0: [2 / 640, -2 / 448, -1.0, 1.0], 1: [1 / 640, 1 / 448, 0.5 / 640, 0.5 / 448]}
        constants.update({reg: list(v) for reg, v in literals})
        want = {62: [100.5 * 2 / 640 - 1, 1 - 200.25 * 2 / 448, 0.75, 1.0], 0: color, 1: stq[:3] + [0.5]}
        if name == "gs_over.vert":
            want[2] = [101 / 640, 200.75 / 448]
        # xsdk tells the program's fetches apart by their usages, the simulator by their order, which is the compiler's.
        runs = [simulate.run(blob, {0: [0.0] * 4}, constants, vertex_fetch=lambda n, fetch, index: order[n]).exports
                for order in itertools.permutations((place, color, stq))]
        if not any(all(abs(a - b) < 1e-6 for reg in want for a, b in zip(e[reg], want[reg])) for e in runs):
            sys.exit(f"FAIL: {name}: {runs}")
        print(f"{name}: the place, the colour, the texture's and the fog")


main()
