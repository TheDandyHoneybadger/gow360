"""The PlayStation buttons in the game's pictures and font, found by their shapes and replaced with an Xbox 360 pad's.

Nobody has listed where the disc keeps them, so they are looked for: the four symbols, in the textures (TMX) of the menus and
of the battle's panels, and in the font (FNT); L1, R1, L2 and R2 too, written on a button. One shape alone proves nothing (a ring may be a clock), so a texture has to
have several of them, or the colours the symbols have on a PlayStation pad. Used by mods.py."""
import colorsys
import json
import pathlib
import re
import struct
import zlib
from collections import Counter
from concurrent.futures import ProcessPoolExecutor

from icones import fit, read_png

XBOX = {"cross": "A", "circle": "B", "square": "X", "triangle": "Y", "L1": "LB", "R1": "RB", "L2": "LT", "R2": "RT"}
SHOWN = {"cross": "×", "circle": "○", "square": "□", "triangle": "△"} | {n: n for n in ("L1", "R1", "L2", "R2")}
RUN = re.compile(rb"\x01+")
N = 24  # the side shapes are compared at
# Folders without the buttons of an interface: movies, sound, faces, models, cards, effects.
SKIPPED = {"SFD", "SOUND", "SOUND2", "BUSTUP", "CUTIN", "MODEL", "SKILL", "PERSONA", "PACK", "RMD", "SARCANA", "IRX_NEW", "FTP_IRX", "MAP", "GRMD",
           "EFFECT", "BTL_EFFECT"}


# ---- shapes ----
def drawn(inside) -> list[float]:
    k = 4
    return [sum(inside((x + (i + .5) / k) / N * 2 - 1, (y + (j + .5) / k) / N * 2 - 1) for i in range(k) for j in range(k)) / k / k
            for y in range(N) for x in range(N)]


def templates() -> list[tuple[str, list[float]]]:
    """The symbols as a pad has them, drawn at N by N in several weights, and what is not one but near."""

    out = []
    for w in (.14, .2, .27, .34, .42):  # of a stroke, in half sides
        out.append(("circle", drawn(lambda x, y: 1 - w <= (x * x + y * y) ** .5 <= 1)))
        for r in (0, .25):  # of the ends
            out.append(("cross", drawn(lambda x, y: min(abs(x - y), abs(x + y)) <= w * .75 and abs(x) + abs(y) <= 2 - w * (r + .3))))
            out.append(("square", drawn(lambda x, y: max(abs(x), abs(y)) >= 1 - w and (max(abs(x) - 1 + r, 0) ** 2 + max(abs(y) - 1 + r, 0) ** 2) ** .5 <= r + 1e-9)))
        out.append(("triangle", drawn(lambda x, y: 0 <= min(1 - y, ((y + 1) / 2 - abs(x)) * .894) <= w)))
    out.append(("", drawn(lambda x, y: x * x + y * y <= 1)))
    out.append(("", drawn(lambda x, y: True)))
    out.append(("", drawn(lambda x, y: abs(x) <= (y + 1) / 2)))
    return out


TEMPLATES = templates()


def shrunk(mask: list[float], w: int, h: int, least=.72, most=1.4) -> tuple[list[float], tuple[int, int, int, int]] | None:
    """What is in the mask, stretched to N by N (the game's pixels are not square), and where it was."""
    rows = [y for y in range(h) if max(mask[y * w:y * w + w]) > .35]
    cols = [x for x in range(w) if max(mask[x::w]) > .35]
    if not rows or not cols:
        return None
    x0, x1, y0, y1 = cols[0], cols[-1] + 1, rows[0], rows[-1] + 1
    bw, bh = x1 - x0, y1 - y0
    if bh < 7 or not least <= bw / bh <= most:
        return None
    sx, sy = bw / N, bh / N
    out = []
    for y in range(N):
        a, b = y0 + y * sy, y0 + (y + 1) * sy
        ys = [(k, min(b, k + 1) - max(a, k)) for k in range(int(a), min(h, int(b) + 1)) if min(b, k + 1) > max(a, k)]
        for x in range(N):
            c, d = x0 + x * sx, x0 + (x + 1) * sx
            out.append(sum(mask[k * w + m] * q * (min(d, m + 1) - max(c, m)) for k, q in ys for m in range(int(c), min(w, int(d) + 1)) if min(d, m + 1) > max(c, m)) / sx / sy)
    return out, (x0, y0, x1, y1)


