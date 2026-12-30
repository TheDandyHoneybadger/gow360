"""A disc image with a program and nothing else, as a PlayStation 2 disc begins."""
import struct

SECTOR = 2048


def both(v: int, size: int) -> bytes:
    return v.to_bytes(size, "little") + v.to_bytes(size, "big")


def entry(name: bytes, at: int, size: int, folder: bool) -> bytes:
    body = bytes([0]) + both(at, 4) + both(size, 4) + bytes([108, 7, 10, 0, 0, 0, 0]) + bytes([2 if folder else 0, 0, 0]) + both(1, 2) + bytes([len(name)]) + name
    body += b"\0" * (~len(body) & 1)
    return bytes([len(body) + 1]) + body


def image(files: dict[str, bytes]) -> bytes:
    at, rows, data = 20, b"", b""
    for name, content in sorted(files.items()):
        rows += entry(name.encode() + b";1", at, len(content), False)
        padded = content + b"\0" * (-len(content) % SECTOR)
        data += padded
        at += len(padded) // SECTOR
    root = entry(b"\0", 19, SECTOR, True)
    folder = (root + entry(b"\1", 19, SECTOR, True) + rows).ljust(SECTOR, b"\0")
    volume = b"\x01CD001\x01\0" + b"PLAYSTATION".ljust(32) + b"TEST".ljust(32) + bytes(8) + both(at, 4) + bytes(32) + both(1, 2) + both(1, 2) + both(SECTOR, 2)
    volume += both(10, 4) + struct.pack("<II", 18, 0) + struct.pack(">II", 18, 0) + root
    table = (bytes([1, 0]) + struct.pack("<IH", 19, 1) + b"\0\0").ljust(SECTOR, b"\0")
    return bytes(16 * SECTOR) + volume.ljust(SECTOR, b"\0") + b"\xffCD001\x01".ljust(SECTOR, b"\0") + table + folder + data
