"""Put the PNG representations into an ICNS without a WindowServer session."""
from pathlib import Path
import struct
import sys


def block(kind, body):
    return struct.pack(">4sI", kind.encode("ascii"), 8 + len(body)) + body


icons = []
for logical, sd, retina in [(16, "icp4", "ic11"), (32, "icp5", "ic12"), (128, "ic07", "ic13"),
                             (256, "ic08", "ic14"), (512, "ic09", "ic10")]:
    for scale, kind in [(1, sd), (2, retina)]:
        suffix = "@2x" if scale == 2 else ""
        png = (Path(sys.argv[1])/f"icon_{logical}x{logical}{suffix}.png").read_bytes()
        if png[:8] != b"\x89PNG\r\n\x1a\n" or struct.unpack(">II", png[16:24]) != (logical * scale,)*2:
            raise ValueError("Unexpected icon size")
        icons.append(block(kind, png))
Path(sys.argv[2]).write_bytes(block("icns", b"".join(icons)))