def soft(s: list[float]) -> list[float]:
    """A little blur: a small picture's edges do not fall where a drawing's do."""
    out = []
    for y in range(N):
        for x in range(N):
            t = n = 0.0
            for j, q in ((y - 1, .5), (y, 1), (y + 1, .5)):
                for i, p in ((x - 1, .5), (x, 1), (x + 1, .5)):
                    if 0 <= i < N and 0 <= j < N:
                        t += s[j * N + i] * p * q
                    n += p * q
            out.append(t / n)
    return out


SOFT = [(name, soft(t)) for name, t in TEMPLATES]


def common(a: list[float], b: list[float]) -> float:
    """How much of two shapes is in both, 0 to 1."""
    return sum(map(min, a, b)) / max(sum(map(max, a, b)), 1e-9)


def likeness(shape: list[float]) -> dict[str, float]:
    s, best = soft(shape), {}
    for name, t in SOFT:
        best[name] = max(best.get(name, 0), common(s, t))
    return best


def symbol(mask: list[float], w: int, h: int, sure=.66, apart=.1):
    small = shrunk(mask, w, h)
    if not small:
        return None
    all_ = sorted(likeness(small[0]).items(), key=lambda kv: -kv[1])
    if not all_[0][0] or all_[0][1] < sure or all_[0][1] - all_[1][1] < (apart if all_[1][0] else 0):
        return None
    return all_[0][0], all_[0][1], small[1]


