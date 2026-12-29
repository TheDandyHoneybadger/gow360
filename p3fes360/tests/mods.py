"""tools/mods.py on a small disc made here: files, files in archives, what doesn't fit, and everything put back."""
import pathlib
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).parent.parent / "tools"))
import mods
import split_iso

S = 2048


def iso(tree: dict) -> bytes:
    """An ISO9660 image of nested dicts and bytes."""
    out = bytearray(17 * S)

    def entry(name: bytes, at: int, size: int, folder: bool) -> bytes:
        e = bytearray(33 + len(name) + (len(name) + 1) % 2)
        e[0], e[25], e[32] = len(e), 2 * folder, len(name)
        e[2:6], e[10:14] = at.to_bytes(4, "little"), size.to_bytes(4, "little")
        e[33:33 + len(name)] = name
        return bytes(e)

    def add(data: bytes) -> int:
        at = len(out) // S
        out.extend(data.ljust((len(data) + S - 1) // S * S, b"\0"))
        return at

    def folder(d: dict) -> tuple[int, int]:
        es = [entry(b"\0", 0, S, True), entry(b"\1", 0, S, True)]
        for name, x in d.items():
            at, size = folder(x) if isinstance(x, dict) else (add(x), len(x))
            es.append(entry(name.encode() if isinstance(x, dict) else name.encode() + b";1", at, size, isinstance(x, dict)))
        data, room = b"", S
        for e in es:  # an entry never crosses a sector
            if len(e) > room:
                data, room = data.ljust((len(data) + S - 1) // S * S, b"\0"), S
            data, room = data + e, room - len(e)
        size = (len(data) + S - 1) // S * S
        return add(data), size

    at, size = folder(tree)
    out[16 * S:16 * S + 6] = b"\x01CD001"
    out[16 * S + 156:16 * S + 190] = entry(b"\0", at, size, True)
    return bytes(out)


def pak(files: dict) -> bytes:
    return b"".join(n.encode().ljust(252, b"\0") + len(d).to_bytes(4, "little") + d.ljust((len(d) + 63) // 64 * 64, b"\0") for n, d in files.items())


def main() -> None:
    icon, inner = b"i" * 100, b"n" * 130
    big = bytes(k * 7 & 255 for k in range(5000))
    camp = {f"FILE{k:03}.TMX": bytes([k]) * 50 for k in range(60)}  # more than one sector of names
    camp |= {"A.SPR": big, "B.PAK": pak({"icon.tmx": icon, "sub\\deep.bin": pak({"x.tmx": inner})})}
    data = b"H" * mods.CVM_HEADER + iso({"CAMP": camp, "FONT": {"F.FNT": b"f" * 10}})
    disc = iso({"DATA.CVM": data, "BTL.CVM": b"H" * mods.CVM_HEADER + iso({"T.TBL": b"t" * 9}), "SLUS_216.21": b"elf"})
    split_iso.PIECE = mods.PIECE = 10 * S + 1000  # so that files cross pieces
    mods.program = lambda image: ("", b"")

    with tempfile.TemporaryDirectory() as tmp:
        t = pathlib.Path(tmp)
        (t / "d.iso").write_bytes(disc)
        out, m = t / "out", t / "mods"
        out.mkdir()
        for k in range(0, len(disc), mods.PIECE):
            (out / f"p3fes.iso.{k // mods.PIECE:03}").write_bytes(disc[k:k + mods.PIECE])
        pieces = lambda: b"".join(p.read_bytes() for p in sorted(out.glob("p3fes.iso.*")))
        run = lambda: (setattr(sys, "argv", ["mods.py", str(t / "d.iso"), str(out), str(m)]), mods.main())
        put = lambda path, x: ((m / path).parent.mkdir(parents=True, exist_ok=True), (m / path).write_bytes(x))

        run()
        assert pieces() == disc and not (out / mods.RECORD).exists()
        new = big[::-1]
        put("xbox/data/camp/a.spr", new)
        put("xbox/Data/Camp/b.pak/ICON.TMX", b"I" * 90)
        put("xbox/DATA/CAMP/B/deep/x.tmx", b"N" * 130)
        put("xbox/BTL/T.TBL", b"too long for it")
        put("xbox/DATA/FONT/NONE.FNT", b"?")
        put("xbox/leiame.txt", b"?")
        run()
        want = disc.replace(big, new).replace(icon, b"I" * 90 + bytes(10)).replace(inner, b"N" * 130)
        assert want != disc and pieces() == want
        run()
        assert pieces() == want
        (m / "xbox/data/camp/a.spr").unlink()
        run()
        assert pieces() == want.replace(new, big)
        for p in m.rglob("*"):
            if p.is_file():
                p.unlink()
        run()
        assert pieces() == disc and not (out / mods.RECORD).exists()
    print("ok")


if __name__ == "__main__":
    main()
