"""tools/buttons.py on pictures and a font made here: the PlayStation's buttons become the pad's, and nothing else changes."""
import functools
import pathlib
import struct
import sys
import tempfile

HERE = pathlib.Path(__file__).parent
sys.path[:0] = [str(HERE), str(HERE.parent / "tools")]
import mods as disc_test  # tests/mods.py: a disc to put them in
del sys.modules["mods"]
sys.path.remove(str(HERE))
import buttons
import mods
import split_iso

HUES = {"circle": (230, 70, 80), "cross": (110, 150, 230), "square": (220, 120, 190), "triangle": (60, 190, 150)}
FACES = {"cross": (130, 215, 60), "circle": (220, 40, 40), "square": (70, 150, 240), "triangle": (240, 180, 60)}  # A, B, X and Y


def near(x: float, y: float, a: tuple, b: tuple) -> float:
    dx, dy = b[0] - a[0], b[1] - a[1]
    k = min(1, max(0, ((x - a[0]) * dx + (y - a[1]) * dy) / (dx * dx + dy * dy)))
    return ((x - a[0] - k * dx) ** 2 + (y - a[1] - k * dy) ** 2) ** .5


def drawn(name: str, x: float, y: float, w: float) -> bool:
    """Whether a symbol from -1 to 1 has ink there; its lines are w wide."""
    if name == "circle":
        return 1 - w <= (x * x + y * y) ** .5 <= 1
    e = 1 - w / 2
    corners = {"cross": [(-e, -e), (e, e)], "square": [(-e, -e), (e, -e), (e, e), (-e, e), (-e, -e)],
               "triangle": [(0, -e * .85), (e, e * .85), (-e, e * .85), (0, -e * .85)]}[name]
    lines = list(zip(corners, corners[1:])) + ([((-e, e), (e, -e))] if name == "cross" else [])
    return min(near(x, y, *line) for line in lines) <= w / 2