def boxes(mask: bytes, w: int) -> list[tuple[int, int, int, int]]:
    """The boxes of what is separate in a mask of zeros and ones, found by the runs in its rows."""
    boxes, up, above = [], [], []  # a box is [x0, y0, x1, y1]; up leads from a joined one to what it joined

    def top(k: int) -> int:
        while up[k] != k:
            k = up[k]
        return k

    for y in range(len(mask) // w):
        now, first = [], 0
        for m in RUN.finditer(mask, y * w, y * w + w):
            a, b = m.start() - y * w, m.end() - y * w
            mine = None
            while first < len(above) and above[first][1] <= a:
                first += 1
            for c, _, k in above[first:]:
                if c >= b:
                    break
                k = top(k)
                if mine is None:
                    mine = k
                elif k != mine:
                    p, q = boxes[mine], boxes[k]
                    boxes[mine] = [min(p[0], q[0]), min(p[1], q[1]), max(p[2], q[2]), max(p[3], q[3])]
                    up[k] = mine
            if mine is None:
                mine = len(up)
                up.append(mine)
                boxes.append([a, y, b, y + 1])
            else:
                p = boxes[mine]
                p[0], p[2], p[3] = min(p[0], a), max(p[2], b), y + 1
            now.append((a, b, mine))
        above = now
    return [tuple(boxes[k]) for k in range(len(up)) if up[k] == k]


def shoulder(mask: list[float], w: int, h: int):
    """L1, R1, L2 or R2 written in the mask, and how sure that is."""
    parts = sorted(b for b in boxes(bytes(v > .5 for v in mask), w) if b[3] - b[1] >= .3 * h and b[0] > 0 and b[2] < w)
    if len(parts) == 1 and .9 * (parts[0][3] - parts[0][1]) <= parts[0][2] - parts[0][0]:  # two that touch
        x0, y0, x1, y1 = parts[0]
        cut = min(range(x0 + (x1 - x0) * 2 // 5, x0 + (x1 - x0) * 2 // 3), key=lambda x: sum(mask[y * w + x] for y in range(y0, y1)))
        parts = [(x0, y0, cut, y1), (cut + 1, y0, x1, y1)]
    if len(parts) != 2 or min(b[3] - b[1] for b in parts) < .85 * max(b[3] - b[1] for b in parts) or parts[1][0] - parts[0][2] > .3 * w:
        return None
    if abs(parts[0][1] - parts[1][1]) > .15 * h or abs(parts[0][0] + parts[1][2] - w) > .3 * w:
        return None
    left, right = ([[mask[y * w + x] for x in range(x0, x1)] for y in range(y0, y1)] for x0, y0, x1, y1 in parts)
    name = side_letter(left) + digit(right)
    return (name, 1.0, (parts[0][0], parts[0][1], parts[1][2], parts[1][3])) if len(name) == 2 else None


def ink(part: list[list[float]], x0: float, y0: float, x1: float, y1: float) -> float:
    """How much of an area of a letter is drawn; the area is in parts of its width and height."""
    h, w = len(part), len(part[0])
    rows = part[min(int(y0 * h + .5), h - 1):max(int(y1 * h + .5), int(y0 * h + .5) + 1)]
    cells = [v for row in rows for v in row[min(int(x0 * w + .5), w - 1):max(int(x1 * w + .5), int(x0 * w + .5) + 1)]]
    return sum(cells) / len(cells)


def upright(part: list[list[float]]) -> list[int]:
    """The columns drawn from top to bottom."""
    return [x for x in range(len(part[0])) if sum(row[x] > .5 for row in part) >= .88 * len(part)]


def side_letter(part: list[list[float]]) -> str:
    h, w = len(part), len(part[0])
    if not .4 <= w / h <= 1.2 or w < 4 or not (tall := upright(part)) or tall[0] > .25 * w:
        return ""
    stem = next(x for x in range(tall[0], w + 1) if x not in tall)  # where it ends
    if stem > .6 * w:
        return ""
    if ink(part, .55, 0, 1, .7) < .08:
        return "L" if ink(part, .3, .9, .95, 1) > .6 else ""
    # An R's leg reaches the corner a P leaves empty, and leaves open the middle that a B or a D closes.
    open_ = min(part[h - 1][x] for x in range(stem, w)) < .4
    return "R" if open_ and ink(part, .4, 0, .75, .12) > .5 and ink(part, .65, .85, 1, 1) > .35 and ink(part, .6, .12, 1, .4) > .3 else ""


def digit(part: list[list[float]]) -> str:
    h, w = len(part), len(part[0])
    if w / h > 1:
        return ""
    if tall := upright(part):  # no crossbar, and nothing on the right but a foot
        after = tall[-1] + 1
        plain = after >= w or max(sum(row[after:]) / (w - after) for row in part[:int(.8 * h)]) < .3
        return "1" if plain and (tall[0] == 0 or max(row[0] for row in part[int(.5 * h):int(.8 * h)]) < .4) else ""
    if w / h < .4 or ink(part, .1, .9, .95, 1) < .6:
        return ""
    return "2" if ink(part, 0, .45, .3, .62) < .4 and ink(part, .6, .15, 1, .38) > .35 and ink(part, .7, .6, 1, .82) < .35 and ink(part, 0, .7, .5, .9) > .3 else ""


# ---- textures ----
class Tmx:
    def __init__(self, data: bytes, at: int):
        self.at = at  # of the file in data
        palettes, how, self.w, self.h, self.psm, mips = struct.unpack_from("<BBHHBB", data, at + 16)
        if data[at + 8:at + 12] != b"TMX0" or struct.unpack_from("<H", data, at)[0] != 2 or not 8 <= self.w <= 1024 or not 8 <= self.h <= 1024 or mips > 7:
            raise ValueError
        if self.psm == 0 and not palettes:
            self.colours = self.palettes = 0
        elif self.psm in (0x13, 0x14) and palettes and how == 0:
            self.colours, self.palettes = 256 if self.psm == 0x13 else 16, palettes
        else:
            raise ValueError
        self.pixels = at + 64 + 4 * self.colours * self.palettes
        self.size = self.w * self.h * {0: 4, 0x13: 1, 0x14: 0}[self.psm] or (self.w * self.h + 1) // 2
        if self.pixels + self.size > len(data):
            raise ValueError
        raw = data[self.pixels:self.pixels + self.size]
        if self.colours:
            self.palette = [tuple(data[self.entry(i):self.entry(i) + 4]) for i in range(self.colours)]
            self.index = bytearray(raw)
            if self.psm == 0x14:
                self.index = bytearray(2 * len(raw))
                self.index[::2], self.index[1::2] = (raw.translate(bytes(b >> s & 15 for b in range(256))) for s in (0, 4))
                del self.index[self.w * self.h:]
            clear = bytes(int(i < self.colours and self.palette[i][3] > 24) for i in range(256))
            self.solid = bytes(self.index).translate(clear)
        else:
            self.index = [tuple(raw[k:k + 4]) for k in range(0, len(raw), 4)]
            self.solid = raw[3::4].translate(bytes(int(a > 24) for a in range(256)))

    def colour(self, k: int) -> tuple:
        return self.palette[self.index[k]] if self.colours else self.index[k]

    def entry(self, i: int, palette: int = 0) -> int:
        """Where a colour is; the GS keeps 256 of them with the second and third eight of each 32 swapped."""
        if self.colours == 256:
            i = i & 0xE7 | (i & 8) << 1 | (i & 16) >> 1
        return self.at + 64 + 4 * (palette * self.colours + i)

    def pieces(self) -> list[tuple[int, int, int, int]]:
        """The boxes of what is separate in the picture, clear pixels between them, of a button's size."""
        return [b for b in boxes(self.solid, self.w) if 9 <= b[2] - b[0] <= 80 and 9 <= b[3] - b[1] <= 80 and .72 <= (b[2] - b[0]) / (b[3] - b[1]) <= 2.8]


def kinds(colours: list[tuple]) -> dict[tuple, int]:
    """The colours in up to four groups."""
    count = Counter(colours)
    far = lambda a, b: sum((p - q) ** 2 for p, q in zip(a, b))
    middles = [max(count, key=count.get)[:3]]
    while len(middles) < 4:
        c = max(count, key=lambda c: min(far(c, m) for m in middles) * count[c] ** .5)
        if min(far(c, m) for m in middles) < 900:
            break
        middles.append(c[:3])
    for _ in range(4):
        sums = [[0, 0, 0, 0] for _ in middles]
        for c, n in count.items():
            s = sums[min(range(len(middles)), key=lambda k: far(c, middles[k]))]
            for i in range(3):
                s[i] += c[i] * n
            s[3] += n
        middles = [tuple(v / s[3] for v in s[:3]) if s[3] else m for s, m in zip(sums, middles)]
    return {c: min(range(len(middles)), key=lambda k: far(c, middles[k])) for c in count}


def own_colour(name: str, colours: list[tuple]) -> bool:
    """Whether they are the symbol's on a PlayStation pad."""
    if name not in SHOWN or len(name) == 2:
        return False
    r, g, b = (sum(c[i] for c in colours) / len(colours) / 255 for i in range(3))
    hue, s, v = colorsys.rgb_to_hsv(r, g, b)
    hue *= 360
    lo, hi = {"circle": (-25, 22), "cross": (185, 262), "triangle": (85, 190), "square": (270, 350)}[name]
    return s > .22 and v > .25 and (lo <= hue <= hi or lo <= hue - 360 <= hi)


class Found:
    def __init__(self, name, score, box, plain, coloured):
        self.name, self.score, self.box, self.plain, self.coloured = name, score, box, plain, coloured
        self.side = max(box[2] - box[0], box[3] - box[1])


def look(t: Tmx, box: tuple[int, int, int, int], eased=False) -> Found | None:
    """The symbol in a box of the texture: the whole of what is there, or drawn on a button. Eased is for one that is among
    others already known."""
    x0, y0, x1, y1 = box
    w, h = x1 - x0, y1 - y0
    px = [t.colour(y * t.w + x) for y in range(y0, y1) for x in range(x0, x1)]
    whole = [min(p[3] / 128, 1.0) for p in px]
    solid = [p for p in px if p[3] > 24]
    if got := symbol(whole, w, h, *((.5, .03) if eased else ())):
        return Found(got[0], got[1], box, True, own_colour(got[0], solid))
    if sum(whole) < .6 * w * h:  # not a button with something on it
        return None
    group, best = kinds(solid), None
    n = max(group.values()) + 1
    for take in range(1, 2 ** n - 1):
        mask = [float(p[3] > 24 and take >> group[p] & 1) for p in px]
        got = shoulder(mask, w, h)
        if got:
            if not best or got[1] > best.score:
                best = Found(got[0], got[1], box, False, False)
            continue
        got = symbol(mask, w, h, *((.5, .03) if eased else ())) if w <= 1.4 * h else None
        if not got:
            continue
        a, b, c, d = got[2]
        big = max((c - a) / w, (d - b) / h)
        if big > .88 or big < .3 or abs(a + c - w) > .24 * w or abs(b + d - h) > .3 * h:  # a rim, a speck, or not in the middle
            continue
        if not best or got[1] > best.score:
            best = Found(got[0], got[1], box, False, own_colour(got[0], [p for p, m in zip(px, mask) if m]))
    return best


def searched(t: Tmx) -> list[Found]:
    """The buttons of a texture."""
    pieces = t.pieces()
    found = [f for box in pieces if (f := look(t, box))]
    boxes_ = {f.box for f in found}
    for plain in (False, True):  # the others of a set may be too small to be sure of alone
        known = [f for f in found if f.plain == plain and len(f.name) > 2]
        names, sides = {f.name for f in known}, {f.side for f in known}
        if len(names) < 2 or plain and (len(names) < 3 or "triangle" not in names):
            continue
        for box in pieces:
            side = max(box[2] - box[0], box[3] - box[1])
            if box not in boxes_ and any(abs(side - s) <= 1 for s in sides) and (f := look(t, box, True)) and f.plain == plain and len(f.name) > 2:
                found.append(f)
    return believed(found)


def believed(found: list[Found]) -> list[Found]:
    """Those of a texture that others of the same size bear out."""
    out, sides = [], [f for f in found if len(f.name) == 2]
    for f in (f for f in found if len(f.name) > 2):
        near = [g for g in found if len(g.name) > 2 and .8 <= g.side / f.side <= 1.25 and g.plain == f.plain]
        names, coloured = {g.name for g in near}, {g.name for g in near if g.coloured}
        # An alphabet has an O and an X; it has neither a triangle nor the colours.
        if len(names) >= 3 and "triangle" in names or len(coloured) >= 2 and f.coloured or f.coloured and f.score > .8 and not f.plain:
            out.append(f)
    return out + (sides if out or len({f.name for f in sides}) >= 2 else [])


def picture(png: tuple, w: int, h: int, stretched: bool) -> list[tuple]:
    """An icon as w by h pixels of the GS, whose alpha goes to 128. A round one is stretched, as what was there was."""
    if not stretched:
        whole = fit(*png, w, h, w, h)
        return [(*whole[k:k + 3], round(whole[k + 3] * 128 / 255)) if whole[k + 3] >= 4 else (0, 0, 0, 0) for k in range(0, len(whole), 4)]
    side = max(w, h) * 2
    whole = fit(*png, side, side, side, side)
    out = []
    for y in range(h):
        for x in range(w):
            s, n = [0.0] * 4, 0
            for j in range(y * side // h, max((y + 1) * side // h, y * side // h + 1)):
                for i in range(x * side // w, max((x + 1) * side // w, x * side // w + 1)):
                    r, g, b, a = whole[(j * side + i) * 4:(j * side + i) * 4 + 4]
                    s = [s[0] + r * a, s[1] + g * a, s[2] + b * a, s[3] + a]
                    n += 1
            a = s[3] / n
            out.append((*(min(255, round(c / s[3])) for c in s[:3]), round(a * 128 / 255)) if a >= 4 else (0, 0, 0, 0))
    return out


def put(t: Tmx, data: bytearray, found: list[Found], icons: dict) -> bool:
    """The icons over the symbols, in data and in t; False if the texture has no room for their colours."""
    want = {}
    for f in found:
        x0, y0, x1, y1 = f.box
        if f.plain and f.name == "triangle":  # it is less tall than the others: as round as they are, if there is room
            up = max(0, (x1 - x0 - y1 + y0) // 2)
            if y0 >= up and y1 + up <= t.h and not any(any(t.solid[y * t.w + x0:y * t.w + x1]) for y in (*range(y0 - up, y0), *range(y1, y1 + up))):
                y0, y1 = y0 - up, y1 + up
        for k, p in enumerate(picture(icons[XBOX[f.name]], x1 - x0, y1 - y0, len(f.name) > 2)):
            want[(y0 + k // (x1 - x0)) * t.w + x0 + k % (x1 - x0)] = p
    if not t.colours:
        for k, p in want.items():
            data[t.pixels + 4 * k:t.pixels + 4 * k + 4] = bytes(p)
            t.index[k] = p
        return True
    kept = {i for k, i in enumerate(t.index) if k not in want}
    free = [i for i in range(t.colours) if i not in kept][:64]
    count = Counter(want.values())
    seen = lambda p: (p[0] * p[3] / 128, p[1] * p[3] / 128, p[2] * p[3] / 128, p[3] * 1.5)
    far = lambda a, b: sum((p - q) ** 2 for p, q in zip(a, b))
    have = [(i, seen(t.palette[i])) for i in sorted(kept)]
    points = {p: seen(p) for p in count}
    nearest = {p: min((far(v, q) for _, q in have), default=1e9) for p, v in points.items()}
    new = []
    for i in free:  # each new colour where it helps most
        p = max(points, key=lambda p: nearest[p] * count[p])
        if nearest[p] * count[p] < 12:
            break
        new.append((i, p))
        for q, v in points.items():
            nearest[q] = min(nearest[q], far(v, points[p]))
    for _ in range(6):  # then each to the middle of those it stands for
        sums = {i: [0, 0, 0, 0, 0] for i, _ in new}
        all_ = have + [(i, seen(p)) for i, p in new]
        for q, v in points.items():
            i = min(all_, key=lambda e: far(v, e[1]))[0]
            if i in sums:
                n, s = count[q], sums[i]
                for k in range(3):
                    s[k] += q[k] * q[3] * n  # by how much each is seen
                s[3] += q[3] * n
                s[4] += n
        new = [(i, (*(round(c / s[3]) for c in s[:3]), round(s[3] / s[4])) if (s := sums[i])[3] else p) for i, p in new]
    have += [(i, seen(p)) for i, p in new]
    if sum(min(far(v, q) for _, q in have) * count[p] for p, v in points.items()) / sum(count.values()) > 900:
        return False
    for i, p in new:
        t.palette[i] = p
        for k in range(t.palettes):
            data[t.entry(i, k):t.entry(i, k) + 4] = bytes(p)
    closest = {p: min(have, key=lambda e: far(points[p], e[1]))[0] for p in points}
    for k, p in want.items():
        i = t.index[k] = closest[p]
        if t.colours == 256:
            data[t.pixels + k] = i
        else:
            at, high = t.pixels + k // 2, k % 2 * 4
            data[at] = data[at] & 0xF0 >> high | i << high
    return True


# ---- the font ----
def unpacked(font: bytes) -> tuple[dict, list[bytes]] | None:
    """The font's glyphs, 4 bits a pixel with the left one low, and what its file has around them."""
    if len(font) < 0x80 or struct.unpack_from("<I", font)[0] != 0x20:
        return None
    count, w, h, size = struct.unpack_from("<4H", font, 14)
    if not (0 < count < 8192 and 8 <= w <= 64 and w % 2 == 0 and 8 <= h <= 64 and size == w * h // 2 and font[22] == 1):
        return None
    at = 0x20 + 64 * font[10]
    for _ in range(2):  # widths, and a table that is empty
        at += 4 + struct.unpack_from("<I", font, at)[0]
    at += 4 * count
    dictionary, nodes, _, _, each, ends, table, _ = head = struct.unpack_from("<8I", font, at)
    if dictionary != 0x20 or each != size or ends != count + 1 or table < 4 * ends or nodes % 6:
        return None
    tree = list(struct.iter_unpack("<3H", font[at + 0x20:at + 0x20 + nodes]))
    offsets = struct.unpack_from(f"<{ends}I", font, at + 0x20 + nodes)
    stream = at + 0x20 + nodes + table
    if stream + (offsets[-1] + 7) // 8 > len(font):
        return None
    glyphs = []
    for a, b in zip(offsets, offsets[1:]):
        out, node, bits = bytearray(), 0, int.from_bytes(font[stream + a // 8:stream + (b + 7) // 8], "little") >> a % 8
        for _ in range(b - a):
            node = tree[node][1 + (bits & 1)]
            bits >>= 1
            if tree[node][1] == 0:
                out.append(tree[node][2] & 255)
                node = 0
        if len(out) != size or node:
            return None
        glyphs.append(bytes(out))
    return {"at": at, "head": head, "w": w, "h": h, "first": offsets[0]}, glyphs


def packed(font: bytes, info: dict, glyphs: list[bytes]) -> bytes | None:
    """The file with these glyphs, as long as it was; None if they don't fit."""
    import heapq
    count = Counter(b"".join(glyphs))
    heap = [(n, k, (b,)) for k, (b, n) in enumerate(sorted(count.items()))]
    if len(heap) < 2:
        return None
    heapq.heapify(heap)
    k = len(heap)
    while len(heap) > 1:
        a, b = heapq.heappop(heap), heapq.heappop(heap)
        heapq.heappush(heap, (a[0] + b[0], k, (a[2], b[2])))
        k += 1
    nodes, code = [None], {}

    def place(at: int, tree, bits: int, length: int) -> None:
        if len(tree) == 1:
            nodes[at] = (0, 0, tree[0])
            code[tree[0]] = bits, length
            return
        first = len(nodes)
        nodes.extend((None, None))
        nodes[at] = (0, first, first + 1)
        place(first, tree[0], bits, length + 1)
        place(first + 1, tree[1], bits | 1 << length, length + 1)
    place(0, heap[0][2], 0, 0)
    parts, offsets, length = [], [0], 0
    for g in glyphs:
        bits = n = 0
        for b in g:
            c, l = code[b]
            bits |= c << n
            n += l
        parts.append((bits, length))
        length += n
        offsets.append(length)
    stream = 0
    for bits, at in parts:
        stream |= bits << at
    size = (length + 15) // 16 * 2
    head = list(info["head"])
    table = struct.pack(f"<{len(offsets)}I", *offsets)
    dictionary = b"".join(struct.pack("<3H", *n) for n in nodes)
    head[1:4] = len(dictionary), size, length
    head[6] = len(table)
    block = struct.pack("<8I", *head) + dictionary + table + stream.to_bytes(size, "little")
    whole = font[:info["at"]] + block
    return whole.ljust(len(font), b"\0") if len(whole) <= len(font) else None


def font_symbols(info: dict, glyphs: list[bytes]) -> dict[str, tuple[int, tuple]]:
    """Which glyphs are the symbols. The first 95 are ASCII, an O and an X among them."""
    w, h, found = info["w"], info["h"], {}
    for k, g in enumerate(glyphs[95:], 95):
        mask = [v / 15 for b in g for v in (b & 15, b >> 4)]
        if got := symbol(mask, w, h):
            found.setdefault(got[0], []).append((got[1], k, got[2]))
    # Symbols are kept together, which tells a square from the kana and the letter that look like one.
    best, most = {}, 0.0
    for _, k, _ in found.get("triangle", []):
        here = {name: max((f for f in all_ if abs(f[1] - k) <= 24), default=None) for name, all_ in found.items()}
        if here.get("circle") and here.get("square"):
            total = sum(f[0] for f in here.values() if f)  # a × far from them is for sums
            if total > most:
                best, most = here, total
    return {name: f[1:] for name, f in best.items() if f}


def letter(png: tuple, w: int, h: int, box: tuple, levels: int) -> bytes:
    """A button for the font, which has one colour: a disc with the letter cut out."""
    x0, y0, x1, y1 = box
    side = 64
    whole = fit(*png, side, side, side, side)
    px = [whole[k:k + 4] for k in range(0, len(whole), 4)]
    light = [.3 * p[0] + .59 * p[1] + .11 * p[2] for p in px]
    inner = [light[y * side + x] for y in range(20, 44) for x in range(20, 44)]
    cut = (min(inner) + max(inner)) / 2  # the letter is lighter than its button
    ink = [0.0 if ((x - 31.5) ** 2 + (y - 31.5) ** 2) ** .5 > 32 or light[y * side + x] > cut and max(abs(x - 31.5), abs(y - 31.5)) < 17 else 1.0
           for y in range(side) for x in range(side)]
    out = [0] * (w * h)
    for y in range(y0, y1):
        for x in range(x0, x1):
            a, b = (x - x0) * side // (x1 - x0), (x + 1 - x0) * side // (x1 - x0)
            c, d = (y - y0) * side // (y1 - y0), (y + 1 - y0) * side // (y1 - y0)
            v = sum(ink[j * side + i] for j in range(c, d) for i in range(a, b)) / max((b - a) * (d - c), 1)
            out[y * w + x] = round(round(v * (levels - 1)) * 15 / (levels - 1))
    return bytes(out[k] | out[k + 1] << 4 for k in range(0, w * h, 2))


def new_font(font: bytes, icons: dict) -> tuple[bytes, dict] | None:
    got = unpacked(font)
    if not got:
        return None
    info, glyphs = got
    where = font_symbols(info, glyphs)
    if len(where) < 3:
        return None
    for levels in (16, 6, 4, 3, 2):  # simpler ones take less room
        made = list(glyphs)
        for name, (k, box) in where.items():
            made[k] = letter(icons[XBOX[name]], info["w"], info["h"], box, levels)
        if out := packed(font, info, made):
            return out, {name: k for name, (k, _) in where.items()}
    return None


# ---- a disc ----
def png(w: int, h: int, rgb: bytes) -> bytes:
    def part(kind: bytes, body: bytes) -> bytes:
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    rows = b"".join(b"\0" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))
    return b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">2I5B", w, h, 8, 2, 0, 0, 0)) + part(b"IDAT", zlib.compress(rows)) + part(b"IEND", b"")


def seen(t: Tmx) -> bytes:
    """A texture over a chequered ground, to be looked at."""
    out = bytearray()
    for k in range(t.w * t.h):
        r, g, b, a = t.colour(k)
        a, ground = min(a, 128), 70 + 30 * ((k % t.w // 8 + k // t.w // 8) & 1)
        out += bytes((c * a + ground * (128 - a)) // 128 for c in (r, g, b))
    return bytes(out)


def sheet(pictures: list[tuple[int, int, bytes]]) -> bytes:
    """Pictures one below the other."""
    wide = max(w for w, _, _ in pictures)
    out = bytearray()
    for w, h, rgb in pictures:
        for y in range(h):
            out += rgb[y * w * 3:(y + 1) * w * 3] + bytes(3 * (wide - w))
        out += b"\xff\0\xff" * wide
    return png(wide, len(out) // 3 // wide, bytes(out))


def wanted(path: tuple[str, ...]) -> bool:
    return path[0] in ("DATA", "BTL") and not SKIPPED & set(path[1:-1]) and path[-1].rsplit(".", 1)[-1] not in ("ADX", "AFS", "SFD", "RMD", "BF", "BMD", "HD", "BD", "SQ", "IRX", "BED", "SE", "TBL")


def one_file(path: tuple[str, ...], data: bytes, icons: dict) -> tuple[bytes, list[str], list]:
    """The file with the pad's buttons, what was replaced, and the textures it happened in, before and after."""
    out, said, pictures = bytearray(data), [], []
    if path[-1].endswith(".FNT"):
        if got := new_font(data, icons):
            said.append("fonte: " + ", ".join(f"{SHOWN[n]} (letra {k}) -> {XBOX[n]}" for n, k in got[1].items()))
            return got[0], said, pictures
        return data, said, pictures
    at = data.find(b"TMX0")
    while at >= 8:
        try:
            t = Tmx(data, at - 8)
            if t.w * t.h <= 512 * 512:
                found = searched(t)
                if found:
                    before = seen(t)
                    if put(t, out, found, icons):
                        pictures += [(t.w, t.h, before), (t.w, t.h, seen(t))]
                        said += [f"imagem em {at - 8}: {SHOWN[f.name]} em {f.box[0]},{f.box[1]} ({f.box[2] - f.box[0]}x{f.box[3] - f.box[1]}) -> {XBOX[f.name]}" for f in found]
                    else:
                        said.append(f"imagem em {at - 8}: sem cores livres para os botões; ficou como era")
        except ValueError:
            pass
        at = data.find(b"TMX0", at + 4)
    return bytes(out), said, pictures


def load(folder: pathlib.Path) -> dict[str, tuple]:
    """The icons: those in the folder, then those in xelu."""
    icons = {}
    for f in [*sorted(folder.glob("*.png")), *sorted((folder / "xelu").glob("*.png"))]:
        name = re.split(r"[ _-]", f.stem.upper())[-1]
        if name in XBOX.values() and name not in icons:
            try:
                icons[name] = png = read_png(f.read_bytes())
                fit(*png, 8, 8, 8, 8)
            except (ValueError, KeyError, IndexError, UnboundLocalError, struct.error, zlib.error) as e:
                icons.pop(name, None)
                print(f"botões: {f.name}: não deu para usar ({e})")
    return icons


def work(job: tuple) -> tuple[list[tuple[int, bytes]], list[str], list]:
    """One file of the image: the runs of bytes that change, what was replaced, and the pictures."""
    image, path, at, size, icons = job
    with open(image, "rb") as f:
        f.seek(at)
        data = f.read(size)
    try:
        new, said, pictures = one_file(path, data, icons)
    except (ValueError, IndexError, struct.error, RecursionError) as e:
        return [], [f"não deu para ler ({e})"], []
    parts, k = [], 0
    while k < len(new):  # in blocks of a sector
        if new[k:k + 2048] != data[k:k + 2048]:
            if parts and parts[-1][0] + len(parts[-1][1]) == at + k:
                parts[-1] = parts[-1][0], parts[-1][1] + new[k:k + 2048]
            else:
                parts.append((at + k, new[k:k + 2048]))
        k += 2048
    return parts, said, pictures


def changes(image: pathlib.Path, files: dict, folder: pathlib.Path, keep: pathlib.Path) -> list[tuple[int, bytes, str]]:
    """What to write in the image for the pad's buttons: byte, contents, file. The search is kept for the next time."""
    icons = load(folder)
    if set(icons) != set(XBOX.values()):
        return []
    here = pathlib.Path(__file__).parent
    stat = image.stat()
    key = f"{stat.st_size} {stat.st_mtime_ns} {zlib.crc32((here / 'buttons.py').read_bytes()):08x} {zlib.crc32(repr(sorted(icons.items())).encode()):08x}"
    store, report, sheets = keep / "botoes.json", keep / "botoes_trocados.txt", keep / "botoes_trocados.png"
    try:
        kept = json.loads(store.read_text("utf-8"))
        if kept["key"] == key:
            return [(at, bytes.fromhex(data), name) for at, data, name in kept["changes"]]
    except (OSError, ValueError, KeyError):
        pass
    print("botões: procurando os do PlayStation nas imagens do disco (só na primeira vez; alguns minutos)...", flush=True)
    jobs = [(str(image), path, at, size, icons) for path, (at, size) in sorted(files.items()) if wanted(path)]
    out, lines, pictures = [], [], []
    with ProcessPoolExecutor() as pool:
        for job, (parts, said, seen_) in zip(jobs, pool.map(work, jobs, chunksize=4)):
            name = "/".join(job[1])
            out += [(at, data, name) for at, data in parts]
            pictures += seen_
            lines += [f"{name}: {s}" for s in said]
    report.write_text("\n".join(lines or ["Nenhum botão do PlayStation foi reconhecido nas imagens do disco."]) + "\n", "utf-8")
    sheets.unlink(missing_ok=True)
    if pictures:
        sheets.write_bytes(sheet(pictures[:400]))
    store.write_text(json.dumps({"key": key, "changes": [(at, data.hex(), name) for at, data, name in out]}), "utf-8")
    return out
