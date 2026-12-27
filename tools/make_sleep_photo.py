"""Turns 320x240 JPEGs into include/sleep_photo.h (SPEC.md 6.10). They take turns on the screen.

    sips -z 240 320 -s format jpeg -s formatOptions 85 crop.png --out photo.jpg
    python3 tools/make_sleep_photo.py photo.jpg [another.jpg ...]

Drops everything the display doesn't need, such as camera and location details.
"""
import sys
from pathlib import Path


def clean(name):
    d = Path(name).read_bytes()
    if d[:2] != b"\xff\xd8":
        sys.exit(f"{name}: not a JPEG")
    out, i = bytearray(d[:2]), 2
    while True:
        marker, size = d[i + 1], int.from_bytes(d[i + 2 : i + 4], "big")
        if marker == 0xC0:
            h, w = int.from_bytes(d[i + 5 : i + 7], "big"), int.from_bytes(d[i + 7 : i + 9], "big")
            if (w, h) != (320, 240):
                sys.exit(f"{name}: need 320x240, got {w}x{h}")
        elif 0xC1 <= marker <= 0xCF and marker != 0xC4:
            sys.exit(f"{name}: need a plain (baseline) JPEG, not a progressive one")
        if not (0xE0 <= marker <= 0xEF or marker == 0xFE):  # app data and comments
            out += d[i : i + 2 + size]
        i += 2 + size
        if marker == 0xDA:  # the picture itself follows
            return bytes(out + d[i:])


if len(sys.argv) < 2:
    sys.exit(__doc__)
photos = [clean(n) for n in sys.argv[1:]]
text = (
    "// Made by tools/make_sleep_photo.py: 320x240 JPEGs. Shown on one display only (SPEC.md 6.10).\n"
    "#pragma once\n\n#include <stddef.h>\n#include <stdint.h>\n\n"
)
for n, p in enumerate(photos):
    rows = "\n".join(",".join(f"0x{b:02x}" for b in p[k : k + 24]) + "," for k in range(0, len(p), 24))
    text += f"static const uint8_t sleep_photo_{n}[] = {{\n{rows}\n}};\n\n"
text += "struct SleepPhoto { const uint8_t* jpeg; size_t size; };\nstatic const SleepPhoto sleep_photos[] = {\n"
text += "".join(f"  {{sleep_photo_{n}, sizeof(sleep_photo_{n})}},\n" for n in range(len(photos))) + "};\n"
path = Path(__file__).parent.parent / "include" / "sleep_photo.h"
path.write_text(text)
print(f"Wrote {path}: {len(photos)} photos, {sum(map(len, photos))} bytes")