def button(name: str, n: int, disc: bool, colour: tuple | None = None) -> list[tuple]:
    out = []
    for y in range(n):
        for x in range(n):
            ink = body = 0
            for j in range(4):
                for i in range(4):
                    u, v = ((x + (i + .5) / 4) / n * 2 - 1), ((y + (j + .5) / 4) / n * 2 - 1)
                    body += u * u + v * v <= 1
                    ink += drawn(name, u / .58, v / .58, .3) if disc else drawn(name, u, v, .25)
            c = colour or HUES[name]
            if disc:
                out.append((*((p * ink + 30 * (16 - ink)) // 16 for p in c), body * 8))
            else:
                out.append((*c, ink * 8))
    return out


def shoulder(word: str, w: int, h: int) -> list[tuple]:
    """A letter and a digit on a grey button."""
    shapes = {"L": [(0, 0), (0, 1), (.8, 1)], "R": [(0, 1), (0, 0), (.6, 0), (.8, .25), (.6, .5), (0, .5), (.4, .5), (.8, 1)],
              "1": [(.1, .2), (.4, 0), (.4, 1)], "2": [(0, .25), (.2, 0), (.6, 0), (.8, .25), (0, 1), (.8, 1)]}
    out = []
    for y in range(h):
        for x in range(w):
            ink = 0
            for j in range(4):
                for i in range(4):
                    u, v = (x + (i + .5) / 4) / h, (y + (j + .5) / 4) / h
                    for letter, left in zip(word, (w / h / 2 - .48, w / h / 2 + .1)):
                        p = [(left + a * .45, .22 + b * .56) for a, b in shapes[letter]]
                        ink += min(near(u, v, *line) for line in zip(p, p[1:])) < .06
            out.append((*[80 + 10 * min(ink, 16)] * 3, 128))
    return out


def texture(w: int, h: int, things: list[tuple]) -> list[tuple]:
    """Pictures in a clear one: x, y, width, pixels."""
    px = [(0, 0, 0, 0)] * (w * h)
    for x0, y0, n, what in things:
        for k, p in enumerate(what):
            px[(y0 + k // n) * w + x0 + k % n] = p
    return px


def tmx(w: int, h: int, px: list[tuple], psm: int) -> bytes:
    """A texture file; its colours are made few enough, and those it doesn't use are free."""
    if psm == 0:
        palette, body = b"", b"".join(bytes(p) for p in px)
    else:
        n = 256 if psm == 0x13 else 16
        step = 16
        while len(colours := sorted({tuple(c // step * step for c in p) for p in px})) > n * 3 // 4:
            step += 8
        index = [colours.index(tuple(c // step * step for c in p)) for p in px]
        colours += [(0, 0, 0, 0)] * (n - len(colours))
        palette = b"".join(bytes(colours[i - i % 32 + (0, 2, 1, 3)[i % 32 // 8] * 8 + i % 8 if n == 256 else i]) for i in range(n))
        body = bytes(index) if n == 256 else bytes(a | b << 4 for a, b in zip(index[::2], index[1::2]))
    head = struct.pack("<HHI4sIBBHHBBBBHII28s", 2, 0, 64 + len(palette) + len(body), b"TMX0", 0, psm != 0, 0, w, h, psm, 0, 0, 0, 0xFF00, 0, 0, b"")
    return head + palette + body


def pixels(data: bytes) -> list[tuple]:
    w, h, psm = *struct.unpack_from("<HH", data, 18), data[22]
    if psm == 0:
        return [tuple(data[k:k + 4]) for k in range(64, 64 + 4 * w * h, 4)]
    n = 256 if psm == 0x13 else 16
    body = data[64 + 4 * n:]
    out = []
    for k in range(w * h):
        i = body[k] if n == 256 else body[k // 2] >> 4 * (k % 2) & 15
        if n == 256:
            i = i - i % 32 + (0, 2, 1, 3)[i % 32 // 8] * 8 + i % 8
        out.append(tuple(data[64 + 4 * i:68 + 4 * i]))
    return out


STROKES = {"A": [[(0, 1), (.5, 0), (1, 1)], [(.2, .65), (.8, .65)]], "C": [[(1, .15), (.7, 0), (.3, 0), (0, .3), (0, .7), (.3, 1), (.7, 1), (1, .85)]],
           "D": [[(0, 0), (.6, 0), (1, .3), (1, .7), (.6, 1), (0, 1), (0, 0)]], "H": [[(0, 0), (0, 1)], [(1, 0), (1, 1)], [(0, .5), (1, .5)]],
           "K": [[(0, 0), (0, 1)], [(1, 0), (0, .55), (1, 1)]], "R": [[(0, 1), (0, 0), (.7, 0), (1, .25), (.7, .5), (0, .5)], [(.5, .5), (1, 1)]],
           "S": [[(1, .15), (.7, 0), (.3, 0), (0, .25), (.3, .5), (.7, .5), (1, .75), (.7, 1), (.3, 1), (0, .85)]], "T": [[(0, 0), (1, 0)], [(.5, 0), (.5, 1)]],
           "U": [[(0, 0), (0, .75), (.3, 1), (.7, 1), (1, .75), (1, 0)]], "4": [[(.5, 0), (1, 1), (0, 1), (.5, 0)]]}


@functools.cache
def lettering(word: str, n: int, ink: tuple, disc: tuple | None, plate: tuple | None, line=1.7) -> tuple[int, list[tuple]]:
    """A word n high as the battle has RUSH: thin letters on a glow, a 4 for a triangle on its disc. Its width and pixels."""
    high, step = .62 * n, .84 * n
    w = round(step * len(word) + .1 * n)
    out = []
    for y in range(n):
        for x in range(w):
            sums = [0, 0, 0, 0]
            for j in range(3):
                for i in range(3):
                    u, v = x + (i + .5) / 3, y + (j + .5) / 3
                    far = min(near(u, v, *((k * step + .16 * n + a * .62 * n, .19 * n + b * high) for a, b in ends))
                              for k, letter in enumerate(word) for line_ in STROKES[letter] for ends in zip(line_, line_[1:]))
                    c = ink if far <= line / 2 else plate if plate and far <= 2.4 and u > (disc is not None) * .95 * n else None
                    if not c and disc and (u - .47 * n) ** 2 + (v - n / 2) ** 2 <= (n * .47) ** 2:
                        c = disc
                    if c:
                        sums = [a + b * c[3] for a, b in zip(sums, (*c[:3], 1))]
            out.append((*(round(v / sums[3]) for v in sums[:3]), round(sums[3] / 9)) if sums[3] else (0, 0, 0, 0))
    return w, out


def sprite_set(textures: list[bytes], cut: list[tuple]) -> bytes:
    """A set of sprites: of which texture each is, and its box."""
    at = 32 + 8 * len(textures) + 8 * len(cut)
    first = b"".join(struct.pack("<2I", 0, at + 128 * k) for k in range(len(cut)))
    bodies = b"".join(struct.pack("<20x2I56x4i28x", 0, texture, *box) for texture, box in cut)
    at += len(bodies)
    places = []
    for t in textures:
        places.append(at)
        at += len(t)
    return struct.pack("<2HI4s2I2H2I", 1, 0, at, b"SPR0", 32, 0, len(textures), len(cut), 32, 32 + 8 * len(textures)) \
        + b"".join(struct.pack("<2I", 0, p) for p in places) + first + bodies + b"".join(textures)


def words() -> None:
    """The triangle that begins a word: only that changes, whatever the texture's colours are."""
    icons = buttons.load(HERE.parent / "botoes")
    cyan, blue, grey, white = (135, 226, 245, 128), (62, 104, 135, 110), (62, 66, 74, 110), (240, 240, 240, 128)
    for n in (14, 15, 16, 18, 22):
        for psm in (0, 0x13, 0x14):
            things, cut, y = [], [(0, (0, 60, 8, 64))] * 14, 1
            for word, *how in (("4RUSH", cyan, grey, blue), ("ATTACK", cyan, None, blue), ("DASH", white, grey, None), ("4RUSH", white, None, None)):
                w, px = lettering(word, n, *how)
                cut.append((0, (3, y, 3 + w, y + n)))
                things.append((3, y, w, px))
                y += n + 2
            image = texture(256, 128, things)
            if psm == 0x13:  # no colour is free
                for k in range(256 * 100, 256 * 128):
                    image[k] = (k % 16 * 6, 90 + k % 16 * 6, 90 + k // 16 % 16 * 9, 128)
            data = sprite_set([tmx(256, 128, image, psm)], cut)
            if psm == 0x13:
                body = bytearray(data[-256 * 128:])
                body[-256:] = bytes(range(256))
                data = data[:-len(body)] + bytes(body)
            for name in ("BP_ALL.BIN", "OTHER.SPR"):
                new, said, _ = buttons.one_file(("BTL", "SND_BENC", "PANEL", name), data, icons)
                at = data.index(b"TMX0") - 8
                before, after = pixels(data[at:]), pixels(new[at:])
                changed = {k for k in range(len(before)) if before[k] != after[k]}
                assert changed and len(said) == 2, (n, psm, said)
                for k in changed:
                    x, y = k % 256 - 3, (k // 256 - 1) % (n + 2)
                    assert k // 256 < 1 + 4 * (n + 2) and (k // 256 - 1) // (n + 2) in (0, 3) and x < 1.02 * n and y < n, (n, psm, x, y)
                for row in (0, 3):  # a letter on something filled, where the triangle was open
                    face = [after[(1 + row * (n + 2) + n // 2 + j) * 256 + 3 + n // 2 + i] for i in range(-n // 4, n // 4 + 1) for j in range(-n // 4, n // 4 + 1) if i * i + j * j <= n * n / 16]
                    light = [sum(p[:3]) for p in face]
                    assert max(light) - min(light) > 90 and min(p[3] for p in face) > 60, (n, psm, row, light)
                if psm == 0:
                    top = [after[(1 + n // 2 + j) * 256 + 3 + n // 2 + i] for i in range(-n // 3, n // 3 + 1) for j in range(-n // 3, n // 3 + 1)]
                    assert sum(p[0] for p in top) > sum(p[2] for p in top), "not the Y's yellow"
        if n == 16 and len(sys.argv) > 2:
            pathlib.Path(sys.argv[2]).write_bytes(buttons.sheet([(256, 128, buttons.seen(buttons.Tmx(d, at))) for d in (data, new)]))


def font(glyphs: list[bytes], spare: int) -> bytes:
    """A 32 x 32 font whose dictionary gives every byte value 8 bits."""
    nodes = [(0, 2 * k + 1, 2 * k + 2) for k in range(255)] + [(0, 0, k) for k in range(256)]
    codes = {}
    for v in range(256):  # the way from the root down to its leaf, first bit lowest
        node, bits = 255 + v, []
        while node:
            bits.append(1 - node % 2)
            node = (node - 1) // 2
        codes[v] = sum(b << i for i, b in enumerate(reversed(bits)))
    stream = b"".join(bytes(codes[b] for b in g) for g in glyphs)
    n = len(glyphs)
    head = struct.pack("<II4B2x4HB9x", 32, 0, 1, 1, 1, 0, n, 32, 32, 512, 1)
    block = struct.pack("<8I", 32, 6 * 511, len(stream), 8 * len(stream), 512, n + 1, 4 * n + 4, 512 * n)
    block += b"".join(struct.pack("<3H", *x) for x in nodes) + struct.pack(f"<{n + 1}I", *range(0, 4096 * (n + 1), 4096)) + stream
    return head + bytes(64) + struct.pack("<I", 2 * n) + bytes(2 * n) + bytes(4) + bytes(4 * n) + block + bytes(spare)


def glyph(name: str) -> bytes:
    px = texture(32, 32, [(4, 5, 22, button(name, 22, False))]) if name else [(0, 0, 0, 0)] * 1024
    v = [p[3] * 15 // 128 for p in px]
    return bytes(a | b << 4 for a, b in zip(v[::2], v[1::2]))


def main() -> None:
    words()
    show = [pathlib.Path(p) for p in sys.argv[1:]]  # where to leave the picture of what changed
    names = list(HUES)
    row = lambda n, disc, colour=None: [(8 + 40 * k, 6, n, button(name, n, disc, colour)) for k, name in enumerate(names)]
    word = [(172, 40, 16, [(200, 200, 200, 128)] * 160)]  # something else in the picture
    made = {"t8": (256, 64, row(24, True) + word, 0x13), "ct32": (256, 64, row(20, True, (240, 240, 240)) + word, 0),
            "t4": (256, 64, row(28, False) + word, 0x14), "sides": (256, 64, [(8 + 48 * k, 8, 32, shoulder(s, 32, 20)) for k, s in enumerate(("L1", "R1", "L2", "R2"))], 0),
            "letters": (256, 64, row(24, False, (250, 250, 250))[:2] + word, 0x13)}
    files = {name: tmx(w, h, texture(w, h, things), psm) for name, (w, h, things, psm) in made.items()}
    glyphs = [glyph("")] * 95 + [glyph(n) for n in ("cross", "", "circle", "triangle", "square", "")]
    glyphs[56], glyphs[47] = glyph("cross"), glyph("circle")  # an X and an O
    fnt = font(glyphs, 0)
    camp = {"A.SPR": b"SPR0" * 8 + files["t8"] + files["letters"], "B.PAK": disc_test.pak({"i.spr": bytes(16) + files["ct32"], "j.tmx": files["t4"]}),
            "L.TMX": files["letters"], "S.TMX": files["sides"]}
    disc = disc_test.iso({"DATA.CVM": b"H" * mods.CVM_HEADER + disc_test.iso({"CAMP": camp, "FONT": {"FONT0.FNT": fnt}, "BUSTUP": {"N.TMX": files["t8"]}})})
    split_iso.PIECE = mods.PIECE = 30 * 2048 + 1000
    mods.program = lambda image: ("", b"")

    with tempfile.TemporaryDirectory() as tmp:
        t = pathlib.Path(tmp)
        (t / "d.iso").write_bytes(disc)
        out = t / "out"
        out.mkdir()
        for k in range(0, len(disc), mods.PIECE):
            (out / f"p3fes.iso.{k // mods.PIECE:03}").write_bytes(disc[k:k + mods.PIECE])
        pieces = lambda: b"".join(p.read_bytes() for p in sorted(out.glob("p3fes.iso.*")))

        def run(folder) -> bytes:
            sys.argv = ["mods.py", str(t / "d.iso"), str(out), str(t / "mods"), str(folder)]
            mods.main()
            return pieces()

        new = run(HERE.parent / "botoes")
        print((out / "botoes_trocados.txt").read_text("utf-8"))
        assert len(new) == len(disc) and new != disc
        clean = bytearray(new)
        for name, sizes in (("t8", 24), ("ct32", 20), ("t4", 28)):
            w, h, things, _ = made[name]
            at, size = disc.index(files[name]), len(files[name])
            before, after = pixels(files[name]), pixels(new[at:at + size])
            inside = set()
            for (x0, y0, n, _), symbol in zip(things, names):
                box = [(y0 + y) * w + x0 + x for y in range(n) for x in range(n)]
                inside.update(box)
                face = [after[(y0 + y) * w + x0 + x] for x, y in ((n // 2, n // 5), (n // 2, n - 1 - n // 5), (n // 5, n // 2), (n - 1 - n // 5, n // 2))]
                mean = [sum(p[i] for p in face) / 4 for i in range(3)]
                best = min(FACES, key=lambda f: sum((a - b) ** 2 for a, b in zip(mean, FACES[f])))
                assert best == symbol and min(p[3] for p in face) > 90, (name, symbol, best, mean)
                assert max(after[y0 * w + x0 + x][3] for x in (0, n - 1)) < 40  # clear corners
            assert all(a == b for k, (a, b) in enumerate(zip(before, after)) if k not in inside), name
            clean[at:at + size] = files[name]
        at, size = disc.index(files["sides"]), len(files["sides"])
        after = pixels(new[at:at + size])
        assert [s[-2:] for s in (out / "botoes_trocados.txt").read_text("utf-8").splitlines() if "S.TMX" in s] == ["LB", "RB", "LT", "RT"]
        assert all(after[k] == (0, 0, 0, 0) for k in range(256 * 64) if not 8 <= k // 256 < 28)
        assert all(after[18 * 256 + 24 + 48 * k][3] > 100 for k in range(4))
        clean[at:at + size] = files["sides"]
        at = disc.index(fnt)
        info, now = buttons.unpacked(new[at:at + len(fnt)])
        assert [k for k in range(len(glyphs)) if now[k] != glyphs[k]] == [95, 97, 98, 99]
        clean[at:at + len(fnt)] = fnt
        assert clean == disc  # letters, faces and all else as they were

        assert buttons.unpacked(fnt)[1] == glyphs
        buttons.one_file = None  # the search is not made again
        assert run(HERE.parent / "botoes") == new
        mine = bytes(k & 255 for k in range(len(camp["A.SPR"])))
        (t / "mods/DATA/CAMP").mkdir(parents=True)
        (t / "mods/DATA/CAMP/A.SPR").write_bytes(mine)
        at = disc.index(camp["A.SPR"])
        assert run(HERE.parent / "botoes") == new[:at] + mine + new[at + len(mine):]  # a mod wins
        (t / "mods/DATA/CAMP/A.SPR").unlink()
        assert run(t / "none") == disc and not (out / mods.RECORD).exists()
        if show:
            show[0].write_bytes((out / "botoes_trocados.png").read_bytes())
    print("ok")


if __name__ == "__main__":
    main()
