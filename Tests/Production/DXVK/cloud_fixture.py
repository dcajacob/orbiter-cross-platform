"""Build a sparse TX archive with distinguishable one-pixel DDS tiles."""
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path


def dds(red):
    header = bytearray(128)
    header[:4] = b"DDS "
    for offset, value in ((4, 124), (12, 1), (16, 1), (28, 1), (76, 32),
                          (80, 0x41), (88, 32), (92, 0xff), (96, 0xff00),
                          (100, 0xff0000), (104, 0xff000000)):
        struct.pack_into("<I", header, offset, value)
    return bytes(header) + bytes([red, 0, 0, 255])


def write_archive(path):
    missing = 0xffffffff
    # West has only a northern child. East has all quadrants via its root,
    # plus one partial branch reaching level six.
    nodes = [(None, 1), (41, None), (42, 3), (53, 4), (64, None)]
    table, payload = bytearray(), bytearray()
    for red, first in nodes:
        tile = dds(red) if red is not None else b""
        table += struct.pack("<QI4I4x", len(payload), len(tile),
                             first if first is not None else missing, missing, missing, missing)
        if tile:
            payload += zlib.compress(tile)
    header = struct.pack("<4sIIIQ6I", b"TX\1\0", 48, 0, 48 + len(table),
                         len(payload), len(nodes), missing, missing, missing, 0, 2)
    path.write_bytes(header + table + payload)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as directory:
        archive = Path(directory) / "Cloud.tree"
        write_archive(archive)
        subprocess.run([sys.argv[1], str(archive)], check=True)
